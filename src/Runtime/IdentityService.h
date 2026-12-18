#pragma once

#include "Config/IdentityCatalog.h"
#include "Config/ManagerConfig.h"
#include "Config/PackScanner.h"
#include "Config/PreparedAssignment.h"
#include "OverlayPlan.h"

#include <expected>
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
    struct ServiceSnapshot
    {
        Config::IdentityCatalog catalog;
        Config::ManagerConfig config;
        std::unordered_map<std::uint32_t, OverlayPlan::Stage> runtimeStages;
        std::unordered_map<std::uint32_t, AppearanceError> failures;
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
            Config::ScanResult scan,
            Config::ManagerConfig config,
            std::filesystem::path configPath,
            bool configWritable,
            bool runtimeOperational,
            std::string runtimeWarning = {});

        [[nodiscard]] bool IsInitialized() const noexcept;
        void OnWorldReset() noexcept;
        [[nodiscard]] ServiceSnapshot Snapshot(const std::unordered_set<std::uint32_t>& nearbyBases) const;

        bool TogglePackEnabled(std::string_view packID);
        bool MovePack(std::string_view packID, int delta);
        bool ResetPackOrder();
        bool ResetAllOverrides();
        bool SetNpcOverride(std::string_view canonicalKey, const Config::NpcOverride& override);

        void CommitPendingLiveChanges(std::uint64_t world);
        void FlushConfig();
        [[nodiscard]] std::expected<bool, AppearanceError> SyncLivePreviewForBase(std::uint64_t world, std::uint32_t id);

    private:
        [[nodiscard]] static std::string CacheKey(std::string_view canonicalKey, std::string_view packID);
        void EnsureWinningCandidatesPreparedLocked();
        bool EnsureCandidatePreparedLocked(
            const Config::CatalogNpc& npc,
            Config::CatalogCandidate& candidate,
            Config::ResolverContext* resolverContext = nullptr);
        [[nodiscard]] std::expected<Config::PreparedAssignmentMap, std::uint32_t> PrepareLiveChangesLocked();
        [[nodiscard]] std::shared_ptr<const Config::PreparedAssignment> WinnerLocked(const Config::CatalogNpc& npc) const;
        void PersistConfigLocked();

        mutable std::mutex m_mutex;
        bool m_edited{};
        bool m_initialized{ false };
        bool m_runtimeOperational{ false };
        bool m_configWritable{ true };
        std::string m_runtimeWarning;
        Config::IdentityCatalog m_catalog;
        Config::ManagerConfig m_config;
        std::unordered_map<std::string, std::shared_ptr<const Config::AppearancePreset>> m_parsedPresetCache;
        std::unordered_map<std::string, std::shared_ptr<const Config::PreparedAssignment>> m_preparedCache;
        std::shared_ptr<Config::AsyncManagerConfigWriter> m_writer;
    };

    IdentityService& GetIdentityService();
}
