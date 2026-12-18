#pragma once

#include "Config/PreparedAssignment.h"
#include "OverlayPlan.h"
#include "VanillaAppearanceSnapshot.h"

#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Runtime
{
    struct FaceTextureComposite;
    using AssignmentMap = Config::PreparedAssignmentMap;

    class OverlayRuntime
    {
    public:
        ~OverlayRuntime();
        bool Arm(
            AssignmentMap a_assignments,
            bool a_allowEmpty = false,
            std::vector<std::uint32_t>* a_outFailedBases = nullptr);
        void OnReferenceSet3d(RE::TESObjectREFR* a_ref);
        void OnWorldEvent(OverlayPlan::Transition event) noexcept;
        [[nodiscard]] bool IsArmed() const;

        // Suspends compositor/refresh dispatch while a pausing modal menu is open.
        void SetMenuSuspended(bool a_suspended) noexcept;

        // Applies a preset (or restores vanilla when a_assignment is null) onto a base TESNPC
        // on the UI/game thread while the pausing menu is open, so the 3D MenuPaperDoll puppet
        // reflects the chosen look immediately. Live world actors reconcile on menu close.
        bool ApplyPreviewAppearanceOnGameThread(
            std::uint32_t a_baseFormID,
            const std::shared_ptr<const Config::PreparedAssignment>& a_assignment);

        // Queues a coalesced live diff against the currently active assignments on the
        // verified game-thread drain (runs once menu suspension and loading clear).
        void RequestLiveReconcile(AssignmentMap a_desiredAssignments);

        [[nodiscard]] bool HasPreviewTouchedBases() const noexcept;
        [[nodiscard]] std::unordered_set<std::uint32_t> SnapshotPreviewTouchedBases() const;
        [[nodiscard]] std::unordered_map<std::uint32_t, OverlayPlan::Stage> SnapshotStages() const;
        // Must be called on the game thread (e.g. during menu tick/call).
        [[nodiscard]] std::unordered_set<std::uint32_t> SnapshotNearbyConfiguredBases() const;

    private:
        struct RebindCache;
        using Step = OverlayPlan::Step;
        using Result = OverlayPlan::Result;

        [[nodiscard]] std::expected<void, AppearanceError> WriteBase(
            RE::TESNPC& npc, const Config::PreparedAssignment* next);
        void PumpPendingBases();
        void RunLiveReconcile() noexcept;
        void Run(const Step& step) noexcept;
        Result Execute(Step& step, FaceTextureComposite*& output,
            std::shared_ptr<const Config::PreparedAssignment>& prepared, std::uintptr_t& replacement);
        Result ApplyActor(Step& step, RE::TESNPC& target, const Config::PreparedAssignment& assignment);
        bool Current(const Step& step);
        void Drop(const Step& step);
        void UpdatePumpSchedule(OverlayPlan::Clock::time_point a_now) noexcept;

        // Lock ordering: always acquire m_assignmentsMutex before m_stateMutex when taking both.
        mutable std::shared_mutex m_assignmentsMutex;
        AssignmentMap m_assignments;
        OverlayPlan m_plan;
        // Submitted outputs belong to the renderer for process lifetime.
        // Only this active output may be polled or finalized by Identity.
        FaceTextureComposite* m_output{};
        // Native-drain-only transient cache reused across post-Reset rebinds.
        std::unique_ptr<RebindCache> m_rebindCache;
        struct CloneVanillaEntry
        {
            std::uint32_t configuredBaseFormID{ 0 };
            VanillaAppearanceSnapshot snapshot;
        };

        // Vanilla appearance snapshots captured right before Identity's first mutation
        // of each base or dynamically created leveled clone (game-thread / Arm only).
        std::unordered_map<std::uint32_t, VanillaAppearanceSnapshot> m_vanillaSnapshots;
        std::unordered_map<std::uint32_t, CloneVanillaEntry> m_cloneVanillaSnapshots;
        std::unordered_set<std::uint32_t> m_previewTouchedBases;
        std::optional<AssignmentMap> m_pendingReconcile;
        bool m_reconcileInFlight{ false };
        bool m_clearRetainedTextures{ false };
        bool m_clearVanillaSnapshots{ false };
        bool m_clearCloneSnapshots{ false };
        mutable std::mutex m_stateMutex;
        std::atomic<std::uint64_t> m_generation{};
        std::atomic<std::int64_t> m_nextPumpAtNs{};
        std::atomic<bool> m_armed{}, m_hasPendingWork{};
    };

    OverlayRuntime& GetOverlayRuntime();
}
