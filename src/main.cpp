#include "Config/PackScanner.h"
#include "Util/Performance.h"
#include "Events/ReferenceSet3dEvent.h"
#include "Runtime/FaceSaveGuard.h"
#include "Runtime/FaceTextureCompositor.h"
#include "Runtime/OverlayRuntime.h"

namespace
{
    void RunStartupScan()
    {
        IDENTITY_SCOPE("startup.total", 0);
        auto assignments = Config::RunScan(Config::DefaultPacksDirectory(), Config::DefaultChargenPresetsDirectory());
        if (assignments.empty()) {
            REX::WARN("[PackScanner] startup scan found no valid assignments");
            return;
        }

        auto* set3dSource = RE::RuntimeComponentDBFactory::ReferenceSet3d::GetEventSource();
        if (!set3dSource) {
            REX::WARN("[PackScanner] failed to get ReferenceSet3d event source");
            return;
        }

        if (!Runtime::InstallFaceSaveGuard()) {
            REX::ERROR("[PackScanner] save protection unavailable; leaving NPCs untouched");
            return;
        }
        auto& runtime = Runtime::GetOverlayRuntime();
        if (!runtime.Arm(std::move(assignments))) {
            REX::WARN("[PackScanner] failed to arm overlay runtime");
            return;
        }

        set3dSource->RegisterSink(Events::ReferenceSet3dEventHandler::GetSingleton());
        REX::INFO("[PackScanner] startup scan complete; overlay runtime armed");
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
        if (a_message && a_message->type == SFSE::MessagingInterface::kPostPostDataLoad) {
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
        .trampolineSize = 32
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
