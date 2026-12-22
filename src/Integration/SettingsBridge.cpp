#include "SettingsBridge.h"

#include "OSFSettings_Diagnostics.h"
#include "Runtime/FaceSaveGuard.h"
#include "UI/IdentityManagerMenu.h"

#include "RE/U/UI.h"
#include "RE/U/UIMessageQueue.h"

#include <bit>
#include <chrono>
#include <exception>
#include <Windows.h>
#undef ERROR

namespace Integration
{
    namespace
    {
        using OSFSettings::API::Invocation;
        using OSFSettings::API::Status;

        constexpr auto kModId = "osf.identity";
        constexpr auto kSettingsMenu = "OSFSettingsMenu";
        void Complete(Invocation invocation, const char* error) noexcept;

        struct BridgeState
        {
            OSFSettings::API::Client settings;
            OSFSettings::API::Diagnostics::Client diagnostics;
            SettingsHandoff handoff{ Complete };
        };

        BridgeState& State()
        {
            // Process-lifetime storage so a 5s openManager timeout timer cannot race static teardown at exit.
            static auto* state = new BridgeState();
            return *state;
        }

        void Complete(Invocation invocation, const char* error) noexcept
        {
            const auto status = State().settings.CompleteAction(invocation, !error, error);
            // Settings retires outstanding invocations when it clears the session.
            if (status != Status::Ok && status != Status::UnknownInvocation) {
                REX::WARN("[SettingsBridge] could not complete openManager {} (status {})",
                    invocation, static_cast<unsigned>(status));
            }
        }

        void CALLBACK Timeout(PTP_CALLBACK_INSTANCE, void* context, PTP_TIMER timer) noexcept
        {
            ::CloseThreadpoolTimer(timer);
            // The SDK allows completion on a worker. No engine or movie access here.
            State().handoff.Finish(reinterpret_cast<Invocation>(context), "Identity Manager did not open in time.");
        }

        bool HideSettings(Invocation invocation)
        {
            using namespace std::chrono_literals;
            auto* ui = RE::UI::GetSingleton();
            auto* queue = RE::UIMessageQueue::GetSingleton();
            if (!ui || !queue || !ui->IsMenuOpen(kSettingsMenu) || ui->IsMenuOpen("LoadingMenu") ||
                ui->IsMenuOpen(UI::kIdentityManagerMenuName)) {
                return false;
            }

            // The callback owns the one-shot timer. Carry only the non-reusable SDK token.
            static_assert(sizeof(Invocation) == sizeof(void*));
            auto* timer = ::CreateThreadpoolTimer(Timeout, reinterpret_cast<void*>(invocation), nullptr);
            if (!timer) {
                REX::ERROR("[SettingsBridge] could not schedule openManager timeout (Win32 error {})", ::GetLastError());
                return false;
            }
            // Negative FILETIME values are relative delays in 100 ns ticks.
            using Tick = std::chrono::duration<std::int64_t, std::ratio<1, 10'000'000>>;
            constexpr Tick timeout = 5s;
            auto due = std::bit_cast<FILETIME>(-timeout.count());
            ::SetThreadpoolTimer(timer, &due, 0, 0);

            if (ui->IsMenuOpen("PauseMenu")) queue->AddMessage("PauseMenu", RE::UI_MESSAGE_TYPE::kHide);
            queue->AddMessage(kSettingsMenu, RE::UI_MESSAGE_TYPE::kHide);
            return true;
        }

        bool ShowManager(Invocation invocation)
        {
            auto* ui = RE::UI::GetSingleton();
            auto* queue = RE::UIMessageQueue::GetSingleton();
            if (!ui || !queue || ui->IsMenuOpen("LoadingMenu") ||
                !ui->IsMenuRegistered(UI::kIdentityManagerMenuName) || State().handoff.Opening() != invocation) {
                return false;
            }
            queue->AddMessage(UI::kIdentityManagerMenuName, RE::UI_MESSAGE_TYPE::kShow);
            return true;
        }

        void OnOpenManager(Invocation invocation, const char*, const char*, void*) noexcept
        {
            try {
                State().handoff.Open(invocation, HideSettings);
            } catch (const std::exception& e) {
                REX::ERROR("[SettingsBridge] openManager failed: {}", e.what());
            } catch (...) {
                REX::ERROR("[SettingsBridge] unknown exception during openManager");
            }
        }

