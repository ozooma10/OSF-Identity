#include "IdentityCatalog.h"

#include "Util/String.h"

#include <algorithm>
#include <format>
#include <unordered_map>

namespace Config
{
    const CatalogCandidate* CatalogNpc::FailedCandidate(const ManagerConfig& config) const noexcept
    {
        using enum NpcOverrideMode;
        if (effectiveOverride.mode == kVanilla || (activeCandidateIndex && effectiveOverride.mode != kPack)) return nullptr;

        // A fallback can be active while the requested pack still needs attention.
        const CatalogCandidate* first = nullptr;
        for (const auto& candidate : candidates) {
            if (!candidate.IsFailed() || config.IsPackDisabled(candidate.packID)) continue;
            if (effectiveOverride.mode == kPack && Util::EqualsASCIIFolded(candidate.packID, effectiveOverride.pack)) {
                return &candidate;
            }
            if (!first) first = &candidate;
        }
        return activeCandidateIndex ? nullptr : first;
    }

    std::string DiagnosticHintForCode(
        const std::string_view a_code,
        const std::string_view a_field,
        const std::string_view a_value)
    {
        if (a_code == "plugin_not_loaded") {
            return a_value.empty()
                ? "Enable the required plugin in MO2 or Vortex and restart Starfield."
                : std::format("Enable \"{}\" in MO2 or Vortex and restart Starfield.", a_value);
        }
        if (a_code == "target_plugin_not_loaded") {
            return a_value.empty()
                ? "Enable the target NPC's owning plugin and restart Starfield."
                : std::format("Enable \"{}\" in MO2 or Vortex if you want this pack entry to apply.", a_value);
        }
        if (a_code == "target_form_id_out_of_range") {
            return "The local FormID does not fit the owning plugin's full, medium, or small tier.";
        }
        if (a_code == "target_not_npc") {
            return "The filename FormID does not resolve to a base TESNPC record (avoid placed Actor reference IDs).";
        }
        if (a_code == "target_sex_mismatch") {
            return "Preset sex does not match the target NPC. OSF Identity does not convert between Male and Female.";
        }
        if (a_code == "target_race_mismatch") {
            return "Preset race differs from the target NPC's race. Export a preset using the target NPC's race.";
        }
        if (a_code == "texture_not_found") {
            return a_value.empty()
                ? "Install the face texture or makeup mod required by this preset."
                : std::format("Install the texture or makeup mod that provides \"{}\".", a_value);
        }
        if (a_code == "headpart_not_found") {
            return a_value.empty()
                ? "Check that all required hair, brow, beard, or eye mods are installed and enabled."
                : std::format("Headpart \"{}\" was not found. Enable the mod that provides it.", a_value);
        }
        if (a_code == "headpart_not_valid_for_race") {
            return a_value.empty()
                ? "A headpart referenced by this preset is not valid for the target NPC's race."
                : std::format("Headpart \"{}\" is not valid for this NPC's race.", a_value);
        }
        if (a_code == "color_catalog_atom_not_found") {
            if (!a_value.empty() && !a_field.empty()) {
                return std::format("Color \"{}\" ({}) is missing from FaceDB or the selected headpart palette.", a_value, a_field);
            }
            return "A color referenced by this preset is missing from the game's FaceDB catalog.";
        }
        if (a_code == "bone_slider_not_found") {
            return "This preset uses face sliders your game doesn't have. Install the required slider mod (e.g. Facial Preset Settings) or strip unused zero sliders in Pack Maker.";
        }
        if (a_code == "package_root_missing") {
            return "Install at least one appearance pack under Data/SFSE/Plugins/OSF/Identity/Packs/ and restart Starfield.";
        }
        if (a_code == "stray_package_root_file") {
            return "Move loose files into a named pack folder under Data/SFSE/Plugins/OSF/Identity/Packs/<PackName>/.";
        }
        if (a_code == "invalid_convention_layout") {
            return "Place presets at Packs/<PackName>/<OwningPlugin>/<LocalFormID>.<json|npc|ref>.";
        }
        if (a_code == "invalid_convention_plugin") {
            return "Rename the plugin directory to a valid .esm, .esp, or .esl filename.";
        }
        if (a_code == "invalid_convention_form_id") {
            return "Rename the preset to a 1-8 digit hex plugin-local FormID without 0x (<= 00FFFFFF).";
        }
        if (a_code == "duplicate_convention_filename" || a_code == "duplicate_target") {
            return "This pack contains more than one preset for the same NPC. Keep only one (.json, .npc, or .ref).";
        }
        if (a_code == "referenced_preset_missing") {
            return "Install the referenced CharGenMenu preset mod under Data/SFSE/Plugins/Chargen/Presets/ and restart Starfield.";
        }
        if (a_code == "invalid_reference") {
            return "Fix the .ref file to contain a single relative path ending in .json or .npc inside Data/SFSE/Plugins/Chargen/Presets/.";
        }
        if (a_code == "unsupported_version") {
            return "Re-export this preset using CharGenMenu Version 2.";
        }
        if (a_code == "missing_dependency") {
            return "CharGenMenu JSON Dependencies must list every plugin referenced by Race and HeadParts.";
        }
        if (a_code == "apply_failed") {
            return "Runtime application failed on this NPC. Check OSF Identity.log for details.";
        }
        if (a_code == "composition_disabled") {
            return "Face texture composition timed out or failed for this NPC. Restart or reload to retry.";
        }
        if (a_code == "manager_config_unsupported") {
            return "Use an Identity version that supports this manager.json. Changes apply only to this session.";
        }
        if (a_code == "manager_config_invalid") {
            return "Check manager.json and restart Starfield. Changes apply only to this session.";
        }
        return "Inspect this preset in Pack Maker or check OSF Identity.log for full details.";
    }

