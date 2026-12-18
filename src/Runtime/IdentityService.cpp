#include "IdentityService.h"

#include "Config/PluginLookup.h"
#include "Config/Resolver.h"
#include "OverlayRuntime.h"
#include "Util/Log.h"
#include "Util/String.h"

#include <algorithm>
#include <optional>

namespace Runtime
{
    IdentityService& GetIdentityService()
    {
        // Process-lifetime singleton; avoid releasing engine-backed BSFixedString
        // storage or joining background work during DLL_PROCESS_DETACH.
        static auto* instance = new IdentityService();
        return *instance;
    }

    std::string IdentityService::CacheKey(const std::string_view canonicalKey, const std::string_view packID)
    {
        return Util::FoldASCII(canonicalKey) + "|" + Util::FoldASCII(packID);
    }

    void IdentityService::Initialize(
        Config::ScanResult scan,
        Config::ManagerConfig config,
        std::filesystem::path configPath,
        const bool configWritable,
        const bool runtimeOperational,
        std::string runtimeWarning)
    {
        const std::scoped_lock lock{ m_mutex };
        m_catalog = std::move(scan.catalog);
        m_config = std::move(config);
        m_configWritable = configWritable;
        m_runtimeOperational = runtimeOperational;
        m_runtimeWarning = std::move(runtimeWarning);
        m_parsedPresetCache.clear();
        m_preparedCache.clear();

        for (const auto& [baseID, assignment] : scan.assignments) {
            if (!assignment) {
                continue;
            }
            const auto key = CacheKey(Config::CanonicalTargetKey(assignment->target), assignment->packID);
            m_preparedCache.emplace(key, assignment);
            if (assignment->preset) {
                m_parsedPresetCache.emplace(key, assignment->preset);
            }
        }

        m_writer.reset();
        if (m_configWritable && !configPath.empty()) {
            m_writer = std::make_shared<Config::AsyncManagerConfigWriter>(std::move(configPath));
        }

        m_initialized = true;
    }

    bool IdentityService::IsInitialized() const noexcept
    {
        const std::scoped_lock lock{ m_mutex };
        return m_initialized;
    }

    void IdentityService::OnWorldReset() noexcept
    {
        const std::scoped_lock lock{ m_mutex };
        GetOverlayRuntime().OnWorldEvent(OverlayPlan::Transition::Reset);
        // Parsed presets are owned. Resolved dependencies contain retired form pointers.
        m_preparedCache.clear();
        m_edited = false;
    }

    ServiceSnapshot IdentityService::Snapshot(const std::unordered_set<std::uint32_t>& nearbyBases) const
    {
        ServiceSnapshot snap{};
        {
            const std::scoped_lock lock{ m_mutex };
            snap.catalog = m_catalog;
            snap.config = m_config;
            snap.runtimeOperational = m_runtimeOperational && GetOverlayRuntime().IsArmed();
            snap.configWritable = m_configWritable;
            if (!m_runtimeWarning.empty()) {
                snap.statusBanner = m_runtimeWarning;
            } else if (m_writer) {
                if (const auto err = m_writer->LastError(); !err.empty()) {
                    snap.statusBanner = "Couldn't save manager.json: " + err;
                }
            }
        }
        GetOverlayRuntime().SnapshotLiveState(snap);
        snap.nearbyBases = nearbyBases;
        return snap;
    }