        class SettingsMenuHandoffSink final :
            public RE::BSTEventSink<RE::MenuOpenCloseEvent>,
            public RE::BSTEventSink<RE::GameResetEvent>,
            public RE::BSTEventSink<RE::SaveLoadEvent>,
            public RE::BSTEventSink<RE::TESLoadGameEvent>
        {
        public:
            RE::BSEventNotifyControl ProcessEvent(const RE::MenuOpenCloseEvent& event,
                RE::BSTEventSource<RE::MenuOpenCloseEvent>*) noexcept override
            {
                try {
                    if (event.menuName == kSettingsMenu) {
                        if (event.opening) State().handoff.Cancel("Settings reopened before Identity Manager was ready.");
                        else State().handoff.SettingsClosed(ShowManager);
                    } else if (event.opening && (event.menuName == "MainMenu" || event.menuName == "LoadingMenu")) {
                        State().handoff.Cancel("Game session changed.");
                    } else if (!event.opening && event.menuName == UI::kIdentityManagerMenuName) {
                        State().handoff.Cancel("Identity Manager closed before it was ready.");
                    }
                } catch (const std::exception& e) {
                    REX::ERROR("[SettingsBridge] menu handoff failed: {}", e.what());
                } catch (...) {
                    REX::ERROR("[SettingsBridge] unknown exception during menu handoff");
                }
                return RE::BSEventNotifyControl::kContinue;
            }

            RE::BSEventNotifyControl ProcessEvent(const RE::SaveLoadEvent& event,
                RE::BSTEventSource<RE::SaveLoadEvent>*) noexcept override
            {
                if (event.status == RE::SaveLoadEvent::Status::kBegin && Runtime::IsLoadOperation(event.opType)) {
                    State().handoff.Cancel("Game loading.");
                }
                return RE::BSEventNotifyControl::kContinue;
            }

            RE::BSEventNotifyControl ProcessEvent(const RE::GameResetEvent&,
                RE::BSTEventSource<RE::GameResetEvent>*) noexcept override
            {
                State().handoff.Cancel("Game session reset.");
                return RE::BSEventNotifyControl::kContinue;
            }

            RE::BSEventNotifyControl ProcessEvent(const RE::TESLoadGameEvent&,
                RE::BSTEventSource<RE::TESLoadGameEvent>*) noexcept override
            {
                State().handoff.Cancel("Game loaded.");
                return RE::BSEventNotifyControl::kContinue;
            }
        };
    }

    void InitSettingsBridge()
    {
        auto& state = State();
        state.diagnostics.Init();
        if (!state.settings.Init()) {
            if (!state.diagnostics) REX::INFO("[SettingsBridge] OSF Settings unavailable, running standalone");
            return;
        }

        const auto status = state.settings.IsReady()
            ? state.settings.RegisterAction(kModId, UI::kOpenManagerActionId, &OnOpenManager, nullptr)
            : Status::NotReady;
        if (status != Status::Ok) {
            REX::WARN("[SettingsBridge] could not register openManager (status {})", static_cast<unsigned>(status));
            state.settings = {};
        }
    }

    void InstallSettingsMenuHandoff()
    {
        auto& state = State();
        if (!state.settings) return;

        auto* ui = RE::UI::GetSingleton();
        auto* reset = RE::GameResetEvent::GetEventSource();
        auto* load = RE::SaveLoadEvent::GetEventSource();
        auto* loaded = RE::TESLoadGameEvent::GetEventSource();
        if (!ui || !reset || !load || !loaded) {
            REX::WARN("[SettingsBridge] lifecycle events unavailable, openManager disabled");
            return;
        }
        static SettingsMenuHandoffSink sink;
        ui->RegisterSink<RE::MenuOpenCloseEvent>(&sink);
        reset->RegisterSink(&sink);
        load->RegisterSink(&sink);
        loaded->RegisterSink(&sink);
        state.handoff.Enable();
    }

    SettingsHandoff::Invocation ManagerOpening()
    {
        return State().handoff.Opening();
    }

    void ManagerResponded(SettingsHandoff::Invocation invocation)
    {
        State().handoff.Finish(invocation);
    }

    void PublishStartupDiagnostics(
        const Config::IdentityCatalog& catalog,
        const Config::ManagerConfigLoadResult& config,
        const std::string& runtimeError) noexcept
    {
        using namespace OSFSettings::API;
        auto& diagnostics = State().diagnostics;
        if (!diagnostics) return;

        try {
            const auto issues = BuildStartupIssues(catalog, config, runtimeError);
            if (const auto result = diagnostics.ClearMod(kModId); result != Status::Ok) {
                REX::WARN("[SettingsBridge] could not clear previous issues (status {})", static_cast<unsigned>(result));
            }
            for (const auto& issue : issues) {
                const auto result = diagnostics.Report({
                    .modId = kModId,
                    .id = issue.id,
                    .severity = issue.severity == Config::IssueSeverity::kError
                        ? Diagnostics::Severity::Error : Diagnostics::Severity::Warning,
                    .title = issue.title.c_str(),
                    .impact = issue.impact.c_str(),
                    .nextSteps = issue.nextSteps
                });
                if (result != Status::Ok) {
                    REX::WARN("[SettingsBridge] could not report {} (status {})", issue.id, static_cast<unsigned>(result));
                }
            }
        } catch (const std::exception& e) {
            REX::ERROR("[SettingsBridge] could not publish diagnostics: {}", e.what());
        } catch (...) {
            REX::ERROR("[SettingsBridge] unknown exception while publishing diagnostics");
        }
    }
}
