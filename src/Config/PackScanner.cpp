#include <filesystem>
#include <unordered_map>
#include "Util/Log.h"
#include "Util/Performance.h"
#include "./AssignmentSelection.h"
#include "./Config.h"
#include "./PackScanner.h"
#include "./PluginLookup.h"
#include "./RuntimeFormID.h"
#include "../Util/String.h"

namespace Config
{
    namespace
    {
        struct Candidate
        {
            RE::TESFormID baseFormID{ 0 };
            std::string presetLabel;
            std::shared_ptr<const PreparedAssignment> assignment;
        };

        struct ShadowedEntry
        {
            RE::TESFormID baseFormID{ 0 };
            Target target;
            std::string packID;
            std::string presetLabel;
            std::size_t winnerIndex{ 0 };
        };

        std::string RelativeLogPath(const std::filesystem::path& a_path, const std::filesystem::path& a_normalizedRoot)
        {
            const auto relative = a_path.lexically_normal().lexically_relative(a_normalizedRoot);
            if (relative.empty() || relative == "." || *relative.begin() == "..") {
                return a_path.filename().string();
            }
            return relative.string();
        }

        std::string AssignmentLogLabel(const Assignment& a_assignment, const std::filesystem::path& a_normalizedRoot)
        {
            const auto& sourcePath = a_assignment.sourcePath.empty() ? a_assignment.presetPath : a_assignment.sourcePath;
            auto label = RelativeLogPath(sourcePath, a_normalizedRoot);
            if (!a_assignment.referencedPreset.empty()) {
                label += " -> ";
                label += a_assignment.referencedPreset;
            }
            return label;
        }

        RE::TESNPC* ResolveTargetWithPlugin(const Target& a_target, const std::optional<LoadedPlugin>& a_plugin)
        {
            if (!a_plugin) {
                REX::WARN("[PackScanner] assignment skipped: target {}:{} plugin not loaded", a_target.plugin, a_target.localFormID);
                return nullptr;
            }

            const auto runtimeFormID = EncodeRuntimeFormID(a_target.localFormID, a_plugin->tier, a_plugin->index);
            if (!runtimeFormID) {
                REX::WARN("[PackScanner] assignment skipped: target {}:{} plugin {} formID out of range for plugin tier", a_target.plugin, a_target.localFormID, a_target.plugin);
                return nullptr;
            }

            auto* npc = RE::TESForm::LookupByID<RE::TESNPC>(*runtimeFormID);
            if (!npc) {
                REX::WARN("[PackScanner] assignment skipped: target {}:{} plugin {} formID 0x{:08X} did not resolve to TESNPC", a_target.plugin, a_target.localFormID, a_target.plugin, *runtimeFormID);
                return nullptr;
            }

            return npc;
        }
    }

    RE::TESNPC* ResolveTarget(const Target& a_target, const RE::TESDataHandler* a_handler)
    {
        if (!a_handler) return nullptr;
        return ResolveTargetWithPlugin(a_target, FindLoadedPlugin(a_handler, a_target.plugin));
    }

    RE::TESNPC* ResolveTarget(const Target& a_target, const PluginLookupCache& a_plugins)
    {
        return ResolveTargetWithPlugin(a_target, a_plugins.Find(a_target.plugin));
    }

    std::filesystem::path DefaultPacksDirectory()
    {
        return std::filesystem::path{ REX::FModule::GetExecutingModule().GetFileName() }.parent_path() / L"Data" / L"SFSE" / L"Plugins" / L"OSFIdentity" / L"Packs";
    }

    std::filesystem::path DefaultChargenPresetsDirectory()
    {
        return std::filesystem::path{ REX::FModule::GetExecutingModule().GetFileName() }.parent_path() / L"Data" / L"SFSE" / L"Plugins" / L"Chargen" / L"Presets";
    }


