#include "OverlayRuntime.h"

#include "FaceTextureCompositor.h"
#include "FaceSaveGuard.h"
#include "NPCPresetApplicator.h"
#include "RuntimeSafety.h"

#include <Util/NativeMainThreadQueue.h>

#include <algorithm>

namespace Runtime
{
    namespace
    {
        constexpr auto kCompositionTimeout = std::chrono::seconds(30);

        RE::TESBoundObject* GetConfiguredLeveledBase(RE::TESObjectREFR* a_ref)
        {
            if (!a_ref || !a_ref->extraDataList) {
                return nullptr;
            }

            using func_t = RE::TESBoundObject* (*)(RE::ExtraDataList*);
            static REL::Relocation<func_t> func{ REL::ID(44957) };
            return func(a_ref->extraDataList.get());
        }
    }

    OverlayRuntime& GetOverlayRuntime()
    {
        static OverlayRuntime instance;
        return instance;
    }

    bool OverlayRuntime::Arm(AssignmentMap a_assignments)
    {
        if (a_assignments.empty()) {
            REX::WARN("[OverlayRuntime] Arm() called with empty assignments; runtime remains disabled");
            return false;
        }
        if (!IsRuntimeOperational()) {
            REX::WARN("[OverlayRuntime] Arm() called after runtime was disabled");
            return false;
        }
        if (m_armed.load(std::memory_order_acquire)) {
            REX::WARN("[OverlayRuntime] Arm() called while already armed; ignoring duplicate call");
            return false;
        }
        if (!StartPump()) {
            REX::WARN("[OverlayRuntime] task pump could not be started; runtime remains disabled");
            return false;
        }

        std::unordered_map<RE::TESFormID, BaseState> bases;
        bases.reserve(a_assignments.size());

        std::size_t readyCount = 0;
        std::size_t avmPendingCount = 0;
        std::size_t failedCount = 0;

        for (auto& [baseID, assignment] : a_assignments) {
            if (!assignment) {
                continue;
            }

            auto* target = RE::TESForm::LookupByID<RE::TESNPC>(baseID);
            if (!target) {
                REX::WARN("[OverlayRuntime] configured base=0x{:08X} did not resolve at startup; skipped", baseID);
                ++failedCount;
                continue;
            }

            const bool needsComposite = !assignment->dependencies.avmLayers.empty();
            if (!ApplyPresetToNPC(target, assignment->preset, assignment->dependencies, false, !needsComposite, nullptr)) {
                REX::WARN("[OverlayRuntime] failed to apply preset at startup for base=0x{:08X} pack='{}'; skipped", baseID, assignment->packID);
                ++failedCount;
                continue;
            }

            bases.emplace(baseID, BaseState{
                .assignment = assignment,
                .configuredBaseID = baseID,
                .expectedNPC = target,
                .status = needsComposite ? BaseStatus::kDormant : BaseStatus::kReady
            });

            if (needsComposite) {
                ++avmPendingCount;
            } else {
                ++readyCount;
            }
        }

        if (bases.empty()) {
            REX::WARN("[OverlayRuntime] no presets applied cleanly at startup (failed={})", failedCount);
            return false;
        }

        {
            const std::scoped_lock lock{ m_stateMutex };
            if (m_armed.load(std::memory_order_relaxed)) {
                return false;
            }
            m_bases = std::move(bases);
            m_handledRuntimeBases.clear();
            m_armed.store(true, std::memory_order_release);
        }

        REX::INFO("[OverlayRuntime] startup apply complete: ready={} awaitingAVM={} failed={}", readyCount, avmPendingCount, failedCount);
        return true;
    }

    bool OverlayRuntime::IsArmed() const
    {
        return m_armed.load(std::memory_order_acquire) && IsRuntimeOperational();
    }

