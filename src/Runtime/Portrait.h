#pragma once

#include <chrono>
#include <cstdint>
#include <optional>

namespace Runtime
{
    enum class PreviewStageState : std::uint8_t
    {
        kUnavailable = 0,
        kIdle = 1,
        kLoading = 2,
        kReady = 3,
        kFailed = 4
    };

    // UI-thread state for one MenuPaperDoll. A new selection starts with a fresh portrait.
    struct Portrait
    {
        using Clock = std::chrono::steady_clock;

        std::optional<Clock::time_point> data3DSeenAt;
        std::optional<Clock::time_point> attachedAt;
        bool nudgedLoadState{};
        bool hairRecoveryAttempted{};

        [[nodiscard]] PreviewStageState CheckReadiness(std::uint8_t phase, bool canFrame, bool apparelVisible, Clock::time_point now) noexcept
        {
            using enum PreviewStageState;
            using namespace std::chrono_literals;

            if (phase != 3 || !canFrame) {
                // A missing actor can stall even the first phase. Only forward progress earns more time.
                if (!m_deadline || phase > m_furthestPhase) {
                    m_furthestPhase = phase;
                    m_deadline = now + 6s;
                }
                return now >= *m_deadline ? kFailed : kLoading;
            }

            if (!attachedAt && !apparelVisible) {
                if (!m_apparelDeadline) m_apparelDeadline = now + 500ms;
                if (now < *m_apparelDeadline) return kLoading;
            }
            m_deadline.reset();
            return kReady;
        }

    private:
        std::uint8_t m_furthestPhase{};
        std::optional<Clock::time_point> m_deadline;
        std::optional<Clock::time_point> m_apparelDeadline;
    };
}
