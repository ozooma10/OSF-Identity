#pragma once

#include "Config/IdentityCatalog.h"

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace Integration
{
    void InitSettingsBridge();
    void InstallSettingsMenuHandoff();

    // Settings keeps an action busy until completion. A late timer or a retired
    // movie can finish only the invocation that started it.
    class SettingsHandoff
    {
    public:
        using Invocation = std::uint64_t;
        using Complete = void (*)(Invocation, const char* error) noexcept;
        using Dispatch = bool (*)(Invocation);

        explicit SettingsHandoff(Complete complete) : m_complete(complete) {}

        void Enable();
        void Open(Invocation invocation, Dispatch hideSettings);
        void SettingsClosed(Dispatch showManager);
        [[nodiscard]] Invocation Opening() const;
        void Finish(Invocation invocation, const char* error = nullptr);
        void Cancel(const char* reason);

    private:
        enum class Stage { kUnavailable, kIdle, kClosingSettings, kOpeningManager };

        void Send(Invocation invocation, Dispatch dispatch, const char* failure);

        Complete m_complete;
        mutable std::mutex m_mutex;
        Stage m_stage{ Stage::kUnavailable };
        Invocation m_pending{};
    };

    [[nodiscard]] SettingsHandoff::Invocation ManagerOpening();
    void ManagerResponded(SettingsHandoff::Invocation invocation);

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