    void OverlayRuntime::OnReferenceSet3d(RE::TESObjectREFR* a_ref)
    {
        if (!IsArmed()) {
            return;
        }

        auto* actor = a_ref ? a_ref->As<RE::Actor>() : nullptr;
        auto* base = actor ? actor->GetNPC() : nullptr;
        if (!base) {
            return;
        }

        const auto baseID = base->GetFormID();
        const auto refID = actor->GetFormID();
        const bool isCreated = base->IsCreated();
        RE::TESFormID configuredBaseID = baseID;
        if (isCreated) {
            auto* configuredBase = GetConfiguredLeveledBase(actor);
            configuredBaseID = configuredBase ? configuredBase->GetFormID() : RE::TESFormID{ 0 };
            if (configuredBaseID == 0 || configuredBaseID == baseID) {
                return;
            }
        }

        bool inheritedAssignment = false;
        bool shouldDispatch = false;
        {
            const std::scoped_lock lock{ m_stateMutex };
            const auto found = m_bases.find(configuredBaseID);
            if (found == m_bases.end() || found->second.status == BaseStatus::kDisabled) {
                return;
            }

            auto& state = found->second;
            if (isCreated) {
                const auto handled = m_handledRuntimeBases.find(baseID);
                const bool runtimeBaseHandled = handled != m_handledRuntimeBases.end() && handled->second == base;
                if (runtimeBaseHandled && state.status == BaseStatus::kReady) {
                    return;
                }

                if (!runtimeBaseHandled) {
                    const bool alreadyQueued = std::ranges::any_of(state.pendingLeveledRefs, [&](const PendingLeveledRef& a_entry) {
                        return a_entry.refID == refID && a_entry.runtimeBaseID == baseID && a_entry.runtimeNPC == base;
                    });
                    if (!alreadyQueued) {
                        state.pendingLeveledRefs.push_back(PendingLeveledRef{
                            .refID = refID,
                            .runtimeBaseID = baseID,
                            .runtimeNPC = base
                        });
                        inheritedAssignment = true;
                    }
                }

                if (state.status != BaseStatus::kReady) {
                    state.waitingRefs.insert(refID);
                    if (state.status == BaseStatus::kDormant) {
                        state.status = BaseStatus::kPending;
                    }
                }

                UpdatePendingFlagLocked();
                shouldDispatch = !m_taskInFlight && (m_activeBaseID == 0 || m_activeBaseID == configuredBaseID);
            } else {
                if (state.status == BaseStatus::kReady) {
                    return;
                }
                state.waitingRefs.insert(refID);
                if (state.status == BaseStatus::kDormant) {
                    state.status = BaseStatus::kPending;
                }
                UpdatePendingFlagLocked();
                shouldDispatch = !m_taskInFlight && (m_activeBaseID == 0 || m_activeBaseID == configuredBaseID);
            }
        }

        if (inheritedAssignment) {
            REX::DEBUG("[OverlayRuntime] leveled actor inherited preset: ref=0x{:08X} configuredBase=0x{:08X} runtimeBase=0x{:08X}",
                refID, configuredBaseID, baseID);
        }
        if (shouldDispatch) {
            TryDispatchNext();
        }
    }

    bool OverlayRuntime::StartPump()
    {
        bool expected = false;
        if (!m_pumpRegistered.compare_exchange_strong(expected, true)) {
            return true;
        }

        auto* taskInterface = SFSE::GetTaskInterface();
        if (!taskInterface) {
            m_pumpRegistered.store(false);
            REX::ERROR("[OverlayRuntime] SFSE task interface unavailable");
            return false;
        }

        taskInterface->AddPermanentTask([this] {
            PumpPendingBases();
        });
        return true;
    }

    void OverlayRuntime::PumpPendingBases()
    {
        if (!m_hasPendingWork.load(std::memory_order_acquire) || !IsArmed() || !Util::NativeMainThreadQueue::IsAvailable()) {
            return;
        }
        TryDispatchNext();
    }

