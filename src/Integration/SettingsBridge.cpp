#include "SettingsBridge.h"

#include "OSFSettings.h"
#include "OSFSettings_Diagnostics.h"
#include "UI/IdentityManagerMenu.h"
#include "Util/Log.h"

#include "RE/U/UI.h"
#include "RE/U/UIMessageQueue.h"

#include <atomic>
#include <exception>
#include <mutex>
#include <string>
#include <utility>

namespace Integration
{
    namespace
    {
        constexpr const char* kModId = "osf.identity";

        OSFSettings::API::Client g_settings;
        OSFSettings::API::Diagnostics::Client g_diagnostics;
        std::mutex g_openMutex;
        OSFSettings::API::Invocation g_pendingOpen{ 0 };
        std::atomic<bool> g_handoffSinkRegistered{ false };

        void OnOpenManager(OSFSettings::API::Invocation a_invocation, const char*, const char*, void*) noexcept
        {
            try {
                auto* ui = RE::UI::GetSingleton();
                auto* queue = RE::UIMessageQueue::GetSingleton();
                if (!ui || !queue ||
                    !g_handoffSinkRegistered.load(std::memory_order_acquire) ||
                    !ui->IsMenuRegistered(RE::BSFixedString(UI::kIdentityManagerMenuName)) ||
                    !ui->IsMenuOpen(RE::BSFixedString("OSFSettingsMenu")) ||
                    ui->IsMenuOpen(RE::BSFixedString("LoadingMenu"))) {
                    g_settings.CompleteAction(a_invocation, false, "Identity Manager is unavailable right now.");
                    return;
                }

                OSFSettings::API::Invocation displaced{ 0 };
                {
                    const std::scoped_lock lock{ g_openMutex };
                    displaced = std::exchange(g_pendingOpen, a_invocation);
                }
                if (displaced != 0) {
                    g_settings.CompleteAction(displaced, false, "Superseded by a newer request.");
                }
                if (ui->IsMenuOpen(RE::BSFixedString("PauseMenu"))) {
                    queue->AddMessage(RE::BSFixedString("PauseMenu"), RE::UI_MESSAGE_TYPE::kHide);
                }
                queue->AddMessage(RE::BSFixedString("OSFSettingsMenu"), RE::UI_MESSAGE_TYPE::kHide);
            } catch (...) {
                REX::ERROR("[SettingsBridge] exception during openManager action");
            }
        }

        class SettingsMenuHandoffSink final : public RE::BSTEventSink<RE::MenuOpenCloseEvent>
        {
        public:
            RE::BSEventNotifyControl ProcessEvent(
                const RE::MenuOpenCloseEvent& a_event,
                RE::BSTEventSource<RE::MenuOpenCloseEvent>*) noexcept override
            {
                try {
                    OSFSettings::API::Invocation invocation{ 0 };
                    if (a_event.menuName != RE::BSFixedString("OSFSettingsMenu")) {
                        return RE::BSEventNotifyControl::kContinue;
                    }
                    if (a_event.opening) {
                        {
                            const std::scoped_lock lock{ g_openMutex };
                            invocation = std::exchange(g_pendingOpen, OSFSettings::API::Invocation{ 0 });
                        }
                        if (invocation != 0) {
                            g_settings.CompleteAction(invocation, false, "Settings menu reopened before handoff completed.");
                        }
                        return RE::BSEventNotifyControl::kContinue;
                    }

                    {
                        const std::scoped_lock lock{ g_openMutex };
                        invocation = std::exchange(g_pendingOpen, OSFSettings::API::Invocation{ 0 });
                    }
                    if (!invocation) {
                        return RE::BSEventNotifyControl::kContinue;
                    }

                    auto* ui = RE::UI::GetSingleton();
                    auto* queue = RE::UIMessageQueue::GetSingleton();
                    const bool ready = ui && queue &&
                        ui->IsMenuRegistered(RE::BSFixedString(UI::kIdentityManagerMenuName)) &&
                        !ui->IsMenuOpen(RE::BSFixedString("LoadingMenu"));
                    if (g_settings.CompleteAction(invocation, ready) == OSFSettings::API::Status::Ok && ready) {
                        queue->AddMessage(RE::BSFixedString(UI::kIdentityManagerMenuName), RE::UI_MESSAGE_TYPE::kShow);
                    }
                } catch (...) {
                    REX::ERROR("[SettingsBridge] exception during MenuOpenCloseEvent");
                }
                return RE::BSEventNotifyControl::kContinue;
            }
        };
    }

    void InitSettingsBridge() noexcept
    {
        try {
            const bool hasSettings = g_settings.Init();
            const bool hasDiagnostics = g_diagnostics.Init();
            if (!hasSettings && !hasDiagnostics) {
                REX::INFO("[SettingsBridge] OSF Settings not installed; standalone mode active");
                return;
            }

            if (hasSettings) {
                const auto status = g_settings.RegisterAction(kModId, UI::kOpenManagerActionId, &OnOpenManager, nullptr);
                if (status != OSFSettings::API::Status::Ok) {
                    REX::WARN("[SettingsBridge] openManager action registration returned {}", static_cast<unsigned>(status));
                } else {
                    REX::INFO("[SettingsBridge] connected to OSF Settings");
                }
            }
            if (hasDiagnostics) {
                REX::INFO("[SettingsBridge] connected to OSF Settings Diagnostics");
            }
        } catch (...) {
            REX::ERROR("[SettingsBridge] exception during InitSettingsBridge");
        }
    }

    void InstallSettingsMenuHandoff() noexcept
    {
        if (!g_settings) {
            return;
        }
        try {
            auto* ui = RE::UI::GetSingleton();
            if (!ui) {
                REX::WARN("[SettingsBridge] RE::UI unavailable; settings menu handoff disabled");
                return;
            }
            static SettingsMenuHandoffSink sink;
            ui->RegisterSink(&sink);
            g_handoffSinkRegistered.store(true, std::memory_order_release);
        } catch (...) {
            REX::ERROR("[SettingsBridge] exception installing settings menu handoff");
        }
    }

    void CancelPendingSettingsHandoff() noexcept
    {
        try {
            OSFSettings::API::Invocation pending{ 0 };
            {
                const std::scoped_lock lock{ g_openMutex };
                pending = std::exchange(g_pendingOpen, OSFSettings::API::Invocation{ 0 });
            }
            if (pending != 0) {
                g_settings.CompleteAction(pending, false, "Cancelled by world reset.");
            }
        } catch (...) {
            REX::ERROR("[SettingsBridge] exception cancelling pending settings handoff");
        }
    }

    void PublishStartupDiagnostics(
        const Config::IdentityCatalog& catalog,
        const Config::ManagerConfigLoadResult& config,
        const std::string& runtimeError) noexcept
    {
        using namespace OSFSettings::API;
        if (!g_diagnostics) return;

        try {
            const auto issues = BuildStartupIssues(catalog, config, runtimeError);
            if (const auto result = g_diagnostics.ClearMod(kModId); result != Status::Ok) {
                REX::WARN("[SettingsBridge] could not clear previous issues (status {})", static_cast<unsigned>(result));
            }
            for (const auto& issue : issues) {
                const auto result = g_diagnostics.Report({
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
        }
    }
}
