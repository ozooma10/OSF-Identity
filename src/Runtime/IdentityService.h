#pragma once

#include "Config/IdentityCatalog.h"
#include "Config/ManagerConfig.h"
#include "Config/PackScanner.h"
#include "Config/PreparedAssignment.h"
#include "OverlayPlan.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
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
        std::unordered_set<std::uint32_t> nearbyBases;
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
        [[nodiscard]] ServiceSnapshot Snapshot(const std::unordered_set<std::uint32_t>& a_nearbyBases) const;

        bool TogglePackEnabled(std::string_view a_packID, std::string& a_feedback);
        bool MovePack(std::string_view a_packID, int a_delta, std::string& a_feedback);
        bool ResetPackOrder(std::string& a_feedback);
        bool ResetAllOverrides(std::string& a_feedback);
        bool SetNpcOverride(std::string_view a_canonicalKey, const Config::NpcOverride& a_override, std::string& a_feedback);

        std::size_t CommitPendingLiveChanges();
        void FlushConfig();
        // Applies the current desired appearance for a_baseFormID immediately on the game thread
        // so the 3D MenuPaperDoll puppet reflects live changes inside the menu.
        bool ApplyLivePreviewForBase(std::uint32_t a_baseFormID);

    private:
        [[nodiscard]] static std::string CacheKey(std::string_view a_canonicalKey, std::string_view a_packID);
        bool EnsureWinningCandidatesPreparedLocked(std::string& a_feedback);
        bool EnsureCandidatePreparedLocked(Config::CatalogNpc& a_npc, std::size_t a_candidateIndex, std::string& a_feedback);
        [[nodiscard]] Config::PreparedAssignmentMap BuildDesiredMapLocked() const;
        [[nodiscard]] std::size_t CountPendingDiffLocked() const;
        void PersistConfigLocked();

        mutable std::mutex m_mutex;
        bool m_initialized{ false };
        bool m_runtimeOperational{ false };
        bool m_configWritable{ true };
        std::string m_runtimeWarning;
        Config::IdentityCatalog m_catalog;
        Config::ManagerConfig m_config;
        std::unordered_map<std::string, std::shared_ptr<const Config::PreparedAssignment>> m_preparedCache;
        Config::PreparedAssignmentMap m_appliedMap;
        std::unique_ptr<Config::AsyncManagerConfigWriter> m_writer;
    };

    IdentityService& GetIdentityService();
}