    void OverlayRuntime::TryDispatchNext()
    {
        RE::TESFormID baseID = 0;
        RE::TESNPC* expectedNPC = nullptr;
        std::shared_ptr<const Config::PreparedAssignment> assignment;
        FaceTextureComposite* composite = nullptr;
        BaseStatus status = BaseStatus::kDormant;
        bool leveledReadyOnly = false;

        {
            const std::scoped_lock lock{ m_stateMutex };
            if (m_taskInFlight || !IsArmed() || FaceSaveInProgress()) {
                return;
            }

            if (m_activeBaseID == 0) {
                for (const auto& [candidateID, candidate] : m_bases) {
                    if (candidate.status == BaseStatus::kReady && !candidate.pendingLeveledRefs.empty()) {
                        m_taskInFlight = true;
                        baseID = candidateID;
                        expectedNPC = candidate.expectedNPC;
                        assignment = candidate.assignment;
                        status = BaseStatus::kReady;
                        leveledReadyOnly = true;
                        break;
                    }
                }
            }

            if (!leveledReadyOnly) {
                if (m_activeBaseID == 0) {
                    for (const auto& [candidateID, candidate] : m_bases) {
                        if (candidate.status == BaseStatus::kPending) {
                            m_activeBaseID = candidateID;
                            break;
                        }
                    }
                }

                if (m_activeBaseID == 0) {
                    UpdatePendingFlagLocked();
                    return;
                }

                const auto found = m_bases.find(m_activeBaseID);
                if (found == m_bases.end()) {
                    m_activeBaseID = 0;
                    UpdatePendingFlagLocked();
                    return;
                }

                auto& state = found->second;
                if (state.status != BaseStatus::kPending &&
                    state.status != BaseStatus::kCompositePending &&
                    state.status != BaseStatus::kCompositeFinalized) {
                    m_activeBaseID = 0;
                    UpdatePendingFlagLocked();
                    return;
                }

                m_taskInFlight = true;
                baseID = m_activeBaseID;
                expectedNPC = state.expectedNPC;
                assignment = state.assignment;
                composite = state.composite;
                status = state.status;
            }
        }

        const auto onDrop = [this, baseID] {
            const std::scoped_lock lock{ m_stateMutex };
            m_taskInFlight = false;
            UpdatePendingFlagLocked();
            REX::WARN("[OverlayRuntime] native queue dropped task for base=0x{:08X}; retained for retry", baseID);
        };

        const auto result = Util::NativeMainThreadQueue::Post(
            [this, baseID, expectedNPC, assignment = std::move(assignment), composite, status, leveledReadyOnly]() mutable {
                try {
                    if (FaceSaveInProgress()) {
                        const std::scoped_lock lock{ m_stateMutex };
                        m_taskInFlight = false;
                        UpdatePendingFlagLocked();
                        return;
                    }
                    if (leveledReadyOnly) {
                        RunApplyPendingLeveled(baseID, expectedNPC, std::move(assignment));
                        return;
                    }
                    switch (status) {
                    case BaseStatus::kPending:
                        RunPrepareOrSubmit(baseID, expectedNPC, std::move(assignment));
                        break;
                    case BaseStatus::kCompositePending:
                        RunPollComposite(baseID, expectedNPC, std::move(assignment), composite);
                        break;
                    case BaseStatus::kCompositeFinalized:
                        RunPollPublicationBarrier(baseID, expectedNPC, std::move(assignment), composite);
                        break;
                    default:
                        {
                            const std::scoped_lock lock{ m_stateMutex };
                            m_taskInFlight = false;
                            UpdatePendingFlagLocked();
                        }
                        break;
                    }
                } catch (const std::exception& error) {
                    REX::ERROR("[OverlayRuntime] task for base=0x{:08X} threw: {}", baseID, error.what());
                    DisableAndRelease(baseID);
                } catch (...) {
                    REX::ERROR("[OverlayRuntime] task for base=0x{:08X} threw an unknown exception", baseID);
                    DisableAndRelease(baseID);
                }
            },
            "OverlayRuntime.Step",
            onDrop);

        if (result == Util::NativeMainThreadQueue::PostResult::kUnavailable) {
            const std::scoped_lock lock{ m_stateMutex };
            m_taskInFlight = false;
            UpdatePendingFlagLocked();
        }
    }

