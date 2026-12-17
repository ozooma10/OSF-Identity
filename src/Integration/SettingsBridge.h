#pragma once

#include "Config/IdentityCatalog.h"

#include <string_view>

namespace Integration
{
    // Acquires optional OSF Settings and Diagnostics APIs. Silent no-op when OSF Settings is absent.
    void InitSettingsBridge() noexcept;

    // Registers the MenuOpenCloseEvent sink used to hand off from OSFSettingsMenu to OSFIdentityManagerMenu.
    void InstallSettingsMenuHandoff() noexcept;

    // Cancels and completes any pending OSF Settings menu handoff invocation (safe from any thread).
    void CancelPendingSettingsHandoff() noexcept;

    // Publishes startup scan/runtime diagnostics to OSF Settings' Mod Issues tab if connected.
    void PublishStartupDiagnostics(
        const Config::IdentityCatalog& a_catalog,
        bool a_runtimeOperational,
        std::string_view a_runtimeError = {}) noexcept;
}
