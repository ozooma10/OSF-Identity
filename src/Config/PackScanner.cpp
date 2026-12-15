#include <filesystem>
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
            std::shared_ptr<const PreparedAssignment> assignment;
        };

        std::string RelativeLogPath(const std::filesystem::path& a_path, const std::filesystem::path& a_packsRoot)
        {
            const auto relative = a_path.lexically_normal().lexically_relative(a_packsRoot.lexically_normal());
            if (relative.empty() || relative == "." || *relative.begin() == "..") {
                return a_path.filename().string();
            }
            return relative.string();
        }

        RE::TESNPC* ResolveTarget(const Target& a_target, const RE::TESDataHandler* a_handler)
        {
            const auto plugin = FindLoadedPlugin(a_handler, a_target.plugin);
            if (!plugin) {
                REX::WARN("[PackScanner] assignment skipped: target {}:{} plugin not loaded", a_target.plugin, a_target.localFormID);
                return nullptr;
            }

            const auto runtimeFormID = EncodeRuntimeFormID(a_target.localFormID, plugin->tier, plugin->index);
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

    std::filesystem::path DefaultPacksDirectory()
    {
        return std::filesystem::path{ REX::FModule::GetExecutingModule().GetFileName() }.parent_path() / L"Data" / L"SFSE" / L"Plugins" / L"OSFIdentity" / L"Packs";
    }


    PreparedAssignmentMap RunScan(const std::filesystem::path& a_packsRoot)
    {
        IDENTITY_SCOPE("startup.scan", 0);
        const auto discovery = IDENTITY_TIME("startup.discover", 0, DiscoverPacks(a_packsRoot));

        for(const auto& issue : discovery.issues)
        {
            REX::WARN("[PackScanner] discovery issue: {}:{}: {} ({})", RelativeLogPath(issue.path, a_packsRoot), issue.offset, issue.code, issue.message);
        }

        std::vector<Candidate> candidates;

        const auto* handler = RE::TESDataHandler::GetSingleton();
        if (!handler) {
            REX::WARN("[PackScanner] assignment skipped: TESDataHandler not available");
            return {};
        }

        for (const auto& pack : discovery.packs) {
            for (const auto& assignment : pack.assignments) {
                auto* npc = IDENTITY_TIME("startup.target", 0, ResolveTarget(assignment.target, handler));
                if (!npc) {
                    continue;
                }

                auto loaded = IDENTITY_TIME("startup.read_parse", 0, LoadPreset(assignment.presetPath));
                if (!loaded.preset) {
                    for (const auto& issue : loaded.issues) {
                        REX::WARN("[PackScanner] preset issue: {}:{}: {} ({})", RelativeLogPath(issue.path, a_packsRoot), issue.offset, issue.code, issue.message);
                    }
                    continue;
                }

                auto resolvedDependencies = IDENTITY_TIME("startup.dependencies", 0, ResolveAppearanceDependencies(*loaded.preset, npc));
                if (!resolvedDependencies.Complete()) {
                    for (const auto& issue : resolvedDependencies.issues) {
                        REX::WARN("[PackScanner] preset rejected: preset='{}' unresolved dependency field='{}' value='{}' code='{}' detail='{}'",
                            RelativeLogPath(assignment.presetPath, a_packsRoot), issue.field, issue.value, issue.code, issue.message);
                    }
                    continue;
                }

                const auto baseFormID = npc->GetFormID();
                std::shared_ptr<const PreparedAssignment> prepared = std::make_shared<const PreparedAssignment>(PreparedAssignment{
                    .target = assignment.target,
                    .baseFormID = baseFormID,
                    .packID = pack.id,
                    .presetPath = assignment.presetPath,
                    .preset = std::move(*loaded.preset),
                    .dependencies = std::move(resolvedDependencies)
                });
                candidates.push_back(Candidate{ baseFormID, prepared });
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

        REX::INFO("[PackScanner] preset selection overview: {} valid, {} winning, {} shadowed", candidates.size(), selection.winnerIndices.size(), candidates.size() - selection.winnerIndices.size());

        PreparedAssignmentMap selected;
        for (const auto winnerIndex : selection.winnerIndices) {
            const auto& winner = candidates[winnerIndex];
            selected.emplace(winner.baseFormID, winner.assignment);
            REX::DEBUG("[PackScanner] preset winner: base=0x{:08X} target {}:{:08X} pack='{}' preset='{}'", 
                winner.baseFormID, winner.assignment->target.plugin, winner.assignment->target.localFormID, winner.assignment->packID, RelativeLogPath(winner.assignment->presetPath, a_packsRoot));
        }
        for (std::size_t i = 0; i < candidates.size(); ++i) {
            const auto winnerIndex = selection.winnerForCandidate[i];
            if (i == winnerIndex) {
                continue;
            }
            const auto& loser = *candidates[i].assignment;
            const auto& winner = *candidates[winnerIndex].assignment;
            REX::INFO("[PackScanner] preset loser: base=0x{:08X} target {}:{:08X} pack='{}' preset='{}' is shadowed by alphabetically earlier pack='{}' preset='{}'",
                candidates[i].baseFormID, loser.target.plugin, loser.target.localFormID, loser.packID, RelativeLogPath(loser.presetPath, a_packsRoot), winner.packID, RelativeLogPath(winner.presetPath, a_packsRoot));
        }

        return selected;
    }
}
