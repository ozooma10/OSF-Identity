#pragma once

#include "Config/IdentityCatalog.h"
#include "Config/ManagerConfig.h"
#include "Config/PackScanner.h"
#include "Config/PreparedAssignment.h"
#include "Config/StudioStore.h"
#include "ServiceSnapshot.h"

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

namespace Runtime
{
    struct StudioNpcStatus
    {
        bool operational{};
        bool hasStudioOverride{};
        bool hasPackOverride{};
        bool failed{};
        std::string activePack;
    };

    struct StudioOverrideSummary
    {
        std::string plugin;
        std::uint32_t localFormId{};
        std::uint32_t runtimeBaseId{};
        std::string displayName;
        bool active{};
    };

    class IdentityService
    {
    public:
        void Initialize(
            Config::ScanResult scan,
            Config::ManagerConfigLoadResult configLoad,
            std::filesystem::path configPath,
            std::filesystem::path studioDir,
            bool runtimeOperational,
            std::string runtimeWarning = {});

        void OnWorldReset() noexcept;
        [[nodiscard]] bool IsOperational() const noexcept;
        [[nodiscard]] ServiceSnapshot Snapshot() const;

        bool TogglePackEnabled(std::string_view packID);
        bool MovePack(std::string_view packID, int delta);
        bool ResetPackOrder();
        bool SetNpcOverride(std::string_view canonicalKey, const Config::NpcOverride& override);

        void CommitPendingLiveChanges(std::uint64_t world);
        void FlushConfig();
        [[nodiscard]] std::expected<bool, AppearanceError> SyncLivePreviewForBase(std::uint64_t world, std::uint32_t id);

        [[nodiscard]] StudioNpcStatus QueryNpcStatus(std::uint32_t configuredBaseId) const;
        [[nodiscard]] std::vector<StudioOverrideSummary> EnumerateStudioOverrides() const;
        [[nodiscard]] bool CommitStudioPreset(
            std::string_view plugin,
            std::uint32_t localFormId,
            std::uint32_t liveCloneBaseId,
            std::string_view ckNpcJson,
            std::string& errorOut);
        [[nodiscard]] bool ClearStudioPreset(
            std::string_view plugin,
            std::uint32_t localFormId,
            std::uint32_t liveCloneBaseId,
            bool forceVanilla);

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
        std::string m_statusBanner;
        Config::IdentityCatalog m_catalog;
        Config::ManagerConfig m_config;
        std::unordered_map<std::string, std::shared_ptr<const Config::AppearancePreset>> m_parsedPresetCache;
        std::unordered_map<std::string, std::shared_ptr<const Config::PreparedAssignment>> m_preparedCache;
        std::filesystem::path m_studioDir;
        std::shared_ptr<Config::AsyncManagerConfigWriter> m_writer;
        std::shared_ptr<Config::AsyncStudioPresetWriter> m_studioWriter;
    };

    IdentityService& GetIdentityService();
}
