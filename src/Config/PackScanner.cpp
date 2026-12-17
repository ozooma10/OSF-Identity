#include "./PackScanner.h"

#include "./AssignmentSelection.h"
#include "./Config.h"
#include "./ConfigDetail.h"
#include "./PluginLookup.h"
#include "./RuntimeFormID.h"
#include "../Util/Log.h"
#include "../Util/Performance.h"
#include "../Util/String.h"

#include <algorithm>
#include <filesystem>
#include <format>
#include <unordered_map>

namespace Config
{
    namespace
    {
        struct TargetResolution
        {
            RE::TESNPC* npc{ nullptr };
            std::string code;
            std::string message;
        };

        std::string RelativeLogPath(const std::filesystem::path& a_path, const std::filesystem::path& a_normalizedRoot)
        {
            const auto relative = a_path.lexically_normal().lexically_relative(a_normalizedRoot);
            if (relative.empty() || relative == "." || *relative.begin() == "..") {
                return a_path.filename().string();
            }
            return relative.string();
        }

        std::string PackIDFromIssuePath(const std::filesystem::path& a_path, const std::filesystem::path& a_normalizedRoot)
        {
            const auto relative = a_path.lexically_normal().lexically_relative(a_normalizedRoot);
            if (relative.empty() || relative == "." || *relative.begin() == "..") {
                return {};
            }
            auto it = relative.begin();
            if (it == relative.end()) {
                return {};
            }
            // Only treat a subdirectory component as a pack ID (not stray files directly in Packs/).
            auto next = it;
            ++next;
            if (next == relative.end()) {
                return {};
            }
            return it->string();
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

        std::string FormatLabelForAssignment(const Assignment& a_assignment)
        {
            if (!a_assignment.referencedPreset.empty()) {
                return ".ref";
            }
            const auto ext = a_assignment.presetPath.extension().string();
            return ext.empty() ? std::string{ ".npc" } : Util::FoldASCII(ext);
        }

        std::string SafeNpcDisplayName(const RE::TESNPC* a_npc, const std::string& a_fallbackKey)
        {
            if (!a_npc) {
                return a_fallbackKey;
            }
            if (const char* name = a_npc->GetFullName(); name && *name) {
                return std::string{ name };
            }
            if (const char* edid = a_npc->GetFormEditorID(); edid && *edid) {
                return std::string{ edid };
            }
            return a_fallbackKey;
        }

        std::string SafeRaceName(const RE::TESNPC* a_npc)
        {
            if (!a_npc) {
                return {};
            }
            const auto* race = a_npc->GetRace();
            if (!race) {
                return {};
            }
            if (const char* name = race->GetFullName(); name && *name) {
                return std::string{ name };
            }
            if (const char* edid = race->GetFormEditorID(); edid && *edid) {
                return std::string{ edid };
            }
            return std::format("0x{:08X}", race->GetFormID());
        }

        std::string SexLabel(const RE::TESNPC* a_npc)
        {
            if (!a_npc) {
                return "Unknown";
            }
            return a_npc->IsFemale() ? "Female" : "Male";
        }

        TargetResolution ResolveTargetWithPluginDetailed(const Target& a_target, const std::optional<LoadedPlugin>& a_plugin)
        {
            if (!a_plugin) {
                REX::WARN("[PackScanner] assignment skipped: target {}:{} plugin not loaded", a_target.plugin, a_target.localFormID);
                return {
                    nullptr,
                    "target_plugin_not_loaded",
                    std::format("Owning plugin '{}' is not loaded.", a_target.plugin)
                };
            }

            const auto runtimeFormID = EncodeRuntimeFormID(a_target.localFormID, a_plugin->tier, a_plugin->index);
            if (!runtimeFormID) {
                REX::WARN("[PackScanner] assignment skipped: target {}:{} plugin {} formID out of range for plugin tier", a_target.plugin, a_target.localFormID, a_target.plugin);
                return {
                    nullptr,
                    "target_form_id_out_of_range",
                    std::format("Local FormID {:08X} is out of range for plugin '{}' tier.", a_target.localFormID, a_target.plugin)
                };
            }

            auto* npc = RE::TESForm::LookupByID<RE::TESNPC>(*runtimeFormID);
            if (!npc) {
                REX::WARN("[PackScanner] assignment skipped: target {}:{} plugin {} formID 0x{:08X} did not resolve to TESNPC", a_target.plugin, a_target.localFormID, a_target.plugin, *runtimeFormID);
                return {
                    nullptr,
                    "target_not_npc",
                    std::format("FormID 0x{:08X} in '{}' did not resolve to a TESNPC base record.", *runtimeFormID, a_target.plugin)
                };
            }

            return { npc, {}, {} };
        }

        CandidateLoadResult LoadAndResolveCandidateInternal(
            const Target& a_target,
            RE::TESNPC* a_npc,
            const std::string& a_npcName,
            const std::string& a_canonicalKey,
            const CatalogCandidate& a_candidate,
            const std::filesystem::path& a_normalizedRoot,
            ResolverContext& a_resolverContext,
            std::shared_ptr<const AppearancePreset> a_cachedPreset = {})
        {
            CandidateLoadResult out{};
            std::shared_ptr<const AppearancePreset> sharedPreset = std::move(a_cachedPreset);
            if (!sharedPreset) {
                auto loaded = IDENTITY_TIME("startup.read_parse", 0, LoadPreset(a_candidate.presetPath));
                if (!loaded.preset) {
                    out.failureStatus = CandidateStatus::kParseFailed;
                    for (const auto& issue : loaded.issues) {
                        const auto issueLabel = a_candidate.referencedPreset.empty()
                            ? RelativeLogPath(issue.path, a_normalizedRoot)
                            : a_candidate.relativeLabel;
                        REX::WARN("[PackScanner] preset issue: {}:{}: {} ({})", issueLabel, issue.offset, issue.code, issue.message);
                        out.issues.push_back(CatalogIssue{
                            .severity = IssueSeverity::kError,
                            .code = issue.code,
                            .packID = a_candidate.packID,
                            .targetKey = a_canonicalKey,
                            .npcName = a_npcName,
                            .fileLabel = issueLabel,
                            .field = {},
                            .value = {},
                            .message = issue.message,
                            .hint = DiagnosticHintForCode(issue.code)
                        });
                    }
                    return out;
                }
                sharedPreset = std::make_shared<const AppearancePreset>(std::move(*loaded.preset));
            }

            out.avmLayerCount = sharedPreset->postBlendLayers.size();
            out.headPartCount = sharedPreset->uniqueHeadParts.size() + sharedPreset->miscHeadParts.size() + sharedPreset->headPartForms.size();
            out.presetEditorID = sharedPreset->npcFormEditorID;
            out.presetSex = sharedPreset->sex == PresetSex::kFemale ? "Female" : "Male";

            auto resolvedDependencies = IDENTITY_TIME("startup.dependencies", 0,
                ResolveAppearanceDependencies(*sharedPreset, a_npc, &a_resolverContext));
            if (!resolvedDependencies.Complete()) {
                out.failureStatus = CandidateStatus::kDependencyFailed;
                for (const auto& issue : resolvedDependencies.issues) {
                    REX::WARN("[PackScanner] preset rejected: preset='{}' unresolved dependency field='{}' value='{}' code='{}' detail='{}'",
                        a_candidate.relativeLabel, issue.field, issue.value, issue.code, issue.message);
                    out.issues.push_back(CatalogIssue{
                        .severity = IssueSeverity::kError,
                        .code = issue.code,
                        .packID = a_candidate.packID,
                        .targetKey = a_canonicalKey,
                        .npcName = a_npcName,
                        .fileLabel = a_candidate.relativeLabel,
                        .field = issue.field,
                        .value = issue.value,
                        .message = issue.message,
                        .hint = DiagnosticHintForCode(issue.code, issue.field, issue.value)
                    });
                }
                return out;
            }

            out.prepared = std::make_shared<const PreparedAssignment>(PreparedAssignment{
                .target = a_target,
                .packID = a_candidate.packID,
                .presetLabel = a_candidate.relativeLabel,
                .preset = std::move(sharedPreset),
                .dependencies = std::move(resolvedDependencies)
            });
            return out;
        }
    }