    bool IdentityService::EnsureCandidatePreparedLocked(
        Config::CatalogNpc& npc,
        Config::CatalogCandidate& candidate,
        Config::ResolverContext* resolverContext)
    {
        const auto cacheKey = CacheKey(npc.canonicalKey, candidate.packID);
        if (const auto it = m_preparedCache.find(cacheKey); it != m_preparedCache.end() && it->second) {
            return true;
        }
        if (candidate.IsFailed()) {
            return false;
        }

        std::shared_ptr<const Config::AppearancePreset> cachedPreset;
        if (const auto presetIt = m_parsedPresetCache.find(cacheKey); presetIt != m_parsedPresetCache.end()) {
            cachedPreset = presetIt->second;
        }

        auto loaded = Config::LoadAndResolveCandidate(
            npc.target,
            candidate,
            m_catalog.packsRoot,
            std::move(cachedPreset),
            resolverContext);
        candidate.parsed = true;
        candidate.avmLayerCount = loaded.avmLayerCount;
        candidate.headPartCount = loaded.headPartCount;
        candidate.presetEditorID = std::move(loaded.presetEditorID);
        candidate.presetSex = std::move(loaded.presetSex);

        if (!loaded.prepared) {
            candidate.status = loaded.failureStatus;
            candidate.issues = std::move(loaded.issues);
            return false;
        }

        if (loaded.prepared->preset) {
            m_parsedPresetCache.insert_or_assign(cacheKey, loaded.prepared->preset);
        }
        m_preparedCache.insert_or_assign(cacheKey, std::move(loaded.prepared));
        return true;
    }

    void IdentityService::EnsureWinningCandidatesPreparedLocked()
    {
        std::optional<Config::PluginLookupCache> plugins;
        std::optional<Config::ResolverContext> resolver;
        bool failed;
        do {
            // Reuse catalog precedence for fallback. Each failed candidate drops out of the next pass.
            Config::RecomputeCatalogState(m_catalog, m_config);
            failed = false;
            for (auto& npc : m_catalog.npcs) {
                if (!npc.activeCandidateIndex || WinnerLocked(npc)) continue;
                if (!resolver) {
                    plugins.emplace(RE::TESDataHandler::GetSingleton());
                    resolver.emplace(Config::ResolverContext{ &*plugins });
                }
                if (!EnsureCandidatePreparedLocked(npc, npc.candidates[*npc.activeCandidateIndex], &*resolver)) {
                    failed = true;
                }
            }
        } while (failed);
    }

    std::shared_ptr<const Config::PreparedAssignment> IdentityService::WinnerLocked(const Config::CatalogNpc& npc) const
    {
        if (!npc.activeCandidateIndex) return {};
        const auto& winner = npc.candidates[*npc.activeCandidateIndex];
        const auto it = m_preparedCache.find(CacheKey(npc.canonicalKey, winner.packID));
        return it == m_preparedCache.end() ? nullptr : it->second;
    }

    std::expected<Config::PreparedAssignmentMap, std::uint32_t> IdentityService::PrepareLiveChangesLocked()
    {
        EnsureWinningCandidatesPreparedLocked();
        Config::PreparedAssignmentMap desired;
        for (const auto& npc : m_catalog.npcs) {
            if (!npc.targetResolved) continue;
            if (auto winner = WinnerLocked(npc)) {
                desired.emplace(npc.runtimeFormID, std::move(winner));
            } else if (npc.activeCandidateIndex ||
                       (npc.SelectionFailed(m_config) && GetOverlayRuntime().HasLiveAppearance(npc.runtimeFormID))) {
                // An unavailable look must never turn into a request to restore vanilla.
                return std::unexpected(npc.runtimeFormID);
            }
        }
        return desired;
    }

    void IdentityService::PersistConfigLocked()
    {
        m_edited = true;
        if (m_writer && m_configWritable) {
            m_writer->ScheduleSave(m_config);
        }
    }

    bool IdentityService::TogglePackEnabled(const std::string_view packID)
    {
        const std::scoped_lock lock{ m_mutex };
        if (!m_initialized) return false;
        const bool nowDisabled = !m_config.IsPackDisabled(packID);
        m_config.SetPackDisabled(packID, nowDisabled);
        EnsureWinningCandidatesPreparedLocked();
        PersistConfigLocked();
        return true;
    }

    bool IdentityService::MovePack(const std::string_view packID, const int delta)
    {
        const std::scoped_lock lock{ m_mutex };
        if (!m_initialized) return false;
        std::vector<std::string> packIDs;
        packIDs.reserve(m_catalog.packs.size());
        for (const auto& pack : m_catalog.packs) {
            packIDs.push_back(pack.id);
        }
        if (!m_config.MovePack(packIDs, packID, delta)) {
            return false;
        }
        EnsureWinningCandidatesPreparedLocked();
        PersistConfigLocked();
        return true;
    }

