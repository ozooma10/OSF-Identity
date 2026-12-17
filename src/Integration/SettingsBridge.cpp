#include "SettingsBridge.h"

#include "OSFSettings.h"
#include "OSFSettings_Diagnostics.h"
#include "UI/IdentityManagerMenu.h"
#include "Util/Log.h"

#include "RE/U/UI.h"
#include "RE/U/UIMessageQueue.h"

#include <format>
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
        bool g_handoffSinkRegistered{ false };

        void OnOpenManager(OSFSettings::API::Invocation a_invocation, const char*, const char*, void*) noexcept
        {
            try {
                auto* ui = RE::UI::GetSingleton();
                auto* queue = RE::UIMessageQueue::GetSingleton();
                if (!ui || !queue ||
                    !ui->IsMenuRegistered(RE::BSFixedString(UI::kIdentityManagerMenuName)) ||
                    !ui->IsMenuOpen(RE::BSFixedString("OSFSettingsMenu")) ||
                    ui->IsMenuOpen(RE::BSFixedString("LoadingMenu"))) {
                    g_settings.CompleteAction(a_invocation, false, "Identity Manager is unavailable right now.");
                    return;
                }

                {
                    const std::scoped_lock lock{ g_openMutex };
                    g_pendingOpen = a_invocation;
                }
                if (ui->IsMenuOpen(RE::BSFixedString("PauseMenu"))) {
                    queue->AddMessage(RE::BSFixedString("PauseMenu"), RE::UI_MESSAGE_TYPE::kHide);
                }
                queue->AddMessage(RE::BSFixedString("OSFSettingsMenu"), RE::UI_MESSAGE_TYPE::kHide);
            } catch (...) {
                g_settings.CompleteAction(a_invocation, false, "Could not open Identity Manager.");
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
                    if (a_event.menuName != RE::BSFixedString("OSFSettingsMenu")) {
                        return RE::BSEventNotifyControl::kContinue;
                    }
                    if (a_event.opening) {
                        const std::scoped_lock lock{ g_openMutex };
                        g_pendingOpen = 0;
                        return RE::BSEventNotifyControl::kContinue;
                    }

                    OSFSettings::API::Invocation invocation = 0;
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
                    REX::ERROR("[SettingsBridge] exception in SettingsMenuHandoffSink");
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
            REX::ERROR("[SettingsBridge] exception during initialization");
        }
    }

    void InstallSettingsMenuHandoff() noexcept
    {
        try {
            if (!g_settings || g_handoffSinkRegistered) {
                return;
            }
            if (auto* ui = RE::UI::GetSingleton()) {
                static SettingsMenuHandoffSink sink;
                ui->RegisterSink(&sink);
                g_handoffSinkRegistered = true;
            }
        } catch (...) {
            REX::ERROR("[SettingsBridge] could not register MenuOpenCloseEvent sink");
        }
    }

    void PublishStartupDiagnostics(
        const Config::IdentityCatalog& a_catalog,
        const bool a_runtimeOperational,
        const std::string_view a_runtimeError) noexcept
    {
        if (!g_diagnostics) {
            return;
        }
        try {
            g_diagnostics.ClearMod(kModId);

            if (!a_runtimeOperational && !a_runtimeError.empty()) {
                const std::string detail(a_runtimeError);
                g_diagnostics.Report(OSFSettings::API::Diagnostics::Issue{
                    .modId = kModId,
                    .id = "runtime-disabled",
                    .severity = OSFSettings::API::Diagnostics::Severity::Error,
                    .title = "OSF Identity runtime protection unavailable",
                    .impact = detail.c_str(),
                    .nextSteps = "Check OSF Identity.log and verify that OSF Identity and Address Library match your Starfield version."
                });
                return;
            }

            const auto issues = a_catalog.CollectAllIssues();
            std::size_t errorCount = 0;
            std::size_t warningCount = 0;
            for (const auto& issue : issues) {
                if (issue.code == "package_root_missing") {
                    continue;
                }
                if (issue.severity == Config::IssueSeverity::kError) {
                    ++errorCount;
                } else {
                    ++warningCount;
                }
            }

            if (errorCount > 0 || warningCount > 0) {
                const auto title = std::format("{} pack or preset issue{} detected",
                    errorCount + warningCount,
                    (errorCount + warningCount) == 1 ? "" : "s");
                const auto impact = std::format("{} error(s) and {} warning(s) were skipped during pack scan. Affected NPCs fall back to the next pack or keep their vanilla look.",
                    errorCount, warningCount);
                g_diagnostics.Report(OSFSettings::API::Diagnostics::Issue{
                    .modId = kModId,
                    .id = "scan-issues",
                    .severity = errorCount > 0
                        ? OSFSettings::API::Diagnostics::Severity::Error
                        : OSFSettings::API::Diagnostics::Severity::Warning,
                    .title = title.c_str(),
                    .impact = impact.c_str(),
                    .nextSteps = "Open OSF Identity Manager (from Home or this page) and check the Issues tab for exact fixes."
                });
            }
        } catch (...) {
            REX::ERROR("[SettingsBridge] failed to publish diagnostics");
        }
    }
}
