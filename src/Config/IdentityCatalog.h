#pragma once

#include "Config.h"
#include "ManagerConfig.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Config
{
    enum class CandidateStatus : std::uint8_t
    {
        kUnparsed,
        kActive,
        kShadowed,
        kDisabledByPack,
        kDisabledByNpc,
        kParseFailed,
        kDependencyFailed,
        kTargetUnresolved,
        kApplyFailed
    };

    enum class IssueSeverity : std::uint8_t
    {
        kWarning,
        kError
    };

    struct CatalogIssue
    {
        IssueSeverity severity{ IssueSeverity::kWarning };
        std::string code;
        std::string packID;
        std::string targetKey;
        std::string npcName;
        std::string fileLabel;
        std::string field;
        std::string value;
        std::string message;
        std::string hint;
    };

    struct CatalogCandidate
    {
        std::string packID;
        std::filesystem::path presetPath;
        std::filesystem::path sourcePath;
        std::string relativeLabel;
        std::string fileName;
        std::string format;
        std::string referencedPreset;
        CandidateStatus status{ CandidateStatus::kUnparsed };
        bool parsed{ false };
        std::size_t avmLayerCount{ 0 };
        std::size_t headPartCount{ 0 };
        std::string presetEditorID;
        std::string presetSex;
        std::vector<CatalogIssue> issues;

        [[nodiscard]] bool IsFailed() const noexcept
        {
            return status == CandidateStatus::kParseFailed ||
                   status == CandidateStatus::kDependencyFailed ||
                   status == CandidateStatus::kTargetUnresolved ||
                   status == CandidateStatus::kApplyFailed;
        }
    };

    struct CatalogNpc
    {
        std::string canonicalKey;
        Target target;
        std::uint32_t runtimeFormID{ 0 };
        std::string displayName;
        std::string editorID;
        std::string raceName;
        std::string sex;
        bool isUnique{ false };
        bool targetResolved{ false };
        std::string unresolvedReason;
        std::vector<CatalogCandidate> candidates;
        std::optional<std::size_t> activeCandidateIndex;
        NpcOverride effectiveOverride;

        [[nodiscard]] bool SelectionFailed(const ManagerConfig& config) const
        {
            if (activeCandidateIndex || effectiveOverride.mode == NpcOverrideMode::kVanilla) return false;
            for (const auto& candidate : candidates) {
                if (candidate.IsFailed() && !config.IsPackDisabled(candidate.packID)) return true;
            }
            return false;
        }

        [[nodiscard]] bool HasConflict() const noexcept
        {
            return candidates.size() > 1;
        }

        [[nodiscard]] bool HasIssues() const noexcept
        {
            if (!targetResolved) {
                return true;
            }
            for (const auto& candidate : candidates) {
                if (!candidate.issues.empty() || candidate.IsFailed()) {
                    return true;
                }
            }
            return false;
        }
    };

    struct CatalogPack
    {
        std::string id;
        std::filesystem::path rootPath;
        bool enabled{ true };
        std::size_t priorityIndex{ 0 };
        std::size_t totalEntries{ 0 };
        std::size_t activeCount{ 0 };
        std::size_t shadowedCount{ 0 };
        std::size_t vanillaExcludedCount{ 0 };
        std::size_t failedCount{ 0 };
        std::size_t issueCount{ 0 };
    };

    struct IdentityCatalog
    {
        std::filesystem::path packsRoot;
        std::filesystem::path chargenPresetsRoot;
        std::vector<CatalogPack> packs;
        std::vector<CatalogNpc> npcs;
        std::vector<CatalogIssue> discoveryIssues;
        bool packsRootMissing{ false };

        [[nodiscard]] std::vector<CatalogIssue> CollectAllIssues() const;
    };

    [[nodiscard]] std::string DiagnosticHintForCode(
        std::string_view a_code,
        std::string_view a_field = {},
        std::string_view a_value = {});

    [[nodiscard]] const char* CandidateStatusLabel(CandidateStatus a_status) noexcept;

    // Prepare only a possible winner. Marking it failed tries the next eligible candidate for that NPC.
    void RecomputeCatalogState(
        IdentityCatalog& catalog,
        const ManagerConfig& config,
        const std::function<void(const CatalogNpc&, CatalogCandidate&)>& prepare = {});
}