    RE::TESNPC* ResolveTarget(const Target& a_target, const RE::TESDataHandler* a_handler)
    {
        if (!a_handler) return nullptr;
        return ResolveTargetWithPluginDetailed(a_target, FindLoadedPlugin(a_handler, a_target.plugin)).npc;
    }

    RE::TESNPC* ResolveTarget(const Target& a_target, const PluginLookupCache& a_plugins)
    {
        return ResolveTargetWithPluginDetailed(a_target, a_plugins.Find(a_target.plugin)).npc;
    }

    std::filesystem::path DefaultPacksDirectory()
    {
        return std::filesystem::path{ REX::FModule::GetExecutingModule().GetFileName() }.parent_path() / L"Data" / L"SFSE" / L"Plugins" / L"OSF" / L"Identity" / L"Packs";
    }

    std::filesystem::path DefaultChargenPresetsDirectory()
    {
        return std::filesystem::path{ REX::FModule::GetExecutingModule().GetFileName() }.parent_path() / L"Data" / L"SFSE" / L"Plugins" / L"Chargen" / L"Presets";
    }

    std::filesystem::path DefaultManagerConfigPath()
    {
        if (const auto logs = SFSE::log::log_directory(); logs && !logs->empty()) {
            return logs->parent_path() / L"OSFIdentity" / L"manager.json";
        }
        return {};
    }

