#pragma once

#include "Config/PreparedAssignment.h"
#include "OverlayPlan.h"

#include <atomic>
#include <memory>
#include <mutex>

namespace Runtime
{
    struct FaceTextureComposite;
    using AssignmentMap = Config::PreparedAssignmentMap;

    class OverlayRuntime
    {
    public:
        ~OverlayRuntime();
        bool Arm(AssignmentMap a_assignments);
        void OnReferenceSet3d(RE::TESObjectREFR* a_ref);
        void OnWorldEvent(OverlayPlan::Transition event) noexcept;
        [[nodiscard]] bool IsArmed() const;

    private:
        struct RebindCache;
        using Step = OverlayPlan::Step;
        using Result = OverlayPlan::Result;

        bool StartPump();
        void PumpPendingBases();
        void Run(const Step& step) noexcept;
        Result Execute(Step& step, FaceTextureComposite*& output,
            std::shared_ptr<const Config::PreparedAssignment>& prepared, std::uintptr_t& replacement);
        Result ApplyActor(Step& step, RE::TESNPC& target, const Config::PreparedAssignment& assignment);
        bool Current(const Step& step);
        void Drop(const Step& step);
        void UpdatePumpSchedule(OverlayPlan::Clock::time_point a_now) noexcept;

        AssignmentMap m_assignments;
        OverlayPlan m_plan;
        // Submitted outputs belong to the renderer for process lifetime.
        // Only this active output may be polled or finalized by Identity.
        FaceTextureComposite* m_output{};
        // Native-drain-only transient cache reused across post-Reset rebinds.
        std::unique_ptr<RebindCache> m_rebindCache;
        bool m_clearRetainedTextures{ false };
        std::mutex m_stateMutex;
        std::atomic<std::uint64_t> m_generation{};
        std::atomic<std::int64_t> m_nextPumpAtNs{};
        std::atomic<bool> m_armed{}, m_hasPendingWork{}, m_pumpRegistered{};
    };

    OverlayRuntime& GetOverlayRuntime();
}
