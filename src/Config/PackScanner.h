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
    };

    std::filesystem::path DefaultPacksDirectory();
    std::filesystem::path DefaultChargenPresetsDirectory();
    std::filesystem::path DefaultManagerConfigPath();

    RE::TESNPC* ResolveTarget(const Target& a_target, const RE::TESDataHandler* a_handler);
    RE::TESNPC* ResolveTarget(const Target& a_target, const PluginLookupCache& a_plugins);

    PreparedAssignmentMap RunScan(
        const std::filesystem::path& a_packsRoot,
        const std::filesystem::path& a_chargenPresetsRoot = {});

    ScanResult RunScanWithCatalog(
        const std::filesystem::path& a_packsRoot,
        const std::filesystem::path& a_chargenPresetsRoot,
        const ManagerConfig& a_config);

    // Parses and validates a single candidate on demand (e.g. when switching to a
    // previously shadowed pack live in-game). Must be called where engine form lookups are valid.
    CandidateLoadResult LoadAndResolveCandidate(
        const Target& a_target,
        const CatalogCandidate& a_candidate,
        const std::filesystem::path& a_packsRoot);
}
