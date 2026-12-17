#include "IdentityService.h"

#include "OverlayRuntime.h"
#include "RuntimeSafety.h"
#include "Util/Log.h"
#include "Util/String.h"

#include <format>

namespace Runtime
{
    namespace
    {
        bool SamePrepared(
            const std::shared_ptr<const Config::PreparedAssignment>& a_left,
            const std::shared_ptr<const Config::PreparedAssignment>& a_right) noexcept
        {
            if (a_left == a_right) return true;
            if (!a_left || !a_right) return false;
            return a_left->packID == a_right->packID &&
                   a_left->presetLabel == a_right->presetLabel &&
                   a_left->preset == a_right->preset;
        }
    }

    IdentityService& GetIdentityService()
    {
        static IdentityService instance;
        return instance;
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
        m_preparedCache.clear();
        m_appliedMap = a_scan.assignments;

        for (const auto& [baseID, assignment] : a_scan.assignments) {
            static_cast<void>(baseID);
            if (!assignment) {
                continue;
            }
            const auto key = CacheKey(Config::CanonicalTargetKey(assignment->target), assignment->packID);
            m_preparedCache.emplace(key, assignment);
        }

        m_writer.reset();
        if (m_configWritable && !a_configPath.empty()) {
            m_writer = std::make_unique<Config::AsyncManagerConfigWriter>(std::move(a_configPath));
        }

        m_initialized = true;
    }

    bool IdentityService::IsInitialized() const noexcept
    {
        const std::scoped_lock lock{ m_mutex };
        return m_initialized;
    }

    ServiceSnapshot IdentityService::Snapshot(const std::unordered_set<std::uint32_t>& a_nearbyBases) const
    {
        ServiceSnapshot snap{};
        {
            const std::scoped_lock lock{ m_mutex };
            snap.catalog = m_catalog;
            snap.config = m_config;
            snap.pendingLiveChanges = CountPendingDiffLocked();
            snap.runtimeOperational = m_runtimeOperational && IsRuntimeOperational();
            snap.configWritable = m_configWritable;
            if (!m_runtimeWarning.empty()) {
                snap.statusBanner = m_runtimeWarning;
            } else if (m_writer) {
                if (const auto err = m_writer->LastError(); !err.empty()) {
                    snap.statusBanner = "Could not save manager.json: " + err;
                }
            }
        }
        snap.runtimeStages = GetOverlayRuntime().SnapshotStages();
        snap.nearbyBases = a_nearbyBases;
        return snap;
    }

    bool IdentityService::EnsureCandidatePreparedLocked(
        Config::CatalogNpc& a_npc,
        const std::size_t a_candidateIndex,
        std::string& a_feedback)
    {
        if (!a_npc.targetResolved || a_candidateIndex >= a_npc.candidates.size()) {
            a_feedback = "Target NPC is not resolved in the current load order.";
            return false;
        }
        auto& candidate = a_npc.candidates[a_candidateIndex];
        const auto cacheKey = CacheKey(a_npc.canonicalKey, candidate.packID);
        if (m_preparedCache.contains(cacheKey)) {
            return true;
        }
        if (candidate.IsFailed()) {
            a_feedback = candidate.issues.empty()
                ? std::format("Preset in '{}' is invalid.", candidate.packID)
                : std::format("Cannot use '{}': {} ({})", candidate.packID, candidate.issues.front().code, candidate.issues.front().message);
            return false;
        }

        auto loaded = Config::LoadAndResolveCandidate(a_npc.target, candidate, m_catalog.packsRoot);
        candidate.parsed = true;
        candidate.avmLayerCount = loaded.avmLayerCount;
        candidate.headPartCount = loaded.headPartCount;
        candidate.presetEditorID = std::move(loaded.presetEditorID);
        candidate.presetSex = std::move(loaded.presetSex);

        if (!loaded.prepared) {
            candidate.status = loaded.failureStatus;
            candidate.issues = std::move(loaded.issues);
            a_feedback = candidate.issues.empty()
                ? std::format("Preset in '{}' failed validation.", candidate.packID)
                : std::format("Cannot use '{}': {} ({})", candidate.packID, candidate.issues.front().code, candidate.issues.front().message);
            return false;
        }

        m_preparedCache.emplace(cacheKey, std::move(loaded.prepared));
        return true;
    }

