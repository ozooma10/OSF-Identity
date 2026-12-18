#pragma once

#include "Config/IdentityCatalog.h"

#include <string>
#include <vector>

namespace Integration
{
    // Acquires optional OSF Settings and Diagnostics APIs. Silent no-op when OSF Settings is absent.
    void InitSettingsBridge() noexcept;

    // Registers the MenuOpenCloseEvent sink used to hand off from OSFSettingsMenu to OSFIdentityManagerMenu.
    void InstallSettingsMenuHandoff() noexcept;

    // Cancels and completes any pending OSF Settings menu handoff invocation (safe from any thread).
    void CancelPendingSettingsHandoff() noexcept;

    struct StartupIssue
    {
        const char* id;
        Config::IssueSeverity severity;
        std::string title;
        std::string impact;
        const char* nextSteps;
    };

    [[nodiscard]] std::vector<StartupIssue> BuildStartupIssues(
        const Config::IdentityCatalog& catalog,
        const Config::ManagerConfigLoadResult& config,
        const std::string& runtimeError);

    void PublishStartupDiagnostics(
        const Config::IdentityCatalog& catalog,
        const Config::ManagerConfigLoadResult& config,
        const std::string& runtimeError) noexcept;
}
