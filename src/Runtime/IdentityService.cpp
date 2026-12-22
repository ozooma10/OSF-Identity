#include "IdentityService.h"

#include "Config/ConfigDetail.h"
#include "Config/PluginLookup.h"
#include "Config/Preset.h"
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

    std::string IdentityService::CacheKey(const std::string_view canonicalKey, const std::string_view packID)
    {
        return Util::FoldASCII(canonicalKey) + "|" + Util::FoldASCII(packID);
    }

    void IdentityService::Initialize(
        Config::ScanResult scan,
        Config::ManagerConfigLoadResult configLoad,
        std::filesystem::path configPath,
        std::filesystem::path studioDir,
        const bool runtimeOperational,
        std::string runtimeWarning)
    {
        const std::scoped_lock lock{ m_mutex };
        m_catalog = std::move(scan.catalog);
        m_config = std::move(configLoad.config);
        m_studioDir = std::move(studioDir);
        m_runtimeOperational = runtimeOperational;
        m_statusBanner = std::move(runtimeWarning);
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
        if (configLoad.CanSave()) {
            m_writer = std::make_shared<Config::AsyncManagerConfigWriter>(std::move(configPath));
        } else {
            if (!m_statusBanner.empty()) m_statusBanner += " ";
            m_statusBanner += "Session only. " + configLoad.error;
        }

        m_studioWriter.reset();
        if (!m_studioDir.empty()) {
            m_studioWriter = std::make_shared<Config::AsyncStudioPresetWriter>(m_studioDir);
        }

        m_initialized = true;
    }

    bool IdentityService::IsOperational() const noexcept
    {
        const std::scoped_lock lock{ m_mutex };
        return m_initialized && m_runtimeOperational && GetOverlayRuntime().IsArmed();
    }

    void IdentityService::OnWorldReset() noexcept
    {
        const std::scoped_lock lock{ m_mutex };
        GetOverlayRuntime().OnWorldEvent(OverlayPlan::Transition::Reset);
        // Parsed presets are owned. Resolved dependencies contain retired form pointers.
        m_preparedCache.clear();
        m_edited = false;
    }

    ServiceSnapshot IdentityService::Snapshot() const
    {
        ServiceSnapshot snap{};
        snap.nearbyBases = GetOverlayRuntime().SnapshotNearbyConfiguredBases();
        {
            const std::scoped_lock lock{ m_mutex };
            snap.catalog = m_catalog;
            snap.config = m_config;
            snap.runtimeOperational = m_runtimeOperational && GetOverlayRuntime().IsArmed();
            snap.statusBanner = m_statusBanner;
            snap.configWriter = m_writer;
        }
        GetOverlayRuntime().SnapshotLiveState(snap);
        return snap;
    }

    bool IdentityService::EnsureCandidatePreparedLocked(
        const Config::CatalogNpc& npc,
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
        auto prepared = std::move(loaded).ApplyTo(candidate);
        if (!prepared) return false;
        m_parsedPresetCache.insert_or_assign(cacheKey, prepared->preset);
        m_preparedCache.insert_or_assign(cacheKey, std::move(prepared));
        return true;
    }

    void IdentityService::EnsureWinningCandidatesPreparedLocked()
    {
        std::optional<Config::PluginLookupCache> plugins;
        std::optional<Config::ResolverContext> resolver;
        Config::RecomputeCatalogState(m_catalog, m_config, [&](const auto& npc, auto& candidate) {
            if (!resolver) {
                if (m_preparedCache.contains(CacheKey(npc.canonicalKey, candidate.packID))) return;
                plugins.emplace(RE::TESDataHandler::GetSingleton());
                resolver.emplace(Config::ResolverContext{ &*plugins });
            }
            EnsureCandidatePreparedLocked(npc, candidate, &*resolver);
        });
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
        if (m_writer) {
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
        std::shared_ptr<Config::AsyncStudioPresetWriter> studioWriter;
        {
            const std::scoped_lock lock{ m_mutex };
            writer = m_writer;
            studioWriter = m_studioWriter;
        }
        if (writer) {
            writer->Flush();
        }
        if (studioWriter) {
            studioWriter->Flush();
        }
    }

    StudioNpcStatus IdentityService::QueryNpcStatus(const std::uint32_t configuredBaseId) const
    {
        StudioNpcStatus status{};
        const auto& runtime = GetOverlayRuntime();
        {
            const std::scoped_lock lock{ m_mutex };
            status.operational = m_initialized && m_runtimeOperational && runtime.IsArmed();
            if (!status.operational || configuredBaseId == 0) {
                return status;
            }
            const auto npcIt = std::ranges::find(m_catalog.npcs, configuredBaseId, &Config::CatalogNpc::runtimeFormID);
            if (npcIt != m_catalog.npcs.end() && npcIt->targetResolved) {
                for (const auto& cand : npcIt->candidates) {
                    if (Util::EqualsASCIIFolded(cand.packID, Config::kStudioPackID)) {
                        status.hasStudioOverride = true;
                    } else if (!cand.IsFailed()) {
                        status.hasPackOverride = true;
                    }
                }
                if (npcIt->activeCandidateIndex) {
                    status.activePack = npcIt->candidates[*npcIt->activeCandidateIndex].packID;
                }
            }
        }

        ServiceSnapshot live;
        runtime.SnapshotLiveState(live);
        if (const auto stage = live.runtimeStages.find(configuredBaseId);
            stage != live.runtimeStages.end() && stage->second == OverlayPlan::Stage::Disabled) {
            status.failed = true;
        } else if (live.failures.contains(configuredBaseId)) {
            status.failed = true;
        }
        return status;
    }

    std::vector<StudioOverrideSummary> IdentityService::EnumerateStudioOverrides() const
    {
        std::vector<StudioOverrideSummary> out;
        const std::scoped_lock lock{ m_mutex };
        if (!m_initialized) {
            return out;
        }
        for (const auto& npc : m_catalog.npcs) {
            for (std::size_t i = 0; i < npc.candidates.size(); ++i) {
                if (!Util::EqualsASCIIFolded(npc.candidates[i].packID, Config::kStudioPackID)) {
                    continue;
                }
                out.push_back(StudioOverrideSummary{
                    .plugin = npc.target.plugin,
                    .localFormId = npc.target.localFormID,
                    .runtimeBaseId = npc.targetResolved ? npc.runtimeFormID : 0u,
                    .displayName = npc.displayName,
                    .active = npc.activeCandidateIndex.has_value() && *npc.activeCandidateIndex == i
                });
                break;
            }
        }
        return out;
    }

    bool IdentityService::CommitStudioPreset(
        const std::string_view plugin,
        const std::uint32_t localFormId,
        const std::uint32_t liveCloneBaseId,
        const std::string_view ckNpcJson,
        std::string& errorOut)
    {
        errorOut.clear();
        if (!Config::Detail::IsPluginName(plugin) || localFormId == 0 || localFormId > 0x00FFFFFFu || ckNpcJson.empty()) {
            errorOut = "Invalid NPC target or empty preset payload.";
            return false;
        }

        std::filesystem::path studioDir;
        std::shared_ptr<Config::AsyncStudioPresetWriter> studioWriter;
        {
            const std::scoped_lock lock{ m_mutex };
            if (!m_initialized || !m_runtimeOperational || !GetOverlayRuntime().IsArmed()) {
                errorOut = "OSF Identity runtime is not operational.";
                return false;
            }
            studioDir = m_studioDir;
            studioWriter = m_studioWriter;
        }

        const auto studioPath = Config::StudioPresetPath(studioDir, plugin, localFormId);
        if (!studioPath || !studioWriter) {
            errorOut = "OSF Identity Studio storage directory is unavailable.";
            return false;
        }

        auto parsed = Config::ParseCkPreset(ckNpcJson, *studioPath);
        if (!parsed.preset) {
            errorOut = parsed.issues.empty()
                ? "Could not parse Studio preset JSON."
                : parsed.issues.front().message;
            return false;
        }

        const auto* handler = RE::TESDataHandler::GetSingleton();
        if (!handler) {
            errorOut = "TESDataHandler is unavailable.";
            return false;
        }

        const Config::Target target{ std::string(plugin), localFormId };
        const Config::PluginLookupCache plugins{ handler };
        auto* baseNpc = Config::ResolveTarget(target, plugins);
        if (!baseNpc) {
            errorOut = "Could not resolve target NPC base record.";
            return false;
        }

        Config::ResolverContext resolver{ &plugins };
        auto resolvedDeps = Config::ResolveAppearanceDependencies(*parsed.preset, baseNpc, &resolver);
        if (!resolvedDeps.Complete()) {
            errorOut = resolvedDeps.issues.empty()
                ? "Studio preset failed dependency validation."
                : resolvedDeps.issues.front().message;
            return false;
        }

        const auto canonicalKey = Config::CanonicalTargetKey(target);
        const auto relativeLabel = std::format("{}/{}/{:08X}.npc", Config::kStudioPackID, target.plugin, target.localFormID);
        auto sharedPreset = std::make_shared<const Config::AppearancePreset>(std::move(*parsed.preset));
        auto prepared = std::make_shared<const Config::PreparedAssignment>(Config::PreparedAssignment{
            .target = target,
            .packID = std::string(Config::kStudioPackID),
            .presetLabel = relativeLabel,
            .preset = sharedPreset,
            .dependencies = std::move(resolvedDeps)
        });

        const auto avmCount = sharedPreset->postBlendLayers.size();
        const auto headPartCount = sharedPreset->uniqueHeadParts.size() +
            sharedPreset->miscHeadParts.size() + sharedPreset->headPartForms.size();
        const auto presetEdid = sharedPreset->npcFormEditorID;
        const auto presetSex = sharedPreset->sex == Config::PresetSex::kFemale ? "Female" : "Male";

        const auto safeName = [&]() -> std::string {
            if (const char* name = baseNpc->GetFullName(); name && *name) return name;
            if (const char* edid = baseNpc->GetFormEditorID(); edid && *edid) return edid;
            return canonicalKey;
        }();
        const auto raceName = [&]() -> std::string {
            if (const auto* race = baseNpc->GetRace()) {
                if (const char* name = race->GetFullName(); name && *name) return name;
                if (const char* edid = race->GetFormEditorID(); edid && *edid) return edid;
            }
            return {};
        }();

        if (!studioWriter->ScheduleWrite(*studioPath, std::string(ckNpcJson))) {
            errorOut = "Could not queue Studio preset write.";
            return false;
        }

        const auto world = GetOverlayRuntime().WorldGeneration();
        {
            const std::scoped_lock lock{ m_mutex };
            if (!m_initialized || !m_runtimeOperational) {
                errorOut = "OSF Identity runtime became unavailable.";
                return false;
            }

            const bool hadStudioPack = std::ranges::any_of(m_catalog.packs, [](const Config::CatalogPack& p) {
                return Util::EqualsASCIIFolded(p.id, Config::kStudioPackID);
            });
            if (!hadStudioPack) {
                m_catalog.packs.push_back(Config::CatalogPack{
                    .id = std::string(Config::kStudioPackID),
                    .rootPath = studioDir
                });
                if (!m_config.PackPriorityRank(Config::kStudioPackID).has_value()) {
                    m_config.packOrder.insert(m_config.packOrder.begin(), std::string(Config::kStudioPackID));
                }
            }
            // Ensure CharUI Studio is enabled when explicitly saving from Studio.
            m_config.SetPackDisabled(Config::kStudioPackID, false);

            auto npcIt = std::ranges::find_if(m_catalog.npcs, [&](const Config::CatalogNpc& n) {
                return (n.targetResolved && n.runtimeFormID == baseNpc->GetFormID()) ||
                       Util::EqualsASCIIFolded(n.canonicalKey, canonicalKey);
            });
            bool addedNpc = false;
            if (npcIt == m_catalog.npcs.end()) {
                auto& added = m_catalog.npcs.emplace_back();
                added.canonicalKey = canonicalKey;
                added.target = target;
                added.runtimeFormID = baseNpc->GetFormID();
                added.displayName = safeName;
                if (const char* edid = baseNpc->GetFormEditorID()) added.editorID = edid;
                added.raceName = raceName;
                added.sex = baseNpc->IsFemale() ? "Female" : "Male";
                added.isUnique = baseNpc->IsUnique();
                added.targetResolved = true;
                npcIt = std::prev(m_catalog.npcs.end());
                addedNpc = true;
            }

            auto candIt = std::ranges::find_if(npcIt->candidates, [](const Config::CatalogCandidate& c) {
                return Util::EqualsASCIIFolded(c.packID, Config::kStudioPackID);
            });
            if (candIt == npcIt->candidates.end()) {
                candIt = npcIt->candidates.emplace(npcIt->candidates.end());
            }
            candIt->packID = std::string(Config::kStudioPackID);
            candIt->presetPath = *studioPath;
            candIt->sourcePath = *studioPath;
            candIt->relativeLabel = relativeLabel;
            candIt->fileName = studioPath->filename().string();
            candIt->format = ".npc";
            candIt->referencedPreset.clear();
            candIt->status = Config::CandidateStatus::kActive;
            candIt->parsed = true;
            candIt->avmLayerCount = avmCount;
            candIt->headPartCount = headPartCount;
            candIt->presetEditorID = presetEdid;
            candIt->presetSex = presetSex;
            candIt->issues.clear();

            const auto key = CacheKey(npcIt->canonicalKey, Config::kStudioPackID);
            m_parsedPresetCache.insert_or_assign(key, sharedPreset);
            m_preparedCache.insert_or_assign(key, prepared);

            // Guarantee the newly saved Studio look wins immediately even if the NPC had an older
            // Vanilla/Pack pin or the user moved CharUI Studio lower in pack priority.
            const auto studioRank = m_config.PackPriorityRank(Config::kStudioPackID);
            const bool studioIsTop = studioRank.has_value() && *studioRank == 0;
            if (studioIsTop && npcIt->candidates.size() == 1) {
                m_config.SetNpcOverride(npcIt->canonicalKey, Config::NpcOverride{ Config::NpcOverrideMode::kAuto });
            } else if (!studioIsTop || m_config.GetNpcOverride(npcIt->canonicalKey).mode != Config::NpcOverrideMode::kAuto) {
                m_config.SetNpcOverride(npcIt->canonicalKey, Config::NpcOverride{
                    Config::NpcOverrideMode::kPack, std::string(Config::kStudioPackID) });
            }

            if (addedNpc) {
                std::ranges::sort(m_catalog.npcs, [](const Config::CatalogNpc& left, const Config::CatalogNpc& right) {
                    if (const int cmp = Util::CompareASCIIFolded(left.displayName, right.displayName); cmp != 0) {
                        return cmp < 0;
                    }
                    return Util::CompareASCIIFolded(left.canonicalKey, right.canonicalKey) < 0;
                });
            }

            EnsureWinningCandidatesPreparedLocked();
            PersistConfigLocked();
            m_edited = false;
        }

        if (!GetOverlayRuntime().ApplyStudioChange(world, baseNpc->GetFormID(), liveCloneBaseId, prepared, false)) {
            errorOut = "Could not apply Studio preset to runtime NPC.";
            return false;
        }
        return true;
    }

    bool IdentityService::ClearStudioPreset(
        const std::string_view plugin,
        const std::uint32_t localFormId,
        const std::uint32_t liveCloneBaseId,
        const bool forceVanilla)
    {
        if (!Config::Detail::IsPluginName(plugin) || localFormId == 0 || localFormId > 0x00FFFFFFu) {
            return false;
        }

        const auto canonicalKey = Config::CanonicalTargetKey(plugin, localFormId);
        std::uint32_t runtimeBaseId = 0;
        std::shared_ptr<const Config::PreparedAssignment> fallback;
        std::filesystem::path fileToDelete;
        std::shared_ptr<Config::AsyncStudioPresetWriter> studioWriter;

        const auto world = GetOverlayRuntime().WorldGeneration();
        {
            const std::scoped_lock lock{ m_mutex };
            if (!m_initialized || !m_runtimeOperational || !GetOverlayRuntime().IsArmed()) {
                return false;
            }
            studioWriter = m_studioWriter;
            if (const auto path = Config::StudioPresetPath(m_studioDir, plugin, localFormId)) {
                fileToDelete = *path;
            }

            const auto npcIt = std::ranges::find_if(m_catalog.npcs, [&](const Config::CatalogNpc& n) {
                return Util::EqualsASCIIFolded(n.canonicalKey, canonicalKey);
            });
            if (npcIt != m_catalog.npcs.end()) {
                if (npcIt->targetResolved) {
                    runtimeBaseId = npcIt->runtimeFormID;
                }
                const auto cacheKey = CacheKey(npcIt->canonicalKey, Config::kStudioPackID);
                m_parsedPresetCache.erase(cacheKey);
                m_preparedCache.erase(cacheKey);

                std::erase_if(npcIt->candidates, [](const Config::CatalogCandidate& c) {
                    return Util::EqualsASCIIFolded(c.packID, Config::kStudioPackID);
                });

                const auto prevOverride = m_config.GetNpcOverride(npcIt->canonicalKey);
                if (forceVanilla) {
                    m_config.SetNpcOverride(npcIt->canonicalKey, Config::NpcOverride{ Config::NpcOverrideMode::kVanilla });
                } else if (prevOverride.mode == Config::NpcOverrideMode::kPack &&
                           Util::EqualsASCIIFolded(prevOverride.pack, Config::kStudioPackID)) {
                    m_config.SetNpcOverride(npcIt->canonicalKey, Config::NpcOverride{ Config::NpcOverrideMode::kAuto });
                }

                if (npcIt->candidates.empty()) {
                    if (!forceVanilla) {
                        m_config.SetNpcOverride(npcIt->canonicalKey, Config::NpcOverride{ Config::NpcOverrideMode::kAuto });
                    }
                    m_catalog.npcs.erase(npcIt);
                }
            }

            const bool anyStudioLeft = std::ranges::any_of(m_catalog.npcs, [](const Config::CatalogNpc& n) {
                return std::ranges::any_of(n.candidates, [](const Config::CatalogCandidate& c) {
                    return Util::EqualsASCIIFolded(c.packID, Config::kStudioPackID);
                });
            });
            if (!anyStudioLeft) {
                std::erase_if(m_catalog.packs, [](const Config::CatalogPack& p) {
                    return Util::EqualsASCIIFolded(p.id, Config::kStudioPackID);
                });
            }

            EnsureWinningCandidatesPreparedLocked();
            if (runtimeBaseId != 0) {
                const auto updatedIt = std::ranges::find(m_catalog.npcs, runtimeBaseId, &Config::CatalogNpc::runtimeFormID);
                if (updatedIt != m_catalog.npcs.end()) {
                    fallback = WinnerLocked(*updatedIt);
                }
            }
            PersistConfigLocked();
            m_edited = false;
        }

        if (studioWriter && !fileToDelete.empty()) {
            (void)studioWriter->ScheduleDelete(fileToDelete);
        }

        if (runtimeBaseId == 0) {
            if (const auto* handler = RE::TESDataHandler::GetSingleton()) {
                const Config::PluginLookupCache plugins{ handler };
                if (auto* npc = Config::ResolveTarget(Config::Target{ std::string(plugin), localFormId }, plugins)) {
                    runtimeBaseId = npc->GetFormID();
                }
            }
        }
        if (runtimeBaseId == 0) {
            return true;
        }
        return GetOverlayRuntime().ApplyStudioChange(world, runtimeBaseId, liveCloneBaseId, std::move(fallback), true);
    }
}
