#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "RE/N/NiBound.h"
#include "Util/String.h"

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

    struct BodyAnchor
    {
        RE::NiPoint3 center{ 0.0f, 0.0f, 0.95f };
        float radius{ 1.0f };
        float headZ{ 1.56f };
    };

    // UI-thread state for one MenuPaperDoll. A new selection starts with a fresh portrait.
    struct Portrait
    {
        using Clock = std::chrono::steady_clock;

        std::optional<Clock::time_point> data3DSeenAt;
        std::optional<Clock::time_point> attachedAt;
        bool nudgedLoadState{};

        std::optional<BodyAnchor> anchor;
        RE::NiPoint3 forward;
        RE::NiPoint3 up;
        RE::NiPoint3 right;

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

        [[nodiscard]] bool BeginHairCheck(Clock::time_point now) noexcept
        {
            using namespace std::chrono_literals;
            if (m_hairChecked || !attachedAt || now - *attachedAt < 300ms) return false;
            m_hairChecked = true;
            return true;
        }

        static bool IsHairGeometry(std::string_view name, std::span<const std::string> editorIDs)
        {
            const auto contains = [name](std::string_view part) {
                return !part.empty() && std::ranges::contains_subrange(
                    name, part, {}, Util::ToLowerASCII, Util::ToLowerASCII);
            };
            return std::ranges::any_of(editorIDs, contains) || (contains("hair") && !contains("facialhair"));
        }

        void CaptureBasis(const RE::NiPoint4& defaultForward, const RE::NiPoint4& defaultRight) noexcept
        {
            m_horizontal = Normalize({ defaultForward.x, defaultForward.y, 0.0f }, { 0.0f, -1.0f, 0.0f });
            right = Normalize(m_horizontal.Cross({ 0.0f, 0.0f, 1.0f }), { -1.0f, 0.0f, 0.0f });
            if (right.Dot({ defaultRight.x, defaultRight.y, defaultRight.z }) < 0.0f) right = -right;
        }

        void SetPitch(float radians) noexcept
        {
            const RE::NiPoint3 worldUp{ 0.0f, 0.0f, 1.0f };
            const auto cosine = std::cos(radians);
            const auto sine = std::sin(radians);
            forward = Normalize(m_horizontal * cosine + worldUp * sine, m_horizontal);
            up = Normalize(worldUp * cosine - m_horizontal * sine, worldUp);
        }

        // Keep the last good sample for this doll if both sources disappear during a rebuild.
        bool SampleBody(const RE::NiPoint3& root, const RE::NiPoint3* head, const RE::NiBound& bounds) noexcept
        {
            if (head && IsFinite(*head)) {
                const float rootZ = IsFinite(root) ? root.z : 0.0f;
                const float height = std::clamp(head->z + 0.24f - rootZ, 1.10f, 2.40f);
                anchor = BodyAnchor{
                    { head->x, head->y, rootZ + height * 0.50f },
                    std::clamp(height * 0.54f, 0.72f, 1.35f),
                    head->z - 0.04f
                };
                return true;
            }
            const auto& [center, radius] = bounds;
            if (IsFinite(center) && radius >= 0.12f && radius <= 12.0f) {
                anchor = BodyAnchor{ center, std::clamp(radius, 0.65f, 2.5f), center.z + radius * 0.55f };
                return true;
            }
            return false;
        }

        static bool IsFinite(const RE::NiPoint3& point) noexcept
        {
            return std::isfinite(point.x) && std::isfinite(point.y) && std::isfinite(point.z);
        }

    private:
        static RE::NiPoint3 Normalize(const RE::NiPoint3& vector, const RE::NiPoint3& fallback) noexcept
        {
            // Unitize uses a different threshold and zeros degenerate vectors.
            const float squared = vector.SqrLength();
            if (!std::isfinite(squared) || squared <= 1e-8f) return fallback;
            return vector * (1.0f / std::sqrt(squared));
        }

        bool m_hairChecked{};
        RE::NiPoint3 m_horizontal;
        std::uint8_t m_furthestPhase{};
        std::optional<Clock::time_point> m_deadline;
        std::optional<Clock::time_point> m_apparelDeadline;
    };
}
