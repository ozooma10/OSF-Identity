#include "Config/ManagerConfig.h"
#include "Config/PackScanner.h"
#include "Events/ReferenceSet3dEvent.h"
#include "Integration/SettingsBridge.h"
#include "Runtime/FaceSaveGuard.h"
#include "Runtime/IdentityService.h"
#include "Runtime/NpcPreviewStage.h"
#include "Runtime/OverlayRuntime.h"
#include "UI/IdentityManagerMenu.h"
#include "Util/Performance.h"

namespace
{
    void RunStartupScan()
    {
        IDENTITY_SCOPE("startup.total", 0);

        const auto configPath = Config::DefaultManagerConfigPath();
        const auto studioDir = Config::DefaultStudioDirectory();
        auto configLoad = Config::LoadManagerConfig(configPath);
        auto scan = Config::RunScanWithCatalog(
            Config::DefaultPacksDirectory(),
            Config::DefaultChargenPresetsDirectory(),
            configLoad.config,
            studioDir);

        if (!configLoad.CanSave()) {
            REX::WARN("[ManagerConfig] session only, leaving '{}' untouched. {}", configPath.string(), configLoad.error);
        }

        bool runtimeOperational = false;
        std::string runtimeWarning;

        // Always arm FaceSaveGuard, ReferenceSet3d, and OverlayRuntime even when zero packs
        // are installed so live edits from CharUI Studio work immediately without restarting.
        auto* set3dSource = RE::RuntimeComponentDBFactory::ReferenceSet3d::GetEventSource();
        if (!set3dSource) {
            runtimeWarning = "Identity couldn't start, so NPCs keep their original looks. See OSF Identity.log.";
            REX::WARN("[PackScanner] failed to get ReferenceSet3d event source");
        } else if (!Runtime::InstallFaceSaveGuard()) {
            runtimeWarning = "Identity couldn't start, so NPCs keep their original looks. See OSF Identity.log.";
            REX::ERROR("[PackScanner] save protection unavailable; leaving NPCs untouched");
        } else {
            auto& runtime = Runtime::GetOverlayRuntime();
            std::vector<std::uint32_t> failedStartupBases;
            if (!runtime.Arm(scan.assignments, /*allowEmpty=*/true, failedStartupBases)) {
                runtimeWarning = "Identity couldn't start, so NPCs keep their original looks. See OSF Identity.log.";
                REX::WARN("[PackScanner] failed to arm overlay runtime");
            } else {
                if (!failedStartupBases.empty()) {
                    for (const auto failedBaseID : failedStartupBases) {
                        scan.assignments.erase(failedBaseID);
                        for (auto& npc : scan.catalog.npcs) {
                            if (npc.targetResolved && npc.runtimeFormID == failedBaseID && npc.activeCandidateIndex.has_value()) {
                                auto& cand = npc.candidates[*npc.activeCandidateIndex];
                                cand.status = Config::CandidateStatus::kApplyFailed;
                                cand.issues.push_back(Config::CatalogIssue{
                                    .severity = Config::IssueSeverity::kError,
                                    .code = "startup_apply_failed",
                                    .packID = cand.packID,
                                    .targetKey = npc.canonicalKey,
                                    .npcName = npc.displayName,
                                    .fileLabel = cand.relativeLabel,
                                    .message = "Preset could not be applied to the base NPC record at startup.",
                                    .hint = Config::DiagnosticHintForCode("startup_apply_failed")
                                });
                                npc.activeCandidateIndex.reset();
                                break;
                            }
                        }
                    }
                    // Recount pack totals without promoting unparsed/unapplied fallback candidates.
                    for (auto& pack : scan.catalog.packs) {
                        pack.activeCount = 0;
                        pack.shadowedCount = 0;
                        pack.vanillaExcludedCount = 0;
                        pack.failedCount = 0;
                        pack.issueCount = 0;
                        pack.totalEntries = 0;
                    }
                    for (const auto& issue : scan.catalog.discoveryIssues) {
                        if (issue.packID.empty()) continue;
                        for (auto& pack : scan.catalog.packs) {
                            if (Util::EqualsASCIIFolded(pack.id, issue.packID)) {
                                ++pack.issueCount;
                                break;
                            }
                        }
                    }
                    for (const auto& npc : scan.catalog.npcs) {
                        for (const auto& cand : npc.candidates) {
                            for (auto& pack : scan.catalog.packs) {
                                if (!Util::EqualsASCIIFolded(pack.id, cand.packID)) continue;
                                ++pack.totalEntries;
                                pack.issueCount += cand.issues.size();
                                switch (cand.status) {
                                case Config::CandidateStatus::kActive: ++pack.activeCount; break;
                                case Config::CandidateStatus::kShadowed: ++pack.shadowedCount; break;
                                case Config::CandidateStatus::kDisabledByNpc: ++pack.vanillaExcludedCount; break;
                                case Config::CandidateStatus::kParseFailed:
                                case Config::CandidateStatus::kDependencyFailed:
                                case Config::CandidateStatus::kTargetUnresolved:
                                case Config::CandidateStatus::kApplyFailed: ++pack.failedCount; break;
                                default: break;
                                }
                                break;
                            }
                        }
                    }
                }
                set3dSource->RegisterSink(Events::ReferenceSet3dEventHandler::GetSingleton());
                runtimeOperational = true;
                if (scan.assignments.empty()) {
                    REX::INFO("[PackScanner] startup scan found no active assignments; overlay runtime armed for Studio/Manager");
                } else {
                    REX::INFO("[PackScanner] startup scan complete; overlay runtime armed");
                }
            }
        }

        Integration::PublishStartupDiagnostics(scan.catalog, configLoad, runtimeWarning);

        Runtime::GetIdentityService().Initialize(
            std::move(scan),
            std::move(configLoad),
            configPath,
            studioDir,
            runtimeOperational,
            std::move(runtimeWarning));
    }