    PreparedAssignmentMap RunScan(const std::filesystem::path& a_packsRoot, const std::filesystem::path& a_chargenPresetsRoot)
    {
        IDENTITY_SCOPE("startup.scan", 0);
        const auto normalizedRoot = a_packsRoot.lexically_normal();
        const auto discovery = IDENTITY_TIME("startup.discover", 0, DiscoverPacks(a_packsRoot, a_chargenPresetsRoot));

        for (const auto& issue : discovery.issues) {
            REX::WARN("[PackScanner] discovery issue: {}:{}: {} ({})", RelativeLogPath(issue.path, normalizedRoot), issue.offset, issue.code, issue.message);
        }

        const auto* handler = RE::TESDataHandler::GetSingleton();
        if (!handler) {
            REX::WARN("[PackScanner] assignment skipped: TESDataHandler not available");
            return {};
        }

        const PluginLookupCache pluginCache{ handler };
        ResolverContext resolverContext{ &pluginCache };

        std::vector<Candidate> candidates;
        std::vector<ShadowedEntry> shadowed;
        std::unordered_map<RE::TESFormID, std::size_t> winnerByBase;

        for (const auto& pack : discovery.packs) {
            for (const auto& assignment : pack.assignments) {
                auto* npc = IDENTITY_TIME("startup.target", 0, ResolveTargetWithPlugin(assignment.target, pluginCache.Find(assignment.target.plugin)));
                if (!npc) {
                    continue;
                }

                const auto baseFormID = npc->GetFormID();
                const auto presetLabel = AssignmentLogLabel(assignment, normalizedRoot);
                // DiscoverPacks returns packs in alphabetical priority order. Once an earlier
                // pack produces a valid assignment for a base, later packs cannot win it.
                if (const auto existing = winnerByBase.find(baseFormID); existing != winnerByBase.end()) {
                    shadowed.push_back(ShadowedEntry{
                        .baseFormID = baseFormID,
                        .target = assignment.target,
                        .packID = pack.id,
                        .presetLabel = presetLabel,
                        .winnerIndex = existing->second
                    });
                    continue;
                }

                auto loaded = IDENTITY_TIME("startup.read_parse", 0, LoadPreset(assignment.presetPath));
                if (!loaded.preset) {
                    for (const auto& issue : loaded.issues) {
                        const auto issueLabel = assignment.referencedPreset.empty()
                            ? RelativeLogPath(issue.path, normalizedRoot)
                            : presetLabel;
                        REX::WARN("[PackScanner] preset issue: {}:{}: {} ({})", issueLabel, issue.offset, issue.code, issue.message);
                    }
                    continue;
                }

                auto resolvedDependencies = IDENTITY_TIME("startup.dependencies", 0, ResolveAppearanceDependencies(*loaded.preset, npc, &resolverContext));
                if (!resolvedDependencies.Complete()) {
                    for (const auto& issue : resolvedDependencies.issues) {
                        REX::WARN("[PackScanner] preset rejected: preset='{}' unresolved dependency field='{}' value='{}' code='{}' detail='{}'",
                            presetLabel, issue.field, issue.value, issue.code, issue.message);
                    }
                    continue;
                }

                auto sharedPreset = std::make_shared<const AppearancePreset>(std::move(*loaded.preset));
                std::shared_ptr<const PreparedAssignment> prepared = std::make_shared<const PreparedAssignment>(PreparedAssignment{
                    .target = assignment.target,
                    .packID = pack.id,
                    .preset = std::move(sharedPreset),
                    .dependencies = std::move(resolvedDependencies)
                });
                winnerByBase.emplace(baseFormID, candidates.size());
                candidates.push_back(Candidate{ baseFormID, presetLabel, std::move(prepared) });
            }
        }

        std::vector<ResolvedAssignmentIdentity> identities;
        identities.reserve(candidates.size());
        for (const auto& candidate : candidates) {
            identities.push_back(ResolvedAssignmentIdentity{
                .baseFormID = candidate.baseFormID,
                .packID = candidate.assignment->packID,
                .plugin = candidate.assignment->target.plugin,
                .localFormID = candidate.assignment->target.localFormID
            });
        }

        const auto selection = IDENTITY_TIME("startup.select", 0, SelectAlphabeticalAssignments(identities));

        REX::INFO("[PackScanner] preset selection overview: {} valid, {} winning, {} shadowed",
            candidates.size() + shadowed.size(), selection.winnerIndices.size(), shadowed.size() + (candidates.size() - selection.winnerIndices.size()));

        PreparedAssignmentMap selected;
        selected.reserve(selection.winnerIndices.size());
        for (const auto winnerIndex : selection.winnerIndices) {
            const auto& winner = candidates[winnerIndex];
            selected.emplace(winner.baseFormID, winner.assignment);
            IDENTITY_DEBUG("[PackScanner] preset winner: base=0x{:08X} target {}:{:08X} pack='{}' preset='{}'",
                winner.baseFormID, winner.assignment->target.plugin, winner.assignment->target.localFormID, winner.assignment->packID, winner.presetLabel);
        }
        for (const auto& loser : shadowed) {
            const auto& winner = candidates[selection.winnerForCandidate[loser.winnerIndex]];
            REX::INFO("[PackScanner] preset loser: base=0x{:08X} target {}:{:08X} pack='{}' preset='{}' is shadowed by alphabetically earlier pack='{}' preset='{}'",
                loser.baseFormID, loser.target.plugin, loser.target.localFormID, loser.packID, loser.presetLabel,
                winner.assignment->packID, winner.presetLabel);
        }

        return selected;
    }
}
