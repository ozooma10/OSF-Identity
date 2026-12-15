#pragma once

#include "Config/PreparedAssignment.h"

#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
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
        bool Arm(AssignmentMap a_assignments);
        void OnReferenceSet3d(RE::TESObjectREFR* a_ref);
        [[nodiscard]] bool IsArmed() const;

    private:
        enum class BaseStatus
        {
            kDormant,
            kPending,
            kCompositePending,
            kCompositeFinalized,
            kReady,
            kDisabled
        };

        struct PendingLeveledRef
        {
            RE::TESFormID refID{ 0 };
            RE::TESFormID runtimeBaseID{ 0 };
            RE::TESNPC* runtimeNPC{ nullptr };
        };

        struct BaseState
        {
            std::shared_ptr<const Config::PreparedAssignment> assignment;
            RE::TESFormID configuredBaseID{ 0 };
            RE::TESNPC* expectedNPC{ nullptr };
            std::unordered_set<RE::TESFormID> waitingRefs;
            std::vector<PendingLeveledRef> pendingLeveledRefs;
            FaceTextureComposite* composite{ nullptr };
            std::chrono::steady_clock::time_point compositionStarted{};
            bool publicationBarrierArmed{ false };
            BaseStatus status{ BaseStatus::kDormant };
        };

        bool StartPump();
        void PumpPendingBases();
        void TryDispatchNext();

        void RunPrepareOrSubmit(RE::TESFormID a_baseID, RE::TESNPC* a_expectedNPC, std::shared_ptr<const Config::PreparedAssignment> a_assignment);
        void RunPollComposite(RE::TESFormID a_baseID, RE::TESNPC* a_expectedNPC, std::shared_ptr<const Config::PreparedAssignment> a_assignment, FaceTextureComposite* a_composite);
        void RunPollPublicationBarrier(RE::TESFormID a_baseID, RE::TESNPC* a_expectedNPC, std::shared_ptr<const Config::PreparedAssignment> a_assignment, FaceTextureComposite* a_composite);
        void RunApplyPendingLeveled(RE::TESFormID a_baseID, RE::TESNPC* a_expectedNPC, std::shared_ptr<const Config::PreparedAssignment> a_assignment);

        std::vector<RE::TESFormID> ApplyPendingLeveledRefs(
            RE::TESFormID a_configuredBaseID,
            RE::TESNPC* a_configuredNPC,
            const std::shared_ptr<const Config::PreparedAssignment>& a_assignment,
            bool a_enableRuntimeGeneratedFace);
        void FinishAndRefresh(RE::TESFormID a_baseID, RE::TESNPC* a_target, const std::shared_ptr<const Config::PreparedAssignment>& a_assignment);
        void DisableAndRelease(RE::TESFormID a_baseID);
        void UpdatePendingFlagLocked();
        void RefreshWaitingRefs(RE::TESNPC* a_configuredNPC, const std::vector<RE::TESFormID>& a_waitingRefs, const Config::PreparedAssignment& a_assignment);
        [[nodiscard]] static bool HasLoaded3D(RE::Actor* a_actor);

        std::unordered_map<RE::TESFormID, BaseState> m_bases;
        std::unordered_map<RE::TESFormID, RE::TESNPC*> m_handledRuntimeBases;
        RE::TESFormID m_activeBaseID{ 0 };
        bool m_taskInFlight{ false };
        mutable std::mutex m_stateMutex;
        std::atomic<bool> m_armed{ false };
        std::atomic<bool> m_hasPendingWork{ false };
        std::atomic<bool> m_pumpRegistered{ false };
    };

    OverlayRuntime& GetOverlayRuntime();
}