    void OnSFSEMessage(SFSE::MessagingInterface::Message* message) noexcept
    {
        if (!message) {
            return;
        }
        try {
            if (message->type == SFSE::MessagingInterface::kPostLoad) {
                // Install MenuPaperDoll preview detours single-threaded at kPostLoad,
                // after all plugins' SFSE_PLUGIN_LOAD (so we chain cleanly over earlier
                // detours like OSF Bestiary) and before data/cell worker threads start.
                Runtime::NpcPreviewStage::InstallHooks();
                Integration::InitSettingsBridge();
            } else if (message->type == SFSE::MessagingInterface::kPostPostDataLoad) {
                RunStartupScan();
                // Empty catalogs are usable. A failed scan must leave every launcher unavailable.
                if (UI::RegisterIdentityManagerMenu()) {
                    Integration::InstallSettingsMenuHandoff();
                }
            }
        } catch (const std::exception& e) {
            REX::ERROR("[OSF Identity] exception during SFSE message {}: {}", message->type, e.what());
        } catch (...) {
            REX::ERROR("[OSF Identity] unknown exception during SFSE message {}", message->type);
        }
    }
}

SFSE_PLUGIN_LOAD(const SFSE::LoadInterface* a_sfse)
{
#ifdef NDEBUG
    constexpr auto kLogLevel = REX::ELogLevel::Info;
#else
    constexpr auto kLogLevel = REX::ELogLevel::Debug;
#endif
    SFSE::Init(a_sfse, SFSE::InitInfo{
        .logLevel = kLogLevel,
        .trampoline = true,
        .trampolineSize = 512
    });
#ifdef OSF_IDENTITY_PROFILE
    if (!IdentityPerf::Start()) return false;
#endif
    SFSE::GetMessagingInterface()->RegisterListener(OnSFSEMessage);
    return true;
}