    std::vector<RE::TESFormID> OverlayRuntime::ApplyPendingLeveledRefs(
        const RE::TESFormID a_configuredBaseID,
        RE::TESNPC* a_configuredNPC,
        const std::shared_ptr<const Config::PreparedAssignment>& a_assignment,
        const bool a_enableRuntimeGeneratedFace)
    {
        std::vector<PendingLeveledRef> pending;
        {
            const std::scoped_lock lock{ m_stateMutex };
            if (const auto found = m_bases.find(a_configuredBaseID); found != m_bases.end()) {
                pending.swap(found->second.pendingLeveledRefs);
            }
        }

        std::vector<RE::TESFormID> appliedRefs;
        if (!a_configuredNPC || !a_assignment || pending.empty()) {
            return appliedRefs;
        }

        appliedRefs.reserve(pending.size());
        for (const auto& entry : pending) {
            auto* runtimeNPC = RE::TESForm::LookupByID<RE::TESNPC>(entry.runtimeBaseID);
            if (!runtimeNPC || runtimeNPC != entry.runtimeNPC) {
                REX::DEBUG("[OverlayRuntime] leveled runtime base=0x{:08X} no longer matches expected pointer; skipped", entry.runtimeBaseID);
                continue;
            }

            bool alreadyHandled = false;
            {
                const std::scoped_lock lock{ m_stateMutex };
                const auto existing = m_handledRuntimeBases.find(entry.runtimeBaseID);
                alreadyHandled = existing != m_handledRuntimeBases.end() && existing->second == runtimeNPC;
            }

            if (!alreadyHandled) {
                const bool applied = ApplyPresetToNPC(runtimeNPC, a_assignment->preset, a_assignment->dependencies, true, a_enableRuntimeGeneratedFace, a_configuredNPC);
                {
                    const std::scoped_lock lock{ m_stateMutex };
                    m_handledRuntimeBases[entry.runtimeBaseID] = runtimeNPC;
                }
                if (!applied) {
                    REX::WARN("[OverlayRuntime] failed to apply preset to leveled runtime base=0x{:08X} (configuredBase=0x{:08X})",
                        entry.runtimeBaseID, a_configuredBaseID);
                    continue;
                }
            } else if (a_enableRuntimeGeneratedFace) {
                EnableRuntimeGeneratedFace(runtimeNPC);
            }

            appliedRefs.push_back(entry.refID);
        }
        return appliedRefs;
    }

    void OverlayRuntime::RunApplyPendingLeveled(
        const RE::TESFormID a_baseID,
        RE::TESNPC* a_expectedNPC,
        std::shared_ptr<const Config::PreparedAssignment> a_assignment)
    {
        if (!IsRuntimeOperational() || !a_assignment) {
            const std::scoped_lock lock{ m_stateMutex };
            m_taskInFlight = false;
            UpdatePendingFlagLocked();
            return;
        }

        auto* configuredNPC = RE::TESForm::LookupByID<RE::TESNPC>(a_baseID);
        if (!configuredNPC || configuredNPC != a_expectedNPC) {
            DisableAndRelease(a_baseID);
            return;
        }

        const auto appliedRefs = ApplyPendingLeveledRefs(a_baseID, configuredNPC, a_assignment, true);

        {
            const std::scoped_lock lock{ m_stateMutex };
            m_taskInFlight = false;
            UpdatePendingFlagLocked();
        }

        if (!appliedRefs.empty()) {
            RefreshWaitingRefs(configuredNPC, appliedRefs, *a_assignment);
        }
    }