    PreparedAssignmentMap RunScan(const std::filesystem::path& a_packsRoot, const std::filesystem::path& a_chargenPresetsRoot)
    {
        return RunScanWithCatalog(a_packsRoot, a_chargenPresetsRoot, ManagerConfig{}).assignments;
    }

    ScanResult RunScanWithCatalog(
        const std::filesystem::path& a_packsRoot,
        const std::filesystem::path& a_chargenPresetsRoot,
        const ManagerConfig& a_config)
    {
        IDENTITY_SCOPE("startup.scan", 0);
        ScanResult scan{};
        const auto normalizedRoot = a_packsRoot.lexically_normal();
        scan.catalog.packsRoot = normalizedRoot;
        scan.catalog.chargenPresetsRoot = a_chargenPresetsRoot.lexically_normal();

        const auto discovery = IDENTITY_TIME("startup.discover", 0, DiscoverPacks(a_packsRoot, a_chargenPresetsRoot));

        for (const auto& issue : discovery.issues) {
            const auto relLabel = RelativeLogPath(issue.path, normalizedRoot);
            REX::WARN("[PackScanner] discovery issue: {}:{}: {} ({})", relLabel, issue.offset, issue.code, issue.message);
            if (issue.code == "package_root_missing") {
                scan.catalog.packsRootMissing = true;
            }
            scan.catalog.discoveryIssues.push_back(CatalogIssue{
                .severity = issue.code == "package_root_missing" ? IssueSeverity::kWarning : IssueSeverity::kError,
                .code = issue.code,
                .packID = PackIDFromIssuePath(issue.path, normalizedRoot),
                .targetKey = {},
                .npcName = {},
                .fileLabel = relLabel,
                .field = {},
                .value = {},
                .message = issue.message,
                .hint = DiagnosticHintForCode(issue.code)
            });
        }

        scan.catalog.packs.reserve(discovery.packs.size());
        for (const auto& pack : discovery.packs) {
            scan.catalog.packs.push_back(CatalogPack{
                .id = pack.id,
                .rootPath = pack.rootPath,
                .enabled = !a_config.IsPackDisabled(pack.id)
            });
        }

        const auto* handler = RE::TESDataHandler::GetSingleton();
        if (!handler) {
            REX::WARN("[PackScanner] assignment skipped: TESDataHandler not available");
            RecomputeCatalogState(scan.catalog, a_config);
            return scan;
        }

        const PluginLookupCache pluginCache{ handler };
        ResolverContext resolverContext{ &pluginCache };

        // Sort packs in effective priority order so discovery + parsing respect manager.json.
        std::vector<std::size_t> packOrderIndices(discovery.packs.size());
        for (std::size_t i = 0; i < discovery.packs.size(); ++i) {
            packOrderIndices[i] = i;
        }
        std::ranges::sort(packOrderIndices, [&](const std::size_t a_left, const std::size_t a_right) {
            return a_config.ComparePacks(discovery.packs[a_left].id, discovery.packs[a_right].id);
        });

        // Group all discovered assignments by canonical target key (or resolved baseFormID).
        std::unordered_map<std::uint32_t, std::size_t> npcIndexByFormID;
        std::unordered_map<std::string, std::size_t> npcIndexByUnresolvedKey;
        std::vector<RE::TESNPC*> resolvedPtrs;

        for (const auto packIdx : packOrderIndices) {
            const auto& pack = discovery.packs[packIdx];
            for (const auto& assignment : pack.assignments) {
                const auto canonicalKey = CanonicalTargetKey(assignment.target);
                const auto presetLabel = AssignmentLogLabel(assignment, normalizedRoot);

                // Resolve the target once per unique plugin:localFormID.
                const auto resolution = IDENTITY_TIME("startup.target", 0,
                    ResolveTargetWithPluginDetailed(assignment.target, pluginCache.Find(assignment.target.plugin)));

                std::size_t npcIndex = 0;
                if (resolution.npc) {
                    const auto baseFormID = resolution.npc->GetFormID();
                    if (const auto it = npcIndexByFormID.find(baseFormID); it != npcIndexByFormID.end()) {
                        npcIndex = it->second;
                    } else {
                        npcIndex = scan.catalog.npcs.size();
                        npcIndexByFormID.emplace(baseFormID, npcIndex);
                        resolvedPtrs.push_back(resolution.npc);

                        CatalogNpc npc{};
                        npc.canonicalKey = canonicalKey;
                        npc.target = assignment.target;
                        npc.runtimeFormID = baseFormID;
                        npc.displayName = SafeNpcDisplayName(resolution.npc, canonicalKey);
                        if (const char* edid = resolution.npc->GetFormEditorID(); edid && *edid) {
                            npc.editorID = edid;
                        }
                        npc.raceName = SafeRaceName(resolution.npc);
                        npc.sex = SexLabel(resolution.npc);
                        npc.isUnique = resolution.npc->IsUnique();
                        npc.targetResolved = true;
                        scan.catalog.npcs.push_back(std::move(npc));
                    }
                } else {
                    const auto foldedKey = Util::FoldASCII(canonicalKey);
                    if (const auto it = npcIndexByUnresolvedKey.find(foldedKey); it != npcIndexByUnresolvedKey.end()) {
                        npcIndex = it->second;
                    } else {
                        npcIndex = scan.catalog.npcs.size();
                        npcIndexByUnresolvedKey.emplace(foldedKey, npcIndex);
                        resolvedPtrs.push_back(nullptr);

                        CatalogNpc npc{};
                        npc.canonicalKey = canonicalKey;
                        npc.target = assignment.target;
                        npc.displayName = canonicalKey;
                        npc.targetResolved = false;
                        npc.unresolvedReason = resolution.message;
                        scan.catalog.npcs.push_back(std::move(npc));
                    }
                }

                auto& npcEntry = scan.catalog.npcs[npcIndex];
                const auto& sourcePath = assignment.sourcePath.empty() ? assignment.presetPath : assignment.sourcePath;
                CatalogCandidate candidate{};
                candidate.packID = pack.id;
                candidate.presetPath = assignment.presetPath;
                candidate.sourcePath = sourcePath;
                candidate.relativeLabel = presetLabel;
                candidate.fileName = sourcePath.filename().string();
                candidate.format = FormatLabelForAssignment(assignment);
                candidate.referencedPreset = assignment.referencedPreset;
                if (!resolution.npc) {
                    candidate.status = CandidateStatus::kTargetUnresolved;
                    candidate.issues.push_back(CatalogIssue{
                        .severity = IssueSeverity::kWarning,
                        .code = resolution.code,
                        .packID = pack.id,
                        .targetKey = canonicalKey,
                        .npcName = npcEntry.displayName,
                        .fileLabel = presetLabel,
                        .field = "Target",
                        .value = assignment.target.plugin,
                        .message = resolution.message,
                        .hint = DiagnosticHintForCode(resolution.code, "Target", assignment.target.plugin)
                    });
                }
                npcEntry.candidates.push_back(std::move(candidate));
            }
        }

        // For each resolved NPC, evaluate candidates in configured priority order,
        // parsing only until an enabled candidate validates cleanly.
        std::size_t winningCount = 0;
        std::size_t shadowedCount = 0;

        for (std::size_t n = 0; n < scan.catalog.npcs.size(); ++n) {
            auto& npcEntry = scan.catalog.npcs[n];
            auto* npcPtr = resolvedPtrs[n];
            if (!npcEntry.targetResolved || !npcPtr) {
                continue;
            }

            const auto npcOverride = a_config.GetNpcOverride(npcEntry.canonicalKey);
            npcEntry.effectiveOverride = npcOverride;
            if (npcOverride.mode == NpcOverrideMode::kVanilla) {
                for (auto& cand : npcEntry.candidates) {
                    cand.status = a_config.IsPackDisabled(cand.packID)
                        ? CandidateStatus::kDisabledByPack
                        : CandidateStatus::kDisabledByNpc;
                }
                continue;
            }

            // Build candidate evaluation order: pinned pack first (if enabled), then configured pack order.
            std::vector<std::size_t> evalOrder;
            evalOrder.reserve(npcEntry.candidates.size());
            std::optional<std::size_t> pinnedIdx;
            if (npcOverride.mode == NpcOverrideMode::kPack && !npcOverride.pack.empty()) {
                for (std::size_t i = 0; i < npcEntry.candidates.size(); ++i) {
                    if (Util::EqualsASCIIFolded(npcEntry.candidates[i].packID, npcOverride.pack) &&
                        !a_config.IsPackDisabled(npcEntry.candidates[i].packID)) {
                        pinnedIdx = i;
                        evalOrder.push_back(i);
                        break;
                    }
                }
            }
            for (std::size_t i = 0; i < npcEntry.candidates.size(); ++i) {
                if (a_config.IsPackDisabled(npcEntry.candidates[i].packID)) {
                    npcEntry.candidates[i].status = CandidateStatus::kDisabledByPack;
                    continue;
                }
                if (!pinnedIdx || *pinnedIdx != i) {
                    evalOrder.push_back(i);
                }
            }

            std::optional<std::size_t> winnerIndex;
            std::shared_ptr<const PreparedAssignment> winningAssignment;
            for (const auto idx : evalOrder) {
                auto& cand = npcEntry.candidates[idx];
                if (winnerIndex.has_value()) {
                    cand.status = CandidateStatus::kShadowed;
                    ++shadowedCount;
                    [[maybe_unused]] const auto& winner = npcEntry.candidates[*winnerIndex];
                    REX::INFO("[PackScanner] preset loser: base=0x{:08X} target {}:{:08X} pack='{}' preset='{}' is shadowed by alphabetically earlier pack='{}' preset='{}'",
                        npcEntry.runtimeFormID, npcEntry.target.plugin, npcEntry.target.localFormID,
                        cand.packID, cand.relativeLabel, winner.packID, winner.relativeLabel);
                    continue;
                }

                auto loaded = LoadAndResolveCandidateInternal(
                    npcEntry.target, npcPtr, npcEntry.displayName, npcEntry.canonicalKey,
                    cand, normalizedRoot, resolverContext);
                cand.parsed = true;
                cand.avmLayerCount = loaded.avmLayerCount;
                cand.headPartCount = loaded.headPartCount;
                cand.presetEditorID = std::move(loaded.presetEditorID);
                cand.presetSex = std::move(loaded.presetSex);

                if (!loaded.prepared) {
                    cand.status = loaded.failureStatus;
                    cand.issues = std::move(loaded.issues);
                    continue;
                }

                cand.status = CandidateStatus::kActive;
                winnerIndex = idx;
                winningAssignment = std::move(loaded.prepared);
            }

            if (winnerIndex.has_value() && winningAssignment) {
                npcEntry.activeCandidateIndex = winnerIndex;
                scan.assignments.emplace(npcEntry.runtimeFormID, winningAssignment);
                ++winningCount;
                [[maybe_unused]] const auto& winner = npcEntry.candidates[*winnerIndex];
                IDENTITY_DEBUG("[PackScanner] preset winner: base=0x{:08X} target {}:{:08X} pack='{}' preset='{}'",
                    npcEntry.runtimeFormID, npcEntry.target.plugin, npcEntry.target.localFormID,
                    winner.packID, winner.relativeLabel);
            }
        }

        REX::INFO("[PackScanner] preset selection overview: {} valid, {} winning, {} shadowed",
            winningCount + shadowedCount, winningCount, shadowedCount);

        std::ranges::sort(scan.catalog.npcs, [](const CatalogNpc& a_left, const CatalogNpc& a_right) {
            if (const int cmp = Util::CompareASCIIFolded(a_left.displayName, a_right.displayName); cmp != 0) {
                return cmp < 0;
            }
            return Util::CompareASCIIFolded(a_left.canonicalKey, a_right.canonicalKey) < 0;
        });

        RecomputeCatalogState(scan.catalog, a_config);
        return scan;
    }

