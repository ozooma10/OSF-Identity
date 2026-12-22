#include "PackScanner.h"

#include "Config.h"
#include "ConfigDetail.h"
#include "PluginLookup.h"
#include "RuntimeFormID.h"
#include "Util/Log.h"
#include "Util/Performance.h"
#include "Util/String.h"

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

        std::string RelativeLogPath(const std::filesystem::path& path, const std::filesystem::path& normalizedRoot)
        {
            const auto relative = path.lexically_normal().lexically_relative(normalizedRoot);
            if (relative.empty() || relative == "." || *relative.begin() == "..") {
                return path.filename().string();
            }
            return relative.string();
        }

        std::string PackIDFromIssuePath(const std::filesystem::path& path, const std::filesystem::path& normalizedRoot)
        {
            const auto relative = path.lexically_normal().lexically_relative(normalizedRoot);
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

        std::string AssignmentLogLabel(
            const Assignment& assignment,
            const std::string_view packID,
            const std::filesystem::path& normalizedRoot,
            const std::filesystem::path& normalizedStudioRoot)
        {
            const auto& sourcePath = assignment.sourcePath.empty() ? assignment.presetPath : assignment.sourcePath;
            std::string label;
            if (!normalizedStudioRoot.empty() && Util::EqualsASCIIFolded(packID, kStudioPackID)) {
                label = std::string(kStudioPackID) + "/" + RelativeLogPath(sourcePath, normalizedStudioRoot);
            } else {
                label = RelativeLogPath(sourcePath, normalizedRoot);
            }
            if (!assignment.referencedPreset.empty()) {
                label += " -> ";
                label += assignment.referencedPreset;
            }
            return label;
        }

        std::string FormatLabelForAssignment(const Assignment& assignment)
        {
            if (!assignment.referencedPreset.empty()) {
                return ".ref";
            }
            const auto ext = assignment.presetPath.extension().string();
            return ext.empty() ? std::string{ ".npc" } : Util::FoldASCII(ext);
        }

        std::string SafeNpcDisplayName(const RE::TESNPC* npc, const std::string& fallbackKey)
        {
            if (!npc) {
                return fallbackKey;
            }
            if (const char* name = npc->GetFullName(); name && *name) {
                return std::string{ name };
            }
            if (const char* edid = npc->GetFormEditorID(); edid && *edid) {
                return std::string{ edid };
            }
            return fallbackKey;
        }

        std::string RaceName(const RE::TESNPC& npc)
        {
            const auto* race = npc.GetRace();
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

        TargetResolution ResolveTargetWithPluginDetailed(const Target& target, const std::optional<LoadedPlugin>& plugin)
        {
            if (!plugin) {
                REX::WARN("[PackScanner] assignment skipped: target {}:{} plugin not loaded", target.plugin, target.localFormID);
                return {
                    nullptr,
                    "target_plugin_not_loaded",
                    std::format("Owning plugin '{}' is not loaded.", target.plugin)
                };
            }

            const auto runtimeFormID = EncodeRuntimeFormID(target.localFormID, plugin->tier, plugin->index);
            if (!runtimeFormID) {
                REX::WARN("[PackScanner] assignment skipped: target {}:{} plugin {} formID out of range for plugin tier", target.plugin, target.localFormID, target.plugin);
                return {
                    nullptr,
                    "target_form_id_out_of_range",
                    std::format("Local FormID {:08X} is out of range for plugin '{}' tier.", target.localFormID, target.plugin)
                };
            }

            auto* npc = RE::TESForm::LookupByID<RE::TESNPC>(*runtimeFormID);
            if (!npc) {
                REX::WARN("[PackScanner] assignment skipped: target {}:{} plugin {} formID 0x{:08X} did not resolve to TESNPC", target.plugin, target.localFormID, target.plugin, *runtimeFormID);
                return {
                    nullptr,
                    "target_not_npc",
                    std::format("FormID 0x{:08X} in '{}' did not resolve to a TESNPC base record.", *runtimeFormID, target.plugin)
                };
            }

            return { npc, {}, {} };
        }

        CandidateLoadResult LoadAndResolveCandidateInternal(
            const Target& target,
            RE::TESNPC& npc,
            const std::string& npcName,
            const std::string& canonicalKey,
            const CatalogCandidate& candidate,
            const std::filesystem::path& normalizedRoot,
            ResolverContext& resolverContext,
            std::shared_ptr<const AppearancePreset> sharedPreset = {})
        {
            CandidateLoadResult out{};
            if (!sharedPreset) {
                auto loaded = IDENTITY_TIME("startup.read_parse", 0, LoadPreset(candidate.presetPath));
                if (!loaded.preset) {
                    out.failureStatus = CandidateStatus::kParseFailed;
                    for (const auto& issue : loaded.issues) {
                        const auto issueLabel = !candidate.relativeLabel.empty()
                            ? candidate.relativeLabel
                            : RelativeLogPath(issue.path, normalizedRoot);
                        REX::WARN("[PackScanner] preset issue: {}:{}: {} ({})", issueLabel, issue.offset, issue.code, issue.message);
                        out.issues.push_back(CatalogIssue{
                            .severity = IssueSeverity::kError,
                            .code = issue.code,
                            .packID = candidate.packID,
                            .targetKey = canonicalKey,
                            .npcName = npcName,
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
                ResolveAppearanceDependencies(*sharedPreset, &npc, &resolverContext));
            if (!resolvedDependencies.Complete()) {
                out.failureStatus = CandidateStatus::kDependencyFailed;
                for (const auto& issue : resolvedDependencies.issues) {
                    REX::WARN("[PackScanner] preset rejected: preset='{}' unresolved dependency field='{}' value='{}' code='{}' detail='{}'",
                        candidate.relativeLabel, issue.field, issue.value, issue.code, issue.message);
                    out.issues.push_back(CatalogIssue{
                        .severity = IssueSeverity::kError,
                        .code = issue.code,
                        .packID = candidate.packID,
                        .targetKey = canonicalKey,
                        .npcName = npcName,
                        .fileLabel = candidate.relativeLabel,
                        .field = issue.field,
                        .value = issue.value,
                        .message = issue.message,
                        .hint = DiagnosticHintForCode(issue.code, issue.field, issue.value)
                    });
                }
                return out;
            }

            out.prepared = std::make_shared<const PreparedAssignment>(PreparedAssignment{
                .target = target,
                .packID = candidate.packID,
                .presetLabel = candidate.relativeLabel,
                .preset = std::move(sharedPreset),
                .dependencies = std::move(resolvedDependencies)
            });
            return out;
        }
    }

    std::shared_ptr<const PreparedAssignment> CandidateLoadResult::ApplyTo(CatalogCandidate& candidate) &&
    {
        candidate.parsed = true;
        candidate.avmLayerCount = avmLayerCount;
        candidate.headPartCount = headPartCount;
        candidate.presetEditorID = std::move(presetEditorID);
        candidate.presetSex = std::move(presetSex);
        candidate.issues = std::move(issues);
        if (!prepared) candidate.status = failureStatus;
        return std::move(prepared);
    }

    RE::TESNPC* ResolveTarget(const Target& target, const PluginLookupCache& plugins)
    {
        return ResolveTargetWithPluginDetailed(target, plugins.Find(target.plugin)).npc;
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

    std::filesystem::path DefaultStudioDirectory()
    {
        if (const auto logs = SFSE::log::log_directory(); logs && !logs->empty()) {
            return logs->parent_path() / L"OSFIdentity" / L"Studio";
        }
        return {};
    }

    ScanResult RunScanWithCatalog(
        const std::filesystem::path& packsRoot,
        const std::filesystem::path& chargenPresetsRoot,
        const ManagerConfig& config,
        const std::filesystem::path& studioRoot)
    {
        IDENTITY_SCOPE("startup.scan", 0);
        ScanResult scan{};
        const auto normalizedRoot = packsRoot.lexically_normal();
        const auto normalizedStudioRoot = studioRoot.lexically_normal();
        scan.catalog.packsRoot = normalizedRoot;
        scan.catalog.chargenPresetsRoot = chargenPresetsRoot.lexically_normal();
        scan.catalog.studioRoot = normalizedStudioRoot;

        auto discovery = IDENTITY_TIME("startup.discover", 0, DiscoverPacks(packsRoot, chargenPresetsRoot));
        if (!studioRoot.empty()) {
            auto studio = DiscoverStudioPack(studioRoot, chargenPresetsRoot);
            for (auto& issue : studio.issues) {
                const auto relLabel = std::string(kStudioPackID) + "/" + RelativeLogPath(issue.path, normalizedStudioRoot);
                REX::WARN("[PackScanner] studio discovery issue: {}:{}: {} ({})", relLabel, issue.offset, issue.code, issue.message);
                scan.catalog.discoveryIssues.push_back(CatalogIssue{
                    .severity = IssueSeverity::kError,
                    .code = issue.code,
                    .packID = std::string(kStudioPackID),
                    .targetKey = {},
                    .npcName = {},
                    .fileLabel = relLabel,
                    .field = {},
                    .value = {},
                    .message = issue.message,
                    .hint = DiagnosticHintForCode(issue.code)
                });
            }
            for (auto& studioPack : studio.packs) {
                // Keep user-writable CharUI Studio distinct from any identically named Data/ pack.
                const bool exists = std::ranges::any_of(discovery.packs, [&](const Pack& existing) {
                    return Util::EqualsASCIIFolded(existing.id, studioPack.id);
                });
                if (!exists) {
                    discovery.packs.push_back(std::move(studioPack));
                }
            }
        }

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
                .rootPath = pack.rootPath
            });
        }

        const auto* handler = RE::TESDataHandler::GetSingleton();
        if (!handler) {
            REX::WARN("[PackScanner] assignment skipped: TESDataHandler not available");
            RecomputeCatalogState(scan.catalog, config);
            return scan;
        }

        const PluginLookupCache pluginCache{ handler };
        ResolverContext resolverContext{ &pluginCache };

        // Preserve the highest-priority spelling when multiple target keys resolve to the same base.
        std::ranges::sort(discovery.packs, [&](std::string_view left, std::string_view right) {
            return config.ComparePacks(left, right);
        }, &Pack::id);

        struct ScanTarget
        {
            TargetResolution resolution;
            std::size_t index{};
        };
        std::unordered_map<std::string, ScanTarget, FoldedASCIIHash, FoldedASCIIEqual> targets;
        std::unordered_map<std::uint32_t, std::size_t> byBase;
        auto& npcs = scan.catalog.npcs;

        for (const auto& pack : discovery.packs) {
            for (const auto& assignment : pack.assignments) {
                const auto [entry, inserted] = targets.try_emplace(CanonicalTargetKey(assignment.target));
                const auto& canonicalKey = entry->first;
                auto& [resolution, index] = entry->second;
                if (inserted) {
                    resolution = IDENTITY_TIME("startup.target", 0,
                        ResolveTargetWithPluginDetailed(assignment.target, pluginCache.Find(assignment.target.plugin)));
                    auto* base = resolution.npc;
                    index = base ? byBase.try_emplace(base->GetFormID(), npcs.size()).first->second : npcs.size();
                    if (index == npcs.size()) {
                        auto& npc = npcs.emplace_back();
                        npc.canonicalKey = canonicalKey;
                        npc.target = assignment.target;
                        if (base) {
                            npc.target.plugin = std::string(pluginCache.CanonicalName(assignment.target.plugin));
                        }
                        npc.displayName = SafeNpcDisplayName(base, canonicalKey);
                        if (base) {
                            npc.runtimeFormID = base->GetFormID();
                            if (const char* id = base->GetFormEditorID()) npc.editorID = id;
                            npc.raceName = RaceName(*base);
                            npc.sex = base->IsFemale() ? "Female" : "Male";
                            npc.isUnique = base->IsUnique();
                            npc.targetResolved = true;
                        } else {
                            npc.unresolvedReason = resolution.message;
                        }
                    }
                }

                auto& candidate = npcs[index].candidates.emplace_back();
                candidate.packID = pack.id;
                candidate.presetPath = assignment.presetPath;
                candidate.sourcePath = assignment.sourcePath.empty() ? assignment.presetPath : assignment.sourcePath;
                candidate.relativeLabel = AssignmentLogLabel(assignment, pack.id, normalizedRoot, normalizedStudioRoot);
                candidate.fileName = candidate.sourcePath.filename().string();
                candidate.format = FormatLabelForAssignment(assignment);
                candidate.referencedPreset = assignment.referencedPreset;
                if (!resolution.npc) {
                    candidate.status = CandidateStatus::kTargetUnresolved;
                    candidate.issues.push_back(CatalogIssue{
                        .severity = IssueSeverity::kWarning,
                        .code = resolution.code,
                        .packID = pack.id,
                        .targetKey = canonicalKey,
                        .npcName = npcs[index].displayName,
                        .fileLabel = candidate.relativeLabel,
                        .field = "Target",
                        .value = assignment.target.plugin,
                        .message = resolution.message,
                        .hint = DiagnosticHintForCode(resolution.code, "Target", assignment.target.plugin)
                    });
                }
            }
        }

        RecomputeCatalogState(scan.catalog, config, [&](const CatalogNpc& npc, CatalogCandidate& candidate) {
            auto* base = targets.at(npc.canonicalKey).resolution.npc;
            auto loaded = LoadAndResolveCandidateInternal(npc.target, *base, npc.displayName, npc.canonicalKey,
                candidate, normalizedRoot, resolverContext);
            if (auto prepared = std::move(loaded).ApplyTo(candidate)) {
                scan.assignments.emplace(npc.runtimeFormID, std::move(prepared));
            }
        });

        std::size_t shadowedCount = 0;
        for (const auto& npc : npcs) {
            if (!npc.activeCandidateIndex) continue;
            const auto& winner = npc.candidates[*npc.activeCandidateIndex];
            IDENTITY_DEBUG("[PackScanner] preset winner: base=0x{:08X} target {}:{:08X} pack='{}' preset='{}'",
                npc.runtimeFormID, npc.target.plugin, npc.target.localFormID, winner.packID, winner.relativeLabel);
            if (!npc.HasConflict()) continue;

            std::string_view reason = "alphabetical";
            if (npc.effectiveOverride.mode == NpcOverrideMode::kPack &&
                Util::EqualsASCIIFolded(npc.effectiveOverride.pack, winner.packID)) {
                reason = "pin";
            } else if (config.PackPriorityRank(winner.packID) ||
                       Util::EqualsASCIIFolded(winner.packID, kStudioPackID)) {
                reason = "priority";
            }
            for (const auto& candidate : npc.candidates) {
                if (candidate.status != CandidateStatus::kShadowed) continue;
                ++shadowedCount;
                REX::INFO("[PackScanner] preset loser: base=0x{:08X} target {}:{:08X} pack='{}' preset='{}' is shadowed by pack='{}' preset='{}' reason={}",
                    npc.runtimeFormID, npc.target.plugin, npc.target.localFormID,
                    candidate.packID, candidate.relativeLabel, winner.packID, winner.relativeLabel, reason);
            }
        }

        REX::INFO("[PackScanner] preset selection overview: {} winning, {} unevaluated", scan.assignments.size(), shadowedCount);

        std::ranges::sort(npcs, [](const CatalogNpc& left, const CatalogNpc& right) {
            if (const int cmp = Util::CompareASCIIFolded(left.displayName, right.displayName); cmp != 0) {
                return cmp < 0;
            }
            return Util::CompareASCIIFolded(left.canonicalKey, right.canonicalKey) < 0;
        });

        return scan;
    }

    CandidateLoadResult LoadAndResolveCandidate(
        const Target& target,
        const CatalogCandidate& candidate,
        const std::filesystem::path& packsRoot,
        std::shared_ptr<const AppearancePreset> cachedPreset,
        ResolverContext* resolverContext)
    {
        CandidateLoadResult out{};
        const auto canonicalKey = CanonicalTargetKey(target);
        const auto* handler = RE::TESDataHandler::GetSingleton();
        if (!handler) {
            out.failureStatus = CandidateStatus::kTargetUnresolved;
            out.issues.push_back(CatalogIssue{
                .severity = IssueSeverity::kError,
                .code = "data_handler_unavailable",
                .packID = candidate.packID,
                .targetKey = canonicalKey,
                .npcName = canonicalKey,
                .fileLabel = candidate.relativeLabel,
                .message = "TESDataHandler is unavailable.",
                .hint = DiagnosticHintForCode("data_handler_unavailable")
            });
            return out;
        }

        std::optional<PluginLookupCache> localPluginCache;
        const PluginLookupCache* plugins = (resolverContext && resolverContext->plugins)
            ? resolverContext->plugins
            : &localPluginCache.emplace(handler);

        const auto resolution = ResolveTargetWithPluginDetailed(target, plugins->Find(target.plugin));
        if (!resolution.npc) {
            out.failureStatus = CandidateStatus::kTargetUnresolved;
            out.issues.push_back(CatalogIssue{
                .severity = IssueSeverity::kError,
                .code = resolution.code,
                .packID = candidate.packID,
                .targetKey = canonicalKey,
                .npcName = canonicalKey,
                .fileLabel = candidate.relativeLabel,
                .field = "Target",
                .value = target.plugin,
                .message = resolution.message,
                .hint = DiagnosticHintForCode(resolution.code, "Target", target.plugin)
            });
            return out;
        }

        std::optional<ResolverContext> localResolverContext;
        ResolverContext* context = resolverContext
            ? resolverContext
            : &localResolverContext.emplace(ResolverContext{ plugins });

        return LoadAndResolveCandidateInternal(
            target,
            *resolution.npc,
            SafeNpcDisplayName(resolution.npc, canonicalKey),
            canonicalKey,
            candidate,
            packsRoot.lexically_normal(),
            *context,
            std::move(cachedPreset));
    }
}