    void OverlayRuntime::RunPrepareOrSubmit(
        const RE::TESFormID a_baseID,
        RE::TESNPC* a_expectedNPC,
        std::shared_ptr<const Config::PreparedAssignment> a_assignment)
    {
        if (!IsRuntimeOperational() || !a_assignment) {
            DisableAndRelease(a_baseID);
            return;
        }

        auto* target = RE::TESForm::LookupByID<RE::TESNPC>(a_baseID);
        if (!target || target != a_expectedNPC) {
            REX::DEBUG("[OverlayRuntime] base=0x{:08X} no longer matches expected NPC pointer; dropping pending work", a_baseID);
            DisableAndRelease(a_baseID);
            return;
        }

        static_cast<void>(ApplyPendingLeveledRefs(a_baseID, target, a_assignment, false));

        if (NeedsFaceTextureComposite(target)) {
            auto* composite = CreateFaceTextureComposite();
            if (!composite) {
                DisableAndRelease(a_baseID);
                return;
            }
            if (!StartFaceTextureComposite(composite, target)) {
                DestroyUnstartedFaceTextureComposite(composite);
                REX::WARN("[OverlayRuntime] face-texture composite submission failed for base=0x{:08X}; disabling base", a_baseID);
                DisableAndRelease(a_baseID);
                return;
            }

            {
                const std::scoped_lock lock{ m_stateMutex };
                if (const auto found = m_bases.find(a_baseID); found != m_bases.end()) {
                    found->second.composite = composite;
                    found->second.compositionStarted = std::chrono::steady_clock::now();
                    found->second.publicationBarrierArmed = false;
                    found->second.status = BaseStatus::kCompositePending;
                }
                m_taskInFlight = false;
                UpdatePendingFlagLocked();
            }
            REX::DEBUG("[OverlayRuntime] face-texture composition started for base=0x{:08X} pack='{}'", a_baseID, a_assignment->packID);
            return;
        }

        FinishAndRefresh(a_baseID, target, a_assignment);
    }

    void OverlayRuntime::RunPollComposite(
        const RE::TESFormID a_baseID,
        RE::TESNPC* a_expectedNPC,
        std::shared_ptr<const Config::PreparedAssignment> a_assignment,
        FaceTextureComposite* a_composite)
    {
        if (!IsRuntimeOperational() || !a_composite) {
            DisableAndRelease(a_baseID);
            return;
        }

        std::chrono::steady_clock::time_point started;
        {
            const std::scoped_lock lock{ m_stateMutex };
            const auto found = m_bases.find(a_baseID);
            if (found == m_bases.end()) {
                m_activeBaseID = 0;
                m_taskInFlight = false;
                UpdatePendingFlagLocked();
                return;
            }
            started = found->second.compositionStarted;
        }

        if (std::chrono::steady_clock::now() - started > kCompositionTimeout) {
            REX::CRITICAL("[OverlayRuntime] face-texture composition timed out for base=0x{:08X}; disabling runtime", a_baseID);
            KillRuntime("face-texture composition did not complete within 30 seconds");
            DisableAndRelease(a_baseID);
            return;
        }

        if (!IsFaceTextureCompositeReady(a_composite)) {
            const std::scoped_lock lock{ m_stateMutex };
            m_taskInFlight = false;
            UpdatePendingFlagLocked();
            return;
        }

        if (!FinalizeFaceTextureComposite(a_composite)) {
            REX::CRITICAL("[OverlayRuntime] face-texture finalization failed for base=0x{:08X}; disabling runtime", a_baseID);
            KillRuntime("face-texture composite finalization failed");
            DisableAndRelease(a_baseID);
            return;
        }

        {
            const std::scoped_lock lock{ m_stateMutex };
            if (const auto found = m_bases.find(a_baseID); found != m_bases.end()) {
                found->second.status = BaseStatus::kCompositeFinalized;
                found->second.publicationBarrierArmed = false;
            }
            m_taskInFlight = false;
            UpdatePendingFlagLocked();
        }
        REX::DEBUG("[OverlayRuntime] face-texture composition finalized for base=0x{:08X} pack='{}'; waiting for publication barrier",
            a_baseID, a_assignment ? a_assignment->packID : "");
        static_cast<void>(a_expectedNPC);
    }

