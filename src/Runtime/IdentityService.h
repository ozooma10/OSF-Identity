#pragma once

#include "Config/IdentityCatalog.h"
#include "Config/ManagerConfig.h"
#include "Config/PackScanner.h"
#include "Config/PreparedAssignment.h"
#include "OverlayPlan.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace Runtime
{
    struct AppliedAssignmentKey
    {
        std::string packID;
        std::string presetLabel;

        bool operator==(const AppliedAssignmentKey&) const = default;
    };

    struct ServiceSnapshot
    {
        Config::IdentityCatalog catalog;
        Config::ManagerConfig config;
        std::unordered_map<std::uint32_t, OverlayPlan::Stage> runtimeStages;
        std::unordered_set<std::uint32_t> nearbyBases;
        std::unordered_set<std::uint32_t> pendingReconcileBases;
        std::size_t pendingLiveChanges{ 0 };
        bool runtimeOperational{ false };
        bool configWritable{ true };
        std::string statusBanner;
    };

    class IdentityService
    {
    public:
        void Initialize(
            Config::ScanResult a_scan,
            Config::ManagerConfig a_config,
            std::filesystem::path a_configPath,
            bool a_configWritable,
            bool a_runtimeOperational,
            std::string a_runtimeWarning = {});

        [[nodiscard]] bool IsInitialized() const noexcept;
        [[nodiscard]] std::uint64_t WorldGeneration() const noexcept;
        void OnWorldReset() noexcept;
        [[nodiscard]] ServiceSnapshot Snapshot(const std::unordered_set<std::uint32_t>& a_nearbyBases) const;

        bool TogglePackEnabled(std::string_view a_packID);
        bool MovePack(std::string_view a_packID, int a_delta);
        bool ResetPackOrder();
        bool ResetAllOverrides();
        bool SetNpcOverride(std::string_view a_canonicalKey, const Config::NpcOverride& a_override);

        std::size_t CommitPendingLiveChanges();
        void SyncAppliedState(std::unordered_map<std::uint32_t, AppliedAssignmentKey> a_applied) noexcept;
        void FlushConfig();
        // Ensures the live TESNPC matches the current desired appearance on the game thread
        // so the 3D MenuPaperDoll puppet reflects pack/NPC edits immediately. Returns true
        // only when the base TESNPC was actually mutated (so callers can reload the puppet).
        bool SyncLivePreviewForBase(std::uint32_t a_baseFormID);

    private:
        [[nodiscard]] static std::string CacheKey(std::string_view a_canonicalKey, std::string_view a_packID);
        void EnsureWinningCandidatesPreparedLocked();
        bool EnsureCandidatePreparedLocked(
            Config::CatalogNpc& a_npc,
            std::size_t a_candidateIndex,
            Config::ResolverContext* a_resolverContext = nullptr);
        [[nodiscard]] Config::PreparedAssignmentMap BuildDesiredMapLocked() const;
        [[nodiscard]] std::size_t CountPendingDiffLocked() const;
        [[nodiscard]] std::unordered_set<std::uint32_t> CollectPendingDiffBasesLocked() const;
        void PersistConfigLocked();

        mutable std::mutex m_mutex;
        std::atomic<std::uint64_t> m_worldGeneration{ 0 };
        bool m_initialized{ false };
        bool m_runtimeOperational{ false };
        bool m_configWritable{ true };
        std::string m_runtimeWarning;
        Config::IdentityCatalog m_catalog;
        Config::ManagerConfig m_config;
        std::unordered_map<std::string, std::shared_ptr<const Config::AppearancePreset>> m_parsedPresetCache;
        std::unordered_map<std::string, std::shared_ptr<const Config::PreparedAssignment>> m_preparedCache;
        std::unordered_map<std::uint32_t, AppliedAssignmentKey> m_appliedState;
        std::unordered_map<std::uint32_t, std::optional<AppliedAssignmentKey>> m_previewAppliedState;
        std::shared_ptr<Config::AsyncManagerConfigWriter> m_writer;
    };

    IdentityService& GetIdentityService();
}