    const char* CandidateStatusLabel(const CandidateStatus a_status) noexcept
    {
        switch (a_status) {
        case CandidateStatus::kActive: return "Active";
        case CandidateStatus::kShadowed: return "Shadowed";
        case CandidateStatus::kDisabledByPack: return "Pack Disabled";
        case CandidateStatus::kDisabledByNpc: return "Overridden (Vanilla)";
        case CandidateStatus::kParseFailed: return "Invalid Preset";
        case CandidateStatus::kDependencyFailed: return "Missing Dependency";
        case CandidateStatus::kTargetUnresolved: return "Target Missing";
        case CandidateStatus::kApplyFailed: return "Apply Failed";
        case CandidateStatus::kUnparsed:
        default: return "Available";
        }
    }

    std::vector<CatalogIssue> IdentityCatalog::CollectAllIssues() const
    {
        std::vector<CatalogIssue> all;
        all.reserve(discoveryIssues.size() + 32);
        all.insert(all.end(), discoveryIssues.begin(), discoveryIssues.end());
        for (const auto& npc : npcs) {
            for (const auto& candidate : npc.candidates) {
                for (const auto& issue : candidate.issues) {
                    all.push_back(issue);
                }
            }
        }
        return all;
    }

    void RecomputeCatalogState(
        IdentityCatalog& catalog,
        const ManagerConfig& config,
        const std::function<void(const CatalogNpc&, CatalogCandidate&)>& prepare)
    {
        const auto priority = [&](std::string_view left, std::string_view right) {
            return config.ComparePacks(left, right);
        };
        std::ranges::sort(catalog.packs, priority, &CatalogPack::id);

        std::unordered_map<std::string, std::size_t> packIndexByFoldedID;
        packIndexByFoldedID.reserve(catalog.packs.size());
        for (std::size_t i = 0; i < catalog.packs.size(); ++i) {
            auto& pack = catalog.packs[i];
            pack.priorityIndex = i;
            pack.enabled = !config.IsPackDisabled(pack.id);
            pack.totalEntries = 0;
            pack.activeCount = 0;
            pack.shadowedCount = 0;
            pack.vanillaExcludedCount = 0;
            pack.failedCount = 0;
            pack.issueCount = 0;
            packIndexByFoldedID.emplace(Util::FoldASCII(pack.id), i);
        }

        for (const auto& issue : catalog.discoveryIssues) {
            if (!issue.packID.empty()) {
                if (const auto it = packIndexByFoldedID.find(Util::FoldASCII(issue.packID)); it != packIndexByFoldedID.end()) {
                    ++catalog.packs[it->second].issueCount;
                }
            }
        }

        for (auto& npc : catalog.npcs) {
            std::ranges::sort(npc.candidates, priority, &CatalogCandidate::packID);
            npc.effectiveOverride = config.GetNpcOverride(npc.canonicalKey);
            npc.activeCandidateIndex.reset();

            using enum CandidateStatus;
            std::optional<std::size_t> pinned;
            for (std::size_t i = 0; i < npc.candidates.size(); ++i) {
                auto& candidate = npc.candidates[i];
                if (!npc.targetResolved) {
                    candidate.status = kTargetUnresolved;
                } else if (candidate.IsFailed()) {
                    continue;
                } else if (config.IsPackDisabled(candidate.packID)) {
                    candidate.status = kDisabledByPack;
                } else if (npc.effectiveOverride.mode == NpcOverrideMode::kVanilla) {
                    candidate.status = kDisabledByNpc;
                } else {
                    candidate.status = kShadowed;
                    if (npc.effectiveOverride.mode == NpcOverrideMode::kPack &&
                        Util::EqualsASCIIFolded(candidate.packID, npc.effectiveOverride.pack)) {
                        pinned = i;
                    }
                }
            }

            const auto trySelect = [&](std::size_t index) {
                auto& candidate = npc.candidates[index];
                if (candidate.status != kShadowed) return;
                if (prepare) prepare(npc, candidate);
                if (candidate.IsFailed()) return;
                candidate.status = kActive;
                npc.activeCandidateIndex = index;
            };
            if (pinned) trySelect(*pinned);
            for (std::size_t i = 0; !npc.activeCandidateIndex && i < npc.candidates.size(); ++i) {
                trySelect(i);
            }

            for (const auto& candidate : npc.candidates) {
                const auto it = packIndexByFoldedID.find(Util::FoldASCII(candidate.packID));
                if (it == packIndexByFoldedID.end()) {
                    continue;
                }
                auto& pack = catalog.packs[it->second];
                ++pack.totalEntries;
                pack.issueCount += candidate.issues.size();
                switch (candidate.status) {
                case CandidateStatus::kActive:
                    ++pack.activeCount;
                    break;
                case CandidateStatus::kShadowed:
                    ++pack.shadowedCount;
                    break;
                case CandidateStatus::kDisabledByNpc:
                    ++pack.vanillaExcludedCount;
                    break;
                case CandidateStatus::kParseFailed:
                case CandidateStatus::kDependencyFailed:
                case CandidateStatus::kTargetUnresolved:
                case CandidateStatus::kApplyFailed:
                    ++pack.failedCount;
                    break;
                case CandidateStatus::kDisabledByPack:
                case CandidateStatus::kUnparsed:
                default:
                    break;
                }
            }
        }
    }
}