    void OverlayRuntime::RunPollPublicationBarrier(
        const RE::TESFormID a_baseID,
        RE::TESNPC* a_expectedNPC,
        std::shared_ptr<const Config::PreparedAssignment> a_assignment,
        FaceTextureComposite* a_composite)
    {
        if (!IsRuntimeOperational() || !a_composite) {
            DisableAndRelease(a_baseID);
            return;
        }

        bool armBarrier = false;
        std::chrono::steady_clock::time_point started;
        {
            const std::scoped_lock lock{ m_stateMutex };
            const auto found = m_bases.find(a_baseID);
            if (found == m_bases.end()) {
                m_activeBaseID = 0;
                m_taskInFlight = false;
                UpdatePendingFlagLocked();
                return;
            }
            started = found->second.compositionStarted;
            if (std::chrono::steady_clock::now() - started <= kCompositionTimeout && !found->second.publicationBarrierArmed) {
                found->second.publicationBarrierArmed = true;
                armBarrier = true;
                m_taskInFlight = false;
                UpdatePendingFlagLocked();
            }
        }

        if (armBarrier) {
            return;
        }

        if (std::chrono::steady_clock::now() - started > kCompositionTimeout) {
            REX::CRITICAL("[OverlayRuntime] face-texture publication barrier timed out for base=0x{:08X}; disabling runtime", a_baseID);
            KillRuntime("face-texture publication barrier did not clear within 30 seconds");
            DisableAndRelease(a_baseID);
            return;
        }

        if (!IsFaceTexturePublicationIdle()) {
            const std::scoped_lock lock{ m_stateMutex };
            m_taskInFlight = false;
            UpdatePendingFlagLocked();
            return;
        }

        auto* target = RE::TESForm::LookupByID<RE::TESNPC>(a_baseID);
        if (!target || target != a_expectedNPC) {
            REX::DEBUG("[OverlayRuntime] publication barrier cleared after base=0x{:08X} changed; skipping refresh", a_baseID);
            DisableAndRelease(a_baseID);
            return;
        }

        const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
        REX::DEBUG("[OverlayRuntime] face-texture publication barrier cleared for base=0x{:08X} pack='{}' in {} ms",
            a_baseID, a_assignment ? a_assignment->packID : "", elapsedMs);
        FinishAndRefresh(a_baseID, target, a_assignment);
    }

    void OverlayRuntime::FinishAndRefresh(
        const RE::TESFormID a_baseID,
        RE::TESNPC* a_target,
        const std::shared_ptr<const Config::PreparedAssignment>& a_assignment)
    {
        if (a_target) {
            EnableRuntimeGeneratedFace(a_target);
        }

        const auto lateLeveledRefs = ApplyPendingLeveledRefs(a_baseID, a_target, a_assignment, true);

        std::vector<RE::TESFormID> waitingRefs;
        {
            const std::scoped_lock lock{ m_stateMutex };
            if (const auto found = m_bases.find(a_baseID); found != m_bases.end()) {
                for (const auto refID : lateLeveledRefs) {
                    found->second.waitingRefs.insert(refID);
                }
                waitingRefs.assign(found->second.waitingRefs.begin(), found->second.waitingRefs.end());
                found->second.waitingRefs.clear();
                found->second.status = BaseStatus::kReady;
            }
            m_activeBaseID = 0;
            m_taskInFlight = false;
            UpdatePendingFlagLocked();
        }

        if (a_target && a_assignment) {
            RefreshWaitingRefs(a_target, waitingRefs, *a_assignment);
        }
    }

