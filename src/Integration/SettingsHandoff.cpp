#include "SettingsBridge.h"

namespace Integration
{
    void SettingsHandoff::Enable()
    {
        const std::scoped_lock lock{ m_mutex };
        if (m_stage == Stage::kUnavailable) m_stage = Stage::kIdle;
    }

    void SettingsHandoff::Open(Invocation invocation, Dispatch hideSettings)
    {
        bool accepted = false;
        {
            const std::scoped_lock lock{ m_mutex };
            if (m_stage == Stage::kIdle) {
                m_stage = Stage::kClosingSettings;
                m_pending = invocation;
                accepted = true;
            }
        }
        if (!accepted) {
            m_complete(invocation, "Identity Manager is unavailable right now.");
            return;
        }
        Send(invocation, hideSettings, "Could not close Settings to open Identity Manager.");
    }

    void SettingsHandoff::SettingsClosed(Dispatch showManager)
    {
        Invocation invocation;
        {
            const std::scoped_lock lock{ m_mutex };
            if (m_stage != Stage::kClosingSettings) return;
            m_stage = Stage::kOpeningManager;
            invocation = m_pending;
        }
        Send(invocation, showManager, "Could not open Identity Manager.");
    }

    void SettingsHandoff::Send(Invocation invocation, Dispatch dispatch, const char* failure)
    {
        // Calls into the UI can deliver events synchronously. Never hold the lock here.
        try {
            if (dispatch(invocation)) return;
        } catch (...) {
            Finish(invocation, failure);
            throw;
        }
        Finish(invocation, failure);
    }

    SettingsHandoff::Invocation SettingsHandoff::Opening() const
    {
        const std::scoped_lock lock{ m_mutex };
        return m_stage == Stage::kOpeningManager ? m_pending : 0;
    }

    void SettingsHandoff::Finish(Invocation invocation, const char* error)
    {
        {
            const std::scoped_lock lock{ m_mutex };
            if (!m_pending || m_pending != invocation) return;
            if (!error && m_stage != Stage::kOpeningManager) return;
            m_pending = 0;
            m_stage = Stage::kIdle;
        }
        m_complete(invocation, error);
    }

    void SettingsHandoff::Cancel(const char* reason)
    {
        Invocation invocation;
        {
            const std::scoped_lock lock{ m_mutex };
            invocation = m_pending;
        }
        if (invocation) Finish(invocation, reason);
    }
}
