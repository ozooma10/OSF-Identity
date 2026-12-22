#include "SettingsBridge.h"

#include <format>

namespace Integration
{
    std::vector<StartupIssue> BuildStartupIssues(
        const Config::IdentityCatalog& catalog,
        const Config::ManagerConfigLoadResult& config,
        const std::string& runtimeError)
    {
        using enum Config::IssueSeverity;
        std::vector<StartupIssue> issues;
        if (!runtimeError.empty()) {
            issues.push_back({ "runtime-disabled", kError, "OSF Identity is not running",
                runtimeError, "Check OSF Identity.log for the cause." });
        }
        if (!config.CanSave()) {
            issues.push_back({ "manager-config", kWarning, "Identity Manager changes last only for this session",
                config.error, config.unsupportedVersion
                    ? "Keep manager.json and use a compatible version of OSF Identity."
                    : "Back up manager.json, fix the file or its permissions, then restart Starfield." });
        }

        std::size_t count = 0;
        auto severity = kWarning;
        catalog.VisitIssues([&](const Config::CatalogIssue& issue) {
            if (issue.code != "package_root_missing" &&
                (issue.packID.empty() || !config.config.IsPackDisabled(issue.packID))) {
                ++count;
                if (issue.severity == kError) severity = kError;
            }
            return true;
        });
        if (count) {
            issues.push_back({ "scan-issues", severity, std::format("{} pack problem{}", count, count == 1 ? "" : "s"),
                "Affected NPCs use the next pack or keep their original look.",
                "Open Identity Manager and look for the packs and people marked in amber." });
        }
        return issues;
    }
}