    void OverlayRuntime::DisableAndRelease(const RE::TESFormID a_baseID)
    {
        const std::scoped_lock lock{ m_stateMutex };
        if (const auto found = m_bases.find(a_baseID); found != m_bases.end()) {
            found->second.waitingRefs.clear();
            found->second.pendingLeveledRefs.clear();
            found->second.status = BaseStatus::kDisabled;
        }
        if (m_activeBaseID == a_baseID) {
            m_activeBaseID = 0;
        }
        m_taskInFlight = false;
        UpdatePendingFlagLocked();
    }

    void OverlayRuntime::UpdatePendingFlagLocked()
    {
        bool hasWork = false;
        if (m_activeBaseID != 0) {
            const auto found = m_bases.find(m_activeBaseID);
            if (found != m_bases.end()) {
                const auto status = found->second.status;
                hasWork = status == BaseStatus::kPending ||
                          status == BaseStatus::kCompositePending ||
                          status == BaseStatus::kCompositeFinalized;
            }
        }
        if (!hasWork) {
            for (const auto& [baseID, state] : m_bases) {
                static_cast<void>(baseID);
                if (state.status == BaseStatus::kPending ||
                    (state.status == BaseStatus::kReady && !state.pendingLeveledRefs.empty())) {
                    hasWork = true;
                    break;
                }
            }
        }
        m_hasPendingWork.store(hasWork, std::memory_order_release);
    }

    void OverlayRuntime::RefreshWaitingRefs(
        RE::TESNPC* a_configuredNPC,
        const std::vector<RE::TESFormID>& a_waitingRefs,
        const Config::PreparedAssignment& a_assignment)
    {
        for (const auto refID : a_waitingRefs) {
            if (!IsRuntimeOperational()) {
                break;
            }
            auto* actor = RE::TESForm::LookupByID<RE::Actor>(refID);
            auto* actorBase = actor ? actor->GetNPC() : nullptr;
            const bool matchesBase = actorBase && (actorBase == a_configuredNPC || actorBase->faceNPC == a_configuredNPC);
            if (!actor || !matchesBase || !HasLoaded3D(actor)) {
                REX::DEBUG("[OverlayRuntime] waiting ref=0x{:08X} for configuredBase=0x{:08X} is no longer loaded; refresh skipped",
                    refID, a_configuredNPC->GetFormID());
                continue;
            }

            EnableRuntimeGeneratedFace(actorBase);

            const auto beforeFormChangeFlags = actorBase->formChangeFlags;
            const auto beforeChangeFlags = actorBase->changeFlags;
            try {
                actor->RefreshAppearance(false, 0x28, false);
                REX::DEBUG("[OverlayRuntime] refreshed actor ref=0x{:08X} base=0x{:08X} pack='{}' formChangeFlags=0x{:02X}->0x{:02X} changeFlags=0x{:08X}->0x{:08X}",
                    refID,
                    actorBase->GetFormID(),
                    a_assignment.packID,
                    beforeFormChangeFlags,
                    actorBase->formChangeFlags,
                    static_cast<std::uint32_t>(beforeChangeFlags),
                    static_cast<std::uint32_t>(actorBase->changeFlags));
            } catch (const std::exception& error) {
                REX::ERROR("[OverlayRuntime] RefreshAppearance for base=0x{:08X} ref=0x{:08X} threw: {}",
                    actorBase->GetFormID(), refID, error.what());
            } catch (...) {
                REX::ERROR("[OverlayRuntime] RefreshAppearance for base=0x{:08X} ref=0x{:08X} threw an unknown exception",
                    actorBase->GetFormID(), refID);
            }
        }
    }

    bool OverlayRuntime::HasLoaded3D(RE::Actor* a_actor)
    {
        if (!a_actor) {
            return false;
        }
        const auto loaded = a_actor->loadedData.LockRead();
        return *loaded && (*loaded)->data3D;
    }
}
