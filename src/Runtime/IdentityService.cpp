#include "IdentityService.h"

#include "Config/PluginLookup.h"
#include "Config/Resolver.h"
#include "OverlayRuntime.h"
#include "Util/Log.h"
#include "Util/String.h"

#include <algorithm>
#include <format>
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

    std::string IdentityService::CacheKey(const std::string_view a_canonicalKey, const std::string_view a_packID)
    {
        return Util::FoldASCII(a_canonicalKey) + "|" + Util::FoldASCII(a_packID);
    }

    void IdentityService::Initialize(
        Config::ScanResult a_scan,
        Config::ManagerConfig a_config,
        std::filesystem::path a_configPath,
        const bool a_configWritable,
        const bool a_runtimeOperational,
        std::string a_runtimeWarning)
    {
        const std::scoped_lock lock{ m_mutex };
        m_catalog = std::move(a_scan.catalog);
        m_config = std::move(a_config);
        m_configWritable = a_configWritable;
        m_runtimeOperational = a_runtimeOperational;
        m_runtimeWarning = std::move(a_runtimeWarning);
        m_parsedPresetCache.clear();
        m_preparedCache.clear();
        m_appliedState.clear();
        m_previewAppliedState.clear();
        m_appliedState.reserve(a_scan.assignments.size());

        for (const auto& [baseID, assignment] : a_scan.assignments) {
            if (!assignment) {
                continue;
            }
            const auto key = CacheKey(Config::CanonicalTargetKey(assignment->target), assignment->packID);
            m_preparedCache.emplace(key, assignment);
            if (assignment->preset) {
                m_parsedPresetCache.emplace(key, assignment->preset);
            }
            m_appliedState.emplace(baseID, AppliedAssignmentKey{ assignment->packID, assignment->presetLabel });
        }

        m_writer.reset();
        if (m_configWritable && !a_configPath.empty()) {
            m_writer = std::make_shared<Config::AsyncManagerConfigWriter>(std::move(a_configPath));
        }

        m_initialized = true;
    }

    bool IdentityService::IsInitialized() const noexcept
    {
        const std::scoped_lock lock{ m_mutex };
        return m_initialized;
    }

    std::uint64_t IdentityService::WorldGeneration() const noexcept
    {
        return m_worldGeneration.load(std::memory_order_acquire);
    }

    void IdentityService::OnWorldReset() noexcept
    {
        m_worldGeneration.fetch_add(1, std::memory_order_acq_rel);
        const std::scoped_lock lock{ m_mutex };
        // Drop cached PreparedAssignments whose ResolvedAppearanceDependencies
        // hold raw TESRace* / BGSHeadPart* pointers from the retired world.
        // Engine-free m_parsedPresetCache and m_appliedState remain valid.
        m_preparedCache.clear();
        m_previewAppliedState.clear();
    }

    ServiceSnapshot IdentityService::Snapshot(const std::unordered_set<std::uint32_t>& a_nearbyBases) const
    {
        ServiceSnapshot snap{};
        {
            const std::scoped_lock lock{ m_mutex };
            snap.catalog = m_catalog;
            snap.config = m_config;
            snap.pendingReconcileBases = CollectPendingDiffBasesLocked();
            snap.pendingLiveChanges = snap.pendingReconcileBases.size();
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
        snap.runtimeStages = GetOverlayRuntime().SnapshotStages();
        for (const auto touchedID : GetOverlayRuntime().SnapshotPreviewTouchedBases()) {
            snap.pendingReconcileBases.insert(touchedID);
        }
        snap.nearbyBases = a_nearbyBases;
        return snap;
    }

    bool IdentityService::EnsureCandidatePreparedLocked(
        Config::CatalogNpc& a_npc,
        const std::size_t a_candidateIndex,
        Config::ResolverContext* a_resolverContext)
    {
        if (!a_npc.targetResolved || a_candidateIndex >= a_npc.candidates.size()) {
            return false;
        }
        auto& candidate = a_npc.candidates[a_candidateIndex];
        const auto cacheKey = CacheKey(a_npc.canonicalKey, candidate.packID);
        if (m_preparedCache.contains(cacheKey)) {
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
            a_npc.target,
            candidate,
            m_catalog.packsRoot,
            std::move(cachedPreset),
            a_resolverContext);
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
        m_preparedCache.emplace(cacheKey, std::move(loaded.prepared));
        return true;
    }

    void IdentityService::EnsureWinningCandidatesPreparedLocked()
    {
        Config::RecomputeCatalogState(m_catalog, m_config);

        std::optional<Config::PluginLookupCache> pluginCache;
        std::optional<Config::ResolverContext> resolverContext;
        const auto getResolverContext = [&]() -> Config::ResolverContext* {
            if (!resolverContext.has_value()) {
                if (const auto* handler = RE::TESDataHandler::GetSingleton()) {
                    pluginCache.emplace(handler);
                    resolverContext.emplace(Config::ResolverContext{ &*pluginCache });
                }
            }
            return resolverContext ? &*resolverContext : nullptr;
        };

        bool anyChanged = false;
        for (auto& npc : m_catalog.npcs) {
            if (!npc.targetResolved) {
                continue;
            }
            while (npc.activeCandidateIndex.has_value()) {
                const auto idx = *npc.activeCandidateIndex;
                if (m_preparedCache.contains(CacheKey(npc.canonicalKey, npc.candidates[idx].packID))) {
                    break;
                }
                anyChanged = true;
                if (EnsureCandidatePreparedLocked(npc, idx, getResolverContext())) {
                    break;
                }
                // Advance to the next eligible non-failed enabled candidate for this NPC.
                npc.activeCandidateIndex.reset();
                for (std::size_t i = 0; i < npc.candidates.size(); ++i) {
                    const auto& cand = npc.candidates[i];
                    if (!m_config.IsPackDisabled(cand.packID) && !cand.IsFailed()) {
                        npc.activeCandidateIndex = i;
                        break;
                    }
                }
            }
        }
        if (anyChanged) {
            Config::RecomputeCatalogState(m_catalog, m_config);
        }
    }

    Config::PreparedAssignmentMap IdentityService::BuildDesiredMapLocked() const
    {
        Config::PreparedAssignmentMap desired;
        for (const auto& npc : m_catalog.npcs) {
            if (!npc.targetResolved || !npc.activeCandidateIndex.has_value()) {
                continue;
            }
            const auto& winner = npc.candidates[*npc.activeCandidateIndex];
            const auto it = m_preparedCache.find(CacheKey(npc.canonicalKey, winner.packID));
            if (it != m_preparedCache.end() && it->second) {
                desired.emplace(npc.runtimeFormID, it->second);
            }
        }
        return desired;
    }

    std::unordered_set<std::uint32_t> IdentityService::CollectPendingDiffBasesLocked() const
    {
        std::unordered_map<std::uint32_t, AppliedAssignmentKey> desiredKeys;
        desiredKeys.reserve(m_catalog.npcs.size());
        for (const auto& npc : m_catalog.npcs) {
            if (!npc.targetResolved || !npc.activeCandidateIndex.has_value()) {
                continue;
            }
            const auto& winner = npc.candidates[*npc.activeCandidateIndex];
            desiredKeys.emplace(npc.runtimeFormID, AppliedAssignmentKey{ winner.packID, winner.relativeLabel });
        }

        std::unordered_set<std::uint32_t> diffBases;
        for (const auto& [baseID, current] : m_appliedState) {
            const auto it = desiredKeys.find(baseID);
            if (it == desiredKeys.end() || it->second != current) {
                diffBases.insert(baseID);
            }
        }
        for (const auto& [baseID, target] : desiredKeys) {
            static_cast<void>(target);
            if (!m_appliedState.contains(baseID)) {
                diffBases.insert(baseID);
            }
        }
        return diffBases;
    }

    std::size_t IdentityService::CountPendingDiffLocked() const
    {
        return CollectPendingDiffBasesLocked().size();
    }

    void IdentityService::PersistConfigLocked()
    {
        if (m_writer && m_configWritable) {
            m_writer->ScheduleSave(m_config);
        }
    }

    bool IdentityService::TogglePackEnabled(const std::string_view a_packID)
    {
        const std::scoped_lock lock{ m_mutex };
        if (!m_initialized) return false;
        const bool nowDisabled = !m_config.IsPackDisabled(a_packID);
        m_config.SetPackDisabled(a_packID, nowDisabled);
        EnsureWinningCandidatesPreparedLocked();
        PersistConfigLocked();
        return true;
    }

    bool IdentityService::MovePack(const std::string_view a_packID, const int a_delta)
    {
        const std::scoped_lock lock{ m_mutex };
        if (!m_initialized) return false;
        std::vector<std::string> packIDs;
        packIDs.reserve(m_catalog.packs.size());
        for (const auto& pack : m_catalog.packs) {
            packIDs.push_back(pack.id);
        }
        if (!m_config.MovePack(packIDs, a_packID, a_delta)) {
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
        const std::string_view a_canonicalKey,
        const Config::NpcOverride& a_override)
    {
        const std::scoped_lock lock{ m_mutex };
        if (!m_initialized) return false;

        auto npcIt = std::ranges::find_if(m_catalog.npcs, [&](const Config::CatalogNpc& a_npc) {
            return Util::EqualsASCIIFolded(a_npc.canonicalKey, a_canonicalKey);
        });
        if (npcIt == m_catalog.npcs.end()) {
            REX::WARN("[IdentityService] no NPC entry for {}", a_canonicalKey);
            return false;
        }
        if (!npcIt->targetResolved) {
            REX::WARN("[IdentityService] target NPC {} is not loaded", a_canonicalKey);
            return false;
        }

        if (a_override.mode == Config::NpcOverrideMode::kPack) {
            if (m_config.IsPackDisabled(a_override.pack)) {
                REX::WARN("[IdentityService] pack '{}' is disabled", a_override.pack);
                return false;
            }
            std::optional<std::size_t> candIdx;
            for (std::size_t i = 0; i < npcIt->candidates.size(); ++i) {
                if (Util::EqualsASCIIFolded(npcIt->candidates[i].packID, a_override.pack)) {
                    candIdx = i;
                    break;
                }
            }
            if (!candIdx.has_value()) {
                REX::WARN("[IdentityService] pack '{}' has no preset for {}", a_override.pack, a_canonicalKey);
                return false;
            }
            if (!EnsureCandidatePreparedLocked(*npcIt, *candIdx)) {
                Config::RecomputeCatalogState(m_catalog, m_config);
                return false;
            }
            m_config.SetNpcOverride(npcIt->canonicalKey, a_override);
            Config::RecomputeCatalogState(m_catalog, m_config);
            PersistConfigLocked();
            return true;
        }

        m_config.SetNpcOverride(npcIt->canonicalKey, a_override);
        EnsureWinningCandidatesPreparedLocked();
        PersistConfigLocked();
        return true;
    }

    std::size_t IdentityService::CommitPendingLiveChanges()
    {
        Config::PreparedAssignmentMap desired;
        std::size_t diffCount = 0;
        const bool touched = GetOverlayRuntime().HasPreviewTouchedBases();
        {
            const std::scoped_lock lock{ m_mutex };
            if (!m_initialized || !m_runtimeOperational) {
                return 0;
            }
            diffCount = CountPendingDiffLocked();
            if (diffCount == 0 && !touched) {
                return 0;
            }
            // Re-resolve any active winners whose cached form pointers were dropped
            // across a GameResetEvent before constructing the live reconcile map.
            EnsureWinningCandidatesPreparedLocked();
            diffCount = CountPendingDiffLocked();
            desired = BuildDesiredMapLocked();
            m_appliedState.clear();
            m_appliedState.reserve(desired.size());
            for (const auto& [baseID, assign] : desired) {
                if (assign) {
                    m_appliedState.emplace(baseID, AppliedAssignmentKey{ assign->packID, assign->presetLabel });
                }
            }
            m_previewAppliedState.clear();
        }

        if (GetOverlayRuntime().IsArmed()) {
            GetOverlayRuntime().RequestLiveReconcile(std::move(desired));
        }
        REX::INFO("[IdentityService] queued live reconcile for {} changed NPC assignment(s)", diffCount);
        return diffCount;
    }

    void IdentityService::SyncAppliedState(std::unordered_map<std::uint32_t, AppliedAssignmentKey> a_applied) noexcept
    {
        const std::scoped_lock lock{ m_mutex };
        m_appliedState = std::move(a_applied);
        m_previewAppliedState.clear();
    }

    bool IdentityService::SyncLivePreviewForBase(const std::uint32_t a_baseFormID)
    {
        std::shared_ptr<const Config::PreparedAssignment> desired;
        std::optional<AppliedAssignmentKey> desiredKey;
        {
            const std::scoped_lock lock{ m_mutex };
            if (!m_initialized || !m_runtimeOperational || a_baseFormID == 0) {
                return false;
            }
            const auto npcIt = std::ranges::find_if(m_catalog.npcs, [&](const Config::CatalogNpc& a_npc) {
                return a_npc.targetResolved && a_npc.runtimeFormID == a_baseFormID;
            });
            std::optional<AppliedAssignmentKey> currentKey;
            if (const auto prevIt = m_previewAppliedState.find(a_baseFormID); prevIt != m_previewAppliedState.end()) {
                currentKey = prevIt->second;
            } else if (const auto appIt = m_appliedState.find(a_baseFormID); appIt != m_appliedState.end()) {
                currentKey = appIt->second;
            }

            if (npcIt != m_catalog.npcs.end() && npcIt->activeCandidateIndex.has_value()) {
                const auto& winner = npcIt->candidates[*npcIt->activeCandidateIndex];
                desiredKey = AppliedAssignmentKey{ winner.packID, winner.relativeLabel };
            }
            if (currentKey == desiredKey) {
                return false;
            }

            if (npcIt != m_catalog.npcs.end()) {
                desiredKey.reset();
                while (npcIt->activeCandidateIndex.has_value()) {
                    const auto idx = *npcIt->activeCandidateIndex;
                    if (EnsureCandidatePreparedLocked(*npcIt, idx)) {
                        const auto& winner = npcIt->candidates[idx];
                        if (const auto it = m_preparedCache.find(CacheKey(npcIt->canonicalKey, winner.packID));
                            it != m_preparedCache.end() && it->second) {
                            desired = it->second;
                            desiredKey = AppliedAssignmentKey{ winner.packID, winner.relativeLabel };
                        }
                        break;
                    }
                    Config::RecomputeCatalogState(m_catalog, m_config);
                }
            }
            if (currentKey == desiredKey) {
                return false;
            }
        }

        const bool applied = GetOverlayRuntime().ApplyPreviewAppearanceOnGameThread(a_baseFormID, desired);
        if (applied) {
            const std::scoped_lock lock{ m_mutex };
            m_previewAppliedState.insert_or_assign(a_baseFormID, std::move(desiredKey));
        }
        return applied;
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
