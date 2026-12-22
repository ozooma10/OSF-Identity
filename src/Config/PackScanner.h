#pragma once

#include "IdentityCatalog.h"
#include "ManagerConfig.h"
#include "PreparedAssignment.h"

#include <memory>
#include <string>
#include <vector>

namespace Config
{
    class PluginLookupCache;
    struct AppearancePreset;
    struct ResolverContext;

    struct ScanResult
    {
        PreparedAssignmentMap assignments;
        IdentityCatalog catalog;
    };

    struct CandidateLoadResult
    {
        std::shared_ptr<const PreparedAssignment> prepared;
        std::vector<CatalogIssue> issues;
        CandidateStatus failureStatus{ CandidateStatus::kParseFailed };
        std::size_t avmLayerCount{ 0 };
        std::size_t headPartCount{ 0 };
        std::string presetEditorID;
        std::string presetSex;

        [[nodiscard]] std::shared_ptr<const PreparedAssignment> ApplyTo(CatalogCandidate& candidate) &&;
    };

    std::filesystem::path DefaultPacksDirectory();
    std::filesystem::path DefaultChargenPresetsDirectory();
    std::filesystem::path DefaultManagerConfigPath();
    std::filesystem::path DefaultStudioDirectory();

    RE::TESNPC* ResolveTarget(const Target& target, const PluginLookupCache& plugins);

    ScanResult RunScanWithCatalog(
        const std::filesystem::path& packsRoot,
        const std::filesystem::path& chargenPresetsRoot,
        const ManagerConfig& config,
        const std::filesystem::path& studioRoot = {});

    // Parses and validates a single candidate on demand (e.g. when switching to a
    // previously shadowed pack live in-game, or re-resolving after a world reset).
    // When cachedPreset is non-null, skips disk read/JSON parsing and only re-resolves
    // engine forms in the current world. Must be called where engine form lookups are valid.
    CandidateLoadResult LoadAndResolveCandidate(
        const Target& target,
        const CatalogCandidate& candidate,
        const std::filesystem::path& packsRoot,
        std::shared_ptr<const AppearancePreset> cachedPreset = {},
        ResolverContext* resolverContext = nullptr);
}