    CandidateLoadResult LoadAndResolveCandidate(
        const Target& a_target,
        const CatalogCandidate& a_candidate,
        const std::filesystem::path& a_packsRoot,
        std::shared_ptr<const AppearancePreset> a_cachedPreset,
        ResolverContext* a_resolverContext)
    {
        CandidateLoadResult out{};
        const auto canonicalKey = CanonicalTargetKey(a_target);
        const auto* handler = RE::TESDataHandler::GetSingleton();
        if (!handler) {
            out.failureStatus = CandidateStatus::kTargetUnresolved;
            out.issues.push_back(CatalogIssue{
                .severity = IssueSeverity::kError,
                .code = "data_handler_unavailable",
                .packID = a_candidate.packID,
                .targetKey = canonicalKey,
                .npcName = canonicalKey,
                .fileLabel = a_candidate.relativeLabel,
                .message = "TESDataHandler is unavailable.",
                .hint = DiagnosticHintForCode("data_handler_unavailable")
            });
            return out;
        }

        std::optional<PluginLookupCache> localPluginCache;
        const PluginLookupCache* plugins = (a_resolverContext && a_resolverContext->plugins)
            ? a_resolverContext->plugins
            : &localPluginCache.emplace(handler);

        const auto resolution = ResolveTargetWithPluginDetailed(a_target, plugins->Find(a_target.plugin));
        if (!resolution.npc) {
            out.failureStatus = CandidateStatus::kTargetUnresolved;
            out.issues.push_back(CatalogIssue{
                .severity = IssueSeverity::kError,
                .code = resolution.code,
                .packID = a_candidate.packID,
                .targetKey = canonicalKey,
                .npcName = canonicalKey,
                .fileLabel = a_candidate.relativeLabel,
                .field = "Target",
                .value = a_target.plugin,
                .message = resolution.message,
                .hint = DiagnosticHintForCode(resolution.code, "Target", a_target.plugin)
            });
            return out;
        }

        std::optional<ResolverContext> localResolverContext;
        ResolverContext* resolverContext = a_resolverContext
            ? a_resolverContext
            : &localResolverContext.emplace(ResolverContext{ plugins });

        return LoadAndResolveCandidateInternal(
            a_target,
            resolution.npc,
            SafeNpcDisplayName(resolution.npc, canonicalKey),
            canonicalKey,
            a_candidate,
            a_packsRoot.lexically_normal(),
            *resolverContext,
            std::move(a_cachedPreset));
    }
}
