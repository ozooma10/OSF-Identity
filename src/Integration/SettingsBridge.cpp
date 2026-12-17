#include "SettingsBridge.h"

#include "OSFSettings.h"
#include "OSFSettings_Diagnostics.h"
#include "UI/IdentityManagerMenu.h"
#include "Util/Log.h"

#include "RE/U/UI.h"
#include "RE/U/UIMessageQueue.h"

#include <atomic>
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
        std::atomic<bool> g_handoffSinkRegistered{ false };

        void OnOpenManager(OSFSettings::API::Invocation a_invocation, const char*, const char*, void*) noexcept
        {
            bool stored = false;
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
                    stored = true;
                }
                if (displaced != 0) {
                    g_settings.CompleteAction(displaced, false, "Superseded by a newer request.");
                }
                if (ui->IsMenuOpen(RE::BSFixedString("PauseMenu"))) {
                    queue->AddMessage(RE::BSFixedString("PauseMenu"), RE::UI_MESSAGE_TYPE::kHide);
                }
                queue->AddMessage(RE::BSFixedString("OSFSettingsMenu"), RE::UI_MESSAGE_TYPE::kHide);
            } catch (...) {
                bool shouldComplete = !stored;
                if (stored) {
                    const std::scoped_lock lock{ g_openMutex };
                    if (g_pendingOpen == a_invocation) {
                        g_pendingOpen = 0;
                        shouldComplete = true;
                    }
                }
                if (shouldComplete) {
                    g_settings.CompleteAction(a_invocation, false, "Could not open Identity Manager.");
                }
            }
        }

        class SettingsMenuHandoffSink final : public RE::BSTEventSink<RE::MenuOpenCloseEvent>
        {
        public:
            RE::BSEventNotifyControl ProcessEvent(
                const RE::MenuOpenCloseEvent& a_event,
                RE::BSTEventSource<RE::MenuOpenCloseEvent>*) noexcept override
            {
                OSFSettings::API::Invocation invocation{ 0 };
                bool completed = false;
                try {
                    if (a_event.menuName != RE::BSFixedString("OSFSettingsMenu")) {
                        return RE::BSEventNotifyControl::kContinue;
                    }
                    if (a_event.opening) {
                        {
                            const std::scoped_lock lock{ g_openMutex };
                            invocation = std::exchange(g_pendingOpen, OSFSettings::API::Invocation{ 0 });
                        }
                        if (invocation != 0) {
                            completed = true;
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
                    completed = true;
                    if (g_settings.CompleteAction(invocation, ready) == OSFSettings::API::Status::Ok && ready) {
                        queue->AddMessage(RE::BSFixedString(UI::kIdentityManagerMenuName), RE::UI_MESSAGE_TYPE::kShow);
                    }
                } catch (...) {
                    if (invocation != 0 && !completed) {
                        g_settings.CompleteAction(invocation, false, "Could not open Identity Manager.");
                    }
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
            if (!g_settings || g_handoffSinkRegistered.load(std::memory_order_acquire)) {
                return;
            }
            if (auto* ui = RE::UI::GetSingleton()) {
                static SettingsMenuHandoffSink sink;
                ui->RegisterSink(&sink);
                g_handoffSinkRegistered.store(true, std::memory_order_release);
            }
        } catch (...) {
            REX::ERROR("[SettingsBridge] could not register MenuOpenCloseEvent sink");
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
                    .title = "OSF Identity is not running",
                    .impact = detail.c_str(),
                    .nextSteps = "Check that OSF Identity and Address Library match your Starfield version."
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
                const auto title = std::format("{} pack problem{}",
                    errorCount + warningCount,
                    (errorCount + warningCount) == 1 ? "" : "s");
                g_diagnostics.Report(OSFSettings::API::Diagnostics::Issue{
                    .modId = kModId,
                    .id = "scan-issues",
                    .severity = errorCount > 0
                        ? OSFSettings::API::Diagnostics::Severity::Error
                        : OSFSettings::API::Diagnostics::Severity::Warning,
                    .title = title.c_str(),
                    .impact = "Affected NPCs use the next pack or keep their original look.",
                    .nextSteps = "Open Identity Manager and look for the packs and people marked in amber."
                });
            }
        } catch (...) {
            REX::ERROR("[SettingsBridge] failed to publish diagnostics");
        }
    }
}
