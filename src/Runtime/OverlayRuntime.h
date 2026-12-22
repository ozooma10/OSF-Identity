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
    struct ServiceSnapshot;
    using AssignmentMap = Config::PreparedAssignmentMap;

    class OverlayRuntime
    {
    public:
        ~OverlayRuntime();
        bool Arm(
            const AssignmentMap& assignments, bool allowEmpty, std::vector<std::uint32_t>& failedBases);
        void OnReferenceSet3d(RE::TESObjectREFR* ref);
        void OnWorldEvent(OverlayPlan::Transition event) noexcept;
        [[nodiscard]] bool IsArmed() const;

        // Suspends compositor/refresh dispatch while a pausing modal menu is open.
        void SetMenuSuspended(bool suspended) noexcept;

        // CharUI Studio native edit session coordination (game drain only).
        [[nodiscard]] bool BeginStudioEdit(std::uint32_t configuredBaseId, std::uint32_t liveCloneBaseId) noexcept;
        [[nodiscard]] bool ApplyStudioChange(
            std::uint64_t world,
            std::uint32_t configuredBaseId,
            std::uint32_t liveCloneBaseId,
            std::shared_ptr<const Config::PreparedAssignment> next,
            bool refreshLiveNow) noexcept;
        void EndStudioEdit(std::uint32_t configuredBaseId, std::uint32_t liveCloneBaseId, bool committed) noexcept;

        [[nodiscard]] std::uint64_t WorldGeneration() const noexcept { return m_worldGeneration.load(); }
        [[nodiscard]] std::expected<bool, AppearanceError> ApplyPreviewAppearanceOnGameThread(
            std::uint64_t world, std::uint32_t id, std::shared_ptr<const Config::PreparedAssignment> next);
        void RequestLiveReconcile(std::uint64_t world, std::expected<AssignmentMap, std::uint32_t> desired);
        [[nodiscard]] bool NeedsReconcile() const;
        [[nodiscard]] bool HasLiveAppearance(std::uint32_t id) const;
        [[nodiscard]] bool IsBaseFailed(std::uint32_t id) const;
        void SnapshotLiveState(ServiceSnapshot& snapshot) const;
        // Must be called on the game thread (e.g. during menu tick/call).
        [[nodiscard]] std::unordered_set<std::uint32_t> SnapshotNearbyConfiguredBases() const;

    private:
        struct RebindCache;
        using Step = OverlayPlan::Step;
        using Result = OverlayPlan::Result;

        [[nodiscard]] std::expected<void, AppearanceError> WriteBase(
            RE::TESNPC& npc, const Config::PreparedAssignment* next);
        void PumpPendingBases();
        void RunLiveReconcile(std::uint64_t world) noexcept;
        void ClearRetiredState(bool textures);
        void RefreshActors(
            std::uint64_t world,
            const AssignmentMap& changes,
            const std::unordered_set<std::uint32_t>& unrestoredClones);
        [[nodiscard]] std::unordered_set<std::uint32_t> RestoreClones(const AssignmentMap& changes);
        void Run(const Step& step) noexcept;
        Result Execute(Step& step, FaceTextureComposite*& output,
            std::shared_ptr<const Config::PreparedAssignment>& prepared, std::uintptr_t& replacement);
        Result ApplyActor(Step& step, RE::TESNPC& target, const Config::PreparedAssignment& assignment);
        bool Current(const Step& step);
        void Drop(const Step& step);
        void UpdatePumpSchedule(OverlayPlan::Clock::time_point now) noexcept;

        // Serialize native writes with menu suspension and world retirement. Release before actor refresh.
        std::mutex m_writeMutex;
        std::atomic<std::uint64_t> m_worldGeneration{};
        // Lock ordering: always acquire m_assignmentsMutex before m_stateMutex when taking both.
        mutable std::shared_mutex m_assignmentsMutex;
        AssignmentMap m_assignments;
        OverlayPlan m_plan;
        // Submitted outputs belong to the renderer for process lifetime.
        // Only this active output may be polled or finalized by Identity.
        FaceTextureComposite* m_output{};
        // Native drain only. Limits warnings while another compositor user blocks submissions.
        OverlayPlan::Clock::time_point m_nextSubmitWarning{};
        // Native-drain-only transient cache reused across post-Reset rebinds.
        std::unique_ptr<RebindCache> m_rebindCache;
        struct CloneVanillaEntry
        {
            std::uint32_t configuredBaseFormID{ 0 };
            VanillaAppearanceSnapshot snapshot;
            bool incomplete{};
        };

        // Vanilla appearance snapshots captured right before Identity's first mutation
        // of each base or dynamically created leveled clone (game-thread / Arm only).
        std::unordered_map<std::uint32_t, VanillaAppearanceSnapshot> m_vanillaSnapshots;
        std::unordered_map<std::uint32_t, CloneVanillaEntry> m_cloneVanillaSnapshots;
        // Present with null means the menu wrote vanilla. Cleared on successful reconciliation or reset.
        AssignmentMap m_previews;
        std::optional<AssignmentMap> m_pendingReconcile;
        bool m_reconcileInFlight{ false };
        bool m_managerSuspended{ false };
        std::uint32_t m_studioSessionDepth{ 0 };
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