    bool IdentityService::EnsureWinningCandidatesPreparedLocked(std::string& a_feedback)
    {
        bool anySkipped = false;
        Config::RecomputeCatalogState(m_catalog, m_config);
        for (auto& npc : m_catalog.npcs) {
            if (!npc.targetResolved) {
                continue;
            }
            while (npc.activeCandidateIndex.has_value()) {
                const auto idx = *npc.activeCandidateIndex;
                std::string localErr;
                if (EnsureCandidatePreparedLocked(npc, idx, localErr)) {
                    break;
                }
                anySkipped = true;
                if (a_feedback.empty()) {
                    a_feedback = localErr;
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
        Config::RecomputeCatalogState(m_catalog, m_config);
        return !anySkipped;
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

    std::size_t IdentityService::CountPendingDiffLocked() const
    {
        const auto desired = BuildDesiredMapLocked();
        std::size_t diff = 0;
        for (const auto& [baseID, current] : m_appliedMap) {
            const auto it = desired.find(baseID);
            if (it == desired.end() || !SamePrepared(current, it->second)) {
                ++diff;
            }
        }
        for (const auto& [baseID, target] : desired) {
            if (!m_appliedMap.contains(baseID) && target) {
                ++diff;
            }
        }
        return diff;
    }

    void IdentityService::PersistConfigLocked()
    {
        if (m_writer && m_configWritable) {
            m_writer->ScheduleSave(m_config);
        }
    }

    bool IdentityService::TogglePackEnabled(const std::string_view a_packID, std::string& a_feedback)
    {
        const std::scoped_lock lock{ m_mutex };
        if (!m_initialized) return false;
        const bool nowDisabled = !m_config.IsPackDisabled(a_packID);
        m_config.SetPackDisabled(a_packID, nowDisabled);
        std::string validationNote;
        EnsureWinningCandidatesPreparedLocked(validationNote);
        PersistConfigLocked();
        a_feedback = validationNote.empty()
            ? std::format("Pack '{}' {} (applies on close).", a_packID, nowDisabled ? "disabled" : "enabled")
            : validationNote;
        return true;
    }

    bool IdentityService::MovePack(const std::string_view a_packID, const int a_delta, std::string& a_feedback)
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
        std::string validationNote;
        EnsureWinningCandidatesPreparedLocked(validationNote);
        PersistConfigLocked();
        a_feedback = validationNote.empty()
            ? std::format("Moved '{}' {} in priority (applies on close).", a_packID, a_delta < 0 ? "up" : "down")
            : validationNote;
        return true;
    }

    bool IdentityService::ResetPackOrder(std::string& a_feedback)
    {
        const std::scoped_lock lock{ m_mutex };
        if (!m_initialized) return false;
        m_config.ResetPackOrder();
        std::string validationNote;
        EnsureWinningCandidatesPreparedLocked(validationNote);
        PersistConfigLocked();
        a_feedback = validationNote.empty()
            ? "Restored alphabetical pack priority (applies on close)."
            : validationNote;
        return true;
    }

    bool IdentityService::ResetAllOverrides(std::string& a_feedback)
    {
        const std::scoped_lock lock{ m_mutex };
        if (!m_initialized) return false;
        m_config.ResetAll();
        std::string validationNote;
        EnsureWinningCandidatesPreparedLocked(validationNote);
        PersistConfigLocked();
        a_feedback = validationNote.empty()
            ? "Cleared all pack and NPC overrides (applies on close)."
            : validationNote;
        return true;
    }

    bool IdentityService::SetNpcOverride(
        const std::string_view a_canonicalKey,
        const Config::NpcOverride& a_override,
        std::string& a_feedback)
    {
        const std::scoped_lock lock{ m_mutex };
        if (!m_initialized) return false;

        auto npcIt = std::ranges::find_if(m_catalog.npcs, [&](const Config::CatalogNpc& a_npc) {
            return Util::EqualsASCIIFolded(a_npc.canonicalKey, a_canonicalKey);
        });
        if (npcIt == m_catalog.npcs.end()) {
            a_feedback = "NPC entry not found.";
            return false;
        }
        if (!npcIt->targetResolved) {
            a_feedback = "Target NPC is not loaded in this session.";
            return false;
        }

        if (a_override.mode == Config::NpcOverrideMode::kPack) {
            if (m_config.IsPackDisabled(a_override.pack)) {
                a_feedback = std::format("Pack '{}' is currently disabled. Enable it in the Packs tab first.", a_override.pack);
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
                a_feedback = std::format("Pack '{}' has no preset for {}.", a_override.pack, npcIt->displayName);
                return false;
            }
            if (!EnsureCandidatePreparedLocked(*npcIt, *candIdx, a_feedback)) {
                Config::RecomputeCatalogState(m_catalog, m_config);
                return false;
            }
            m_config.SetNpcOverride(npcIt->canonicalKey, a_override);
            Config::RecomputeCatalogState(m_catalog, m_config);
            PersistConfigLocked();
            a_feedback = std::format("{} -> '{}' (applies on close).", npcIt->displayName, a_override.pack);
            return true;
        }

        m_config.SetNpcOverride(npcIt->canonicalKey, a_override);
        std::string validationNote;
        EnsureWinningCandidatesPreparedLocked(validationNote);
        PersistConfigLocked();
        if (a_override.mode == Config::NpcOverrideMode::kVanilla) {
            a_feedback = std::format("{} set to Vanilla (reverts on close).", npcIt->displayName);
        } else {
            a_feedback = validationNote.empty()
                ? std::format("{} set to Auto priority (applies on close).", npcIt->displayName)
                : validationNote;
        }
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
            desired = BuildDesiredMapLocked();
            m_appliedMap = desired;
        }

        if (GetOverlayRuntime().IsArmed()) {
            GetOverlayRuntime().RequestLiveReconcile(std::move(desired));
        }
        REX::INFO("[IdentityService] queued live reconcile for {} changed NPC assignment(s)", diffCount);
        return diffCount;
    }

    bool IdentityService::ApplyLivePreviewForBase(const std::uint32_t a_baseFormID)
    {
        std::shared_ptr<const Config::PreparedAssignment> desired;
        {
            const std::scoped_lock lock{ m_mutex };
            if (!m_initialized || !m_runtimeOperational || a_baseFormID == 0) {
                return false;
            }
            const auto map = BuildDesiredMapLocked();
            if (const auto it = map.find(a_baseFormID); it != map.end()) {
                desired = it->second;
            }
        }
        return GetOverlayRuntime().ApplyPreviewAppearanceOnGameThread(a_baseFormID, desired);
    }

    void IdentityService::FlushConfig()
    {
        if (m_writer) {
            m_writer->Flush();
        }
    }
}