    bool IdentityService::ResetPackOrder()
    {
        const std::scoped_lock lock{ m_mutex };
        if (!m_initialized) return false;
        m_config.ResetPackOrder();
        EnsureWinningCandidatesPreparedLocked();
        PersistConfigLocked();
        return true;
    }

    bool IdentityService::ResetAllOverrides()
    {
        const std::scoped_lock lock{ m_mutex };
        if (!m_initialized) return false;
        m_config.ResetAll();
        EnsureWinningCandidatesPreparedLocked();
        PersistConfigLocked();
        return true;
    }

    bool IdentityService::SetNpcOverride(
        const std::string_view canonicalKey,
        const Config::NpcOverride& override)
    {
        const std::scoped_lock lock{ m_mutex };
        if (!m_initialized) return false;

        auto npcIt = std::ranges::find_if(m_catalog.npcs, [&](const Config::CatalogNpc& npc) {
            return Util::EqualsASCIIFolded(npc.canonicalKey, canonicalKey);
        });
        if (npcIt == m_catalog.npcs.end()) {
            REX::WARN("[IdentityService] no NPC entry for {}", canonicalKey);
            return false;
        }
        if (!npcIt->targetResolved) {
            REX::WARN("[IdentityService] target NPC {} is not loaded", canonicalKey);
            return false;
        }

        if (override.mode == Config::NpcOverrideMode::kPack) {
            if (m_config.IsPackDisabled(override.pack)) {
                REX::WARN("[IdentityService] pack '{}' is disabled", override.pack);
                return false;
            }
            const auto candidate = std::ranges::find_if(npcIt->candidates,
                [&](std::string_view id) { return Util::EqualsASCIIFolded(id, override.pack); },
                &Config::CatalogCandidate::packID);
            if (candidate == npcIt->candidates.end()) {
                REX::WARN("[IdentityService] pack '{}' has no preset for {}", override.pack, canonicalKey);
                return false;
            }
            if (!EnsureCandidatePreparedLocked(*npcIt, *candidate)) {
                Config::RecomputeCatalogState(m_catalog, m_config);
                return false;
            }
        }

        m_config.SetNpcOverride(npcIt->canonicalKey, override);
        EnsureWinningCandidatesPreparedLocked();
        PersistConfigLocked();
        return true;
    }

    void IdentityService::CommitPendingLiveChanges(std::uint64_t world)
    {
        auto& runtime = GetOverlayRuntime();
        const std::scoped_lock lock{ m_mutex };
        if (!m_initialized || !m_runtimeOperational || world != runtime.WorldGeneration()) return;
        if (!m_edited && !runtime.NeedsReconcile()) return;

        runtime.RequestLiveReconcile(world, PrepareLiveChangesLocked());
        m_edited = false;
    }

    std::expected<bool, AppearanceError> IdentityService::SyncLivePreviewForBase(std::uint64_t world, std::uint32_t id)
    {
        auto& runtime = GetOverlayRuntime();
        std::shared_ptr<const Config::PreparedAssignment> desired;
        {
            const std::scoped_lock lock{ m_mutex };
            if (!m_initialized || !m_runtimeOperational || world != runtime.WorldGeneration()) return false;
            const auto npc = std::ranges::find(m_catalog.npcs, id, &Config::CatalogNpc::runtimeFormID);
            if (npc == m_catalog.npcs.end() || !npc->targetResolved) return false;
            desired = WinnerLocked(*npc);
            if (npc->activeCandidateIndex && !desired) {
                EnsureWinningCandidatesPreparedLocked();
                desired = WinnerLocked(*npc);
            }
            if (!desired && npc->SelectionFailed(m_config)) return false;
            if (!desired && npc->activeCandidateIndex) {
                return std::unexpected(AppearanceError::kRejected);
            }
        }
        return runtime.ApplyPreviewAppearanceOnGameThread(world, id, std::move(desired));
    }

    void IdentityService::FlushConfig()
    {
        std::shared_ptr<Config::AsyncManagerConfigWriter> writer;
        {
            const std::scoped_lock lock{ m_mutex };
            writer = m_writer;
        }
        if (writer) {
            writer->Flush();
        }
    }
}
