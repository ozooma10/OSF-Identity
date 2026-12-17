#include "Config/ManagerConfig.h"
#include "Config/PackScanner.h"
#include "Events/ReferenceSet3dEvent.h"
#include "Integration/SettingsBridge.h"
#include "Runtime/FaceSaveGuard.h"
#include "Runtime/FaceTextureCompositor.h"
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

        UI::RegisterIdentityManagerMenu();
        Integration::InstallSettingsMenuHandoff();

        const auto configPath = Config::DefaultManagerConfigPath();
        auto configLoad = Config::LoadManagerConfig(configPath);
        const bool configWritable = !configLoad.unsupportedVersion;
        if (configLoad.existed && !configLoad.loaded) {
            REX::WARN("[ManagerConfig] could not load '{}': {}", configPath.string(), configLoad.error);
        }

        auto scan = Config::RunScanWithCatalog(
            Config::DefaultPacksDirectory(),
            Config::DefaultChargenPresetsDirectory(),
            configLoad.config);

        if (configLoad.unsupportedVersion) {
            scan.catalog.discoveryIssues.push_back(Config::CatalogIssue{
                .severity = Config::IssueSeverity::kWarning,
                .code = "manager_config_unsupported",
                .fileLabel = configPath.filename().string(),
                .message = configLoad.error,
                .hint = Config::DiagnosticHintForCode("manager_config_unsupported")
            });
            Config::RecomputeCatalogState(scan.catalog, configLoad.config);
        }

        bool runtimeOperational = false;
        std::string runtimeWarning;

        const bool hasAnyAssignments = !scan.assignments.empty();
        const bool hasAnyPacks = !scan.catalog.packs.empty();

        if (!hasAnyAssignments && !hasAnyPacks) {
            REX::WARN("[PackScanner] startup scan found no valid assignments");
        } else {
            auto* set3dSource = RE::RuntimeComponentDBFactory::ReferenceSet3d::GetEventSource();
            if (!set3dSource) {
                runtimeWarning = "Identity couldn't start, so NPCs keep their original looks. See OSF Identity.log.";
                REX::WARN("[PackScanner] failed to get ReferenceSet3d event source");
            } else if (!Runtime::InstallFaceSaveGuard()) {
                runtimeWarning = "Identity doesn't support this Starfield or Address Library version, so NPCs keep their original looks.";
                REX::ERROR("[PackScanner] save protection unavailable; leaving NPCs untouched");
            } else {
                auto& runtime = Runtime::GetOverlayRuntime();
                // Arm even with 0 initial active assignments if packs are installed
                // (e.g. all packs currently disabled or all NPCs overridden to Vanilla)
                // so live switching inside the Manager UI works immediately.
                auto assignmentsCopy = scan.assignments;
                if (!runtime.Arm(std::move(assignmentsCopy), hasAnyPacks)) {
                    runtimeWarning = "Identity couldn't start, so NPCs keep their original looks. See OSF Identity.log.";
                    REX::WARN("[PackScanner] failed to arm overlay runtime");
                } else {
                    set3dSource->RegisterSink(Events::ReferenceSet3dEventHandler::GetSingleton());
                    runtimeOperational = true;
                    if (!hasAnyAssignments) {
                        REX::WARN("[PackScanner] startup scan found no valid assignments");
                    } else {
                        REX::INFO("[PackScanner] startup scan complete; overlay runtime armed");
                    }
                }
            }
        }

        Integration::PublishStartupDiagnostics(scan.catalog, runtimeOperational || (!hasAnyAssignments && !hasAnyPacks), runtimeWarning);

        Runtime::GetIdentityService().Initialize(
            std::move(scan),
            std::move(configLoad.config),
            configPath,
            configWritable,
            runtimeOperational,
            std::move(runtimeWarning));
    }

    void OnDataLoaded() noexcept
    {
        try {
            RunStartupScan();
        } catch (const std::exception& e) {
            REX::ERROR("[PackScanner] exception during startup scan: {}", e.what());
        } catch (...) {
            REX::ERROR("[PackScanner] unknown exception during startup scan");
        }
    }

    void OnSFSEMessage(SFSE::MessagingInterface::Message* a_message) noexcept
    {
        if (!a_message) {
            return;
        }
        if (a_message->type == SFSE::MessagingInterface::kPostLoad) {
            // Install MenuPaperDoll preview detours single-threaded at kPostLoad,
            // after all plugins' SFSE_PLUGIN_LOAD (so we chain cleanly over earlier
            // detours like OSF Bestiary) and before data/cell worker threads start.
            try {
                (void)Runtime::NpcPreviewStage::Get().Initialize();
            } catch (const std::exception& e) {
                REX::ERROR("[NpcPreviewStage] exception during kPostLoad initialization: {}", e.what());
            } catch (...) {
                REX::ERROR("[NpcPreviewStage] unknown exception during kPostLoad initialization");
            }
            Integration::InitSettingsBridge();
        } else if (a_message->type == SFSE::MessagingInterface::kPostPostDataLoad) {
            OnDataLoaded();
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
    if (!Runtime::PreflightFaceTextureCompositorContract()) {
        REX::CRITICAL("[OSF Identity] face-texture compositor contract failed closed; refusing to load the plugin");
        return false;
    }
    SFSE::GetMessagingInterface()->RegisterListener(OnSFSEMessage);
    return true;
}
