#include "OverlayRuntime.h"
#include "Config/PackScanner.h"
#include "Config/PluginLookup.h"
#include "Util/Log.h"
#include "Util/Performance.h"

#include "FaceTextureCompositor.h"
#include "FaceSaveGuard.h"
#include "GeneratedFaceFlags.h"
#include "NPCPresetApplicator.h"
#include "RuntimeSafety.h"

#include <Util/NativeMainThreadQueue.h>

namespace Runtime
{
    namespace
    {
        std::uintptr_t Token(const void* object) noexcept { return reinterpret_cast<std::uintptr_t>(object); }

        RE::TESNPC* BaseOf(RE::Actor* actor)
        {
            if (!actor) return nullptr;
            const auto object = actor->GetBaseObject();
            return object ? object->As<RE::TESNPC>() : nullptr;
        }

        bool HasLoaded3D(RE::Actor& actor)
        {
            auto data = actor.loadedData.LockRead();
            return *data && (*data)->data3D;
        }

#ifdef OSF_IDENTITY_RECOVERY
        bool HoldCloneForCellExit(const OverlayPlan::Step& step)
        {
            static std::uint32_t initialCell{};
            static bool released{};
            if (released) return false;
            auto* player = RE::PlayerCharacter::GetSingleton();
            auto* cell = player ? player->parentCell : nullptr;
            if (!initialCell && cell) {
                initialCell = cell->GetFormID();
                REX::INFO("[Recovery] holding clone publication cell=0x{:08X}", initialCell);
            }
            if ((cell && cell->IsAttached() && cell->GetFormID() != initialCell) ||
                step.Expired(OverlayPlan::Clock::now())) {
                released = true;
                REX::INFO("[Recovery] released clone publication cell=0x{:08X}", cell ? cell->GetFormID() : 0);
            }
            return !released;
        }
#endif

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

    struct OverlayRuntime::RebindCache
    {
        Config::PluginLookupCache plugins;
        Config::ResolverContext context;

        explicit RebindCache(const RE::TESDataHandler* a_handler)
            : plugins(a_handler), context{ &plugins } {}
    };

    OverlayRuntime::~OverlayRuntime() = default;

    OverlayRuntime& GetOverlayRuntime()
    {
        static OverlayRuntime instance;
        return instance;
    }

    bool OverlayRuntime::Arm(AssignmentMap a_assignments)
    {
        IDENTITY_SCOPE("startup.arm", 0);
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

        AssignmentMap bases;
        OverlayPlan plan;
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
            const auto result = IDENTITY_TIME("apply.template", baseID,
                ApplyPresetToNPC(target, *assignment->preset, assignment->dependencies, false, !needsComposite, nullptr));
            if (result != Application::Applied) {
                REX::WARN("[OverlayRuntime] failed to apply preset at startup for base=0x{:08X} pack='{}'; skipped", baseID, assignment->packID);
                ++failedCount;
                continue;
            }

            bases.emplace(baseID, assignment);
            plan.Add(baseID, Token(target), assignment->dependencies.avmLayers.size());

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
            m_assignments = std::move(bases);
            m_plan = std::move(plan);
            m_armed.store(true, std::memory_order_release);
        }

        REX::INFO("[OverlayRuntime] startup apply complete: ready={} awaitingAVM={} failed={}", readyCount, avmPendingCount, failedCount);
        return true;
    }

    bool OverlayRuntime::IsArmed() const
    {
        return m_armed.load(std::memory_order_acquire) && IsRuntimeOperational();
    }

    void OverlayRuntime::UpdatePumpSchedule(const OverlayPlan::Clock::time_point a_now) noexcept
    {
        const bool dispatchable = IDENTITY_TIME("queue.pending", 0, m_plan.Dispatchable());
        if (!dispatchable) {
            m_nextPumpAtNs.store(0, std::memory_order_release);
            m_hasPendingWork.store(false, std::memory_order_release);
            return;
        }
        const auto nextAt = m_plan.NextDispatchTime(a_now);
        m_nextPumpAtNs.store(
            nextAt == OverlayPlan::Clock::time_point{} ? 0 : nextAt.time_since_epoch().count(),
            std::memory_order_release);
        m_hasPendingWork.store(true, std::memory_order_release);
    }

    void OverlayRuntime::OnWorldEvent(OverlayPlan::Transition event) noexcept
    {
        IDENTITY_SCOPE("world.transition", static_cast<std::uint32_t>(event));
        try {
            const std::scoped_lock lock{ m_stateMutex };
            if (m_plan.TransitionWorld(event)) {
                // Renderer references may outlive this world. Never destroy,
                // finalize or publish a detached carrier from its old callback.
                m_output = nullptr;
                ForgetGeneratedFaces();
                if (event == OverlayPlan::Transition::Reset) {
                    // Release retained GPU face textures on the next native drain
                    // because GameResetEvent can arrive off-thread.
                    m_clearRetainedTextures = true;
                }
            }
            m_generation.store(m_plan.Generation(), std::memory_order_release);
#ifdef OSF_IDENTITY_PROFILE
            IdentityPerf::SetGeneration(static_cast<std::uint32_t>(m_plan.Generation()));
#endif
            UpdatePumpSchedule(OverlayPlan::Clock::now());
#ifndef NDEBUG
            using T = OverlayPlan::Transition;
            IDENTITY_DEBUG("[OverlayRuntime] world {} generation={} suspended={}",
                event == T::BeginLoad ? "loading" : event == T::Reset ? "reset" : event == T::Loaded ? "loaded" : "refused",
                m_plan.Generation(), m_plan.Loading());
#endif
        } catch (...) {
            KillRuntime("world transition failed");
        }
    }

    void OverlayRuntime::OnReferenceSet3d(RE::TESObjectREFR* a_ref)
    {
        IDENTITY_SCOPE("event.set3d", 0);
        if (!IsArmed()) return;
        const auto generation = m_generation.load(std::memory_order_acquire);
        auto* actor = a_ref ? a_ref->As<RE::Actor>() : nullptr;
        auto* base = BaseOf(actor);
        if (!base) return;
        const bool created = base->IsCreated();
        auto* configured = created ? GetConfiguredLeveledBase(actor) : base;
        if (!configured || (created && configured == base)) return;
        const OverlayPlan::Binding binding{ actor->GetFormID(), base->GetFormID(), configured->GetFormID(),
            Token(actor), Token(base) };
        // Keys/buckets of m_assignments are immutable after Arm() (reset only replaces
        // mapped shared_ptr values under m_stateMutex), so checking membership lock-free
        // avoids mutex contention on unrelated 3D events.
        if (!m_assignments.contains(binding.configured)) return;

        // Posting from a drain owner can run inline. Only the independent
        // worker pump may dispatch. Never refresh in the 3D event itself.
        const std::scoped_lock lock{ m_stateMutex };
        if (generation != m_plan.Generation() || !IDENTITY_TIME("event.observe", binding.configured, m_plan.Observe(binding, true))) return;
        UpdatePumpSchedule(OverlayPlan::Clock::now());
        if (created) {
            IDENTITY_DEBUG("[OverlayRuntime] leveled actor inherited preset: ref=0x{:08X} configuredBase=0x{:08X} runtimeBase=0x{:08X}",
                binding.ref, binding.configured, binding.base);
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
            try {
                PumpPendingBases();
            } catch (...) {
                REX::ERROR("[OverlayRuntime] failed to dispatch appearance work");
            }
        });
        return true;
    }

    void OverlayRuntime::PumpPendingBases()
    {
        if (!m_hasPendingWork.load(std::memory_order_acquire) || !IsArmed() || FaceSaveInProgress()) return;
        const auto nextAt = m_nextPumpAtNs.load(std::memory_order_acquire);
        const auto now = OverlayPlan::Clock::now();
        if (nextAt && now.time_since_epoch().count() < nextAt) return;
        IDENTITY_SCOPE("queue.pump", 0);
        const auto queue = Util::NativeMainThreadQueue::SnapshotState();
        if (!queue.queueEnabled || queue.insideDrain) return;

        std::optional<Step> work;
        {
            const std::scoped_lock lock{ m_stateMutex };
            work = IDENTITY_TIME("queue.take", 0, m_plan.TakeReady(now));
            if (work) {
                // No pump work while a dispatch owns the plan. Drop, completion
                // and world transitions restore the flag under this same mutex.
                m_nextPumpAtNs.store(0, std::memory_order_release);
                m_hasPendingWork.store(false, std::memory_order_release);
            } else {
                UpdatePumpSchedule(now);
            }
        }
        if (!work) return;
        const auto step = *work;
        try {
            const auto result = Util::NativeMainThreadQueue::Post([this, step
#ifdef OSF_IDENTITY_PROFILE
                , posted = IdentityPerf::Now()
#endif
            ] {
#ifdef OSF_IDENTITY_PROFILE
                IdentityPerf::QueueWait(posted, step.id, step.serial);
#endif
                Run(step);
            },
                "OverlayRuntime.Step", [this, step] { Drop(step); });
            if (result == Util::NativeMainThreadQueue::PostResult::kUnavailable) Drop(step);
        } catch (...) {
            Drop(step);
            throw;
        }
    }

    void OverlayRuntime::Drop(const Step& step)
    {
        IDENTITY_SCOPE("queue.drop", step.id);
        const std::scoped_lock lock{ m_stateMutex };
        m_plan.Drop(step);
        UpdatePumpSchedule(OverlayPlan::Clock::now());
    }

    bool OverlayRuntime::Current(const Step& step)
    {
        const std::scoped_lock lock{ m_stateMutex };
        return m_plan.Current(step) && IsArmed() && !FaceSaveInProgress();
    }

    void OverlayRuntime::Run(const Step& first) noexcept
    {
        auto step = first;
        try {
#ifdef OSF_IDENTITY_PROFILE
            IdentityPerf::Scope task{ "queue.run", first.id, first.serial };
#endif
            const auto started = OverlayPlan::Clock::now();
            for (unsigned completed = 1; ; ++completed) {
                FaceTextureComposite* output{};
                std::shared_ptr<const Config::PreparedAssignment> assignment;
                bool clearTextures = false;
                {
                    const std::scoped_lock lock{ m_stateMutex };
                    if (!m_plan.Current(step)) return;
                    if (FaceSaveInProgress() || !IsArmed() ||
                        !Util::NativeMainThreadQueue::SnapshotState().insideDrain) {
                        m_plan.Drop(step);
                        UpdatePumpSchedule(OverlayPlan::Clock::now());
                        return;
                    }
                    clearTextures = std::exchange(m_clearRetainedTextures, false);
                    output = m_output;
                    assignment = m_assignments.at(step.id);
                }

                if (clearTextures) {
                    m_rebindCache.reset();
                    ReleaseAllRetainedFaceTextures();
                }

                std::uintptr_t replacement{};
                const auto result = Execute(step, output, assignment, replacement);
                const auto now = OverlayPlan::Clock::now();
                bool releaseRebindCache = false;
                std::optional<Step> next;
                {
                    const std::scoped_lock lock{ m_stateMutex };
                    if (!IDENTITY_TIME("queue.finish", step.id, m_plan.Finish(step, result, now, replacement))) return;
                    if (replacement) m_assignments.at(step.id) = std::move(assignment);
                    if (step.stage != OverlayPlan::Stage::Ready) {
                        m_output = (result == Result::Ready || result == Result::Disable) ? nullptr : output;
                    }
                    releaseRebindCache = m_rebindCache && !m_plan.HasPendingRebinds();
                    // Claim the next serial before releasing the lock. Never post
                    // recursively from the drain or retain resolved actor pointers.
                    next = IDENTITY_TIME("queue.take", 0,
                        m_plan.ContinueReady(result, completed, now - started, now));
                    if (!next) {
                        UpdatePumpSchedule(now);
                    }
                }
                if (releaseRebindCache) {
                    m_rebindCache.reset();
                }
                if (!next) {
                    return;
                }
                step = *next;
            }
        } catch (...) {
            REX::ERROR("[OverlayRuntime] appearance task threw for base=0x{:08X}", step.id);
            const std::scoped_lock lock{ m_stateMutex };
            if (m_plan.Current(step)) {
                const bool actor = step.stage == OverlayPlan::Stage::Ready;
                m_plan.Finish(step, actor ? Result::Unloaded : Result::Disable);
                if (!actor) m_output = nullptr;
                UpdatePumpSchedule(OverlayPlan::Clock::now());
            }
        }
    }

    OverlayRuntime::Result OverlayRuntime::Execute(Step& step, FaceTextureComposite*& output,
        std::shared_ptr<const Config::PreparedAssignment>& prepared, std::uintptr_t& replacement)
    {
        using Stage = OverlayPlan::Stage;
        if (step.stage == Stage::Rebind && !step.configuredToken) {
            // Main Menu can retire all plugin forms. Reuse only owned input,
            // never a race, head part or texture carrier from the prior world.
            if (!m_rebindCache) {
                const auto* handler = RE::TESDataHandler::GetSingleton();
                if (!handler) return Result::Disable;
                m_rebindCache = std::make_unique<RebindCache>(handler);
            }
            auto* npc = Config::ResolveTarget(prepared->target, m_rebindCache->plugins);
            if (!npc || npc->GetFormID() != step.id) return Result::Disable;
            auto fresh = std::make_shared<Config::PreparedAssignment>(Config::PreparedAssignment{
                .target = prepared->target, .packID = prepared->packID, .preset = prepared->preset,
                .dependencies = Config::ResolveAppearanceDependencies(*prepared->preset, npc, &m_rebindCache->context)
            });
            if (!Current(step)) return Result::Wait;
            if (!fresh->dependencies.Complete() ||
                ApplyPresetToNPC(npc, *fresh->preset, fresh->dependencies, false,
                    fresh->dependencies.avmLayers.empty(), nullptr) != Application::Applied) {
                REX::WARN("[OverlayRuntime] could not restore preset after reset for base=0x{:08X}", step.id);
                return Result::Disable;
            }
            prepared = std::move(fresh);
            replacement = Token(npc);
            IDENTITY_DEBUG("[OverlayRuntime] rebuilt template after reset for base=0x{:08X}", step.id);
            return Result::Ready;
        }
        auto* target = RE::TESForm::LookupByID<RE::TESNPC>(step.id);
        const auto& assignment = *prepared;
        if (!target || Token(target) != step.configuredToken) {
            REX::WARN("[OverlayRuntime] configured base=0x{:08X} changed, skipping assignment", step.id);
            return Result::Disable;
        }
        if (step.stage == Stage::Ready) return ApplyActor(step, *target, assignment);
        if (step.stage == Stage::Rebind) {
            if (!GeneratedFaceFlags::Read(target->actorData.actorBaseFlags.underlying())) {
                EnableRuntimeGeneratedFace(target);
                IDENTITY_DEBUG("[OverlayRuntime] restored generated face after load for base=0x{:08X}", step.id);
            }
            return Result::Ready;
        }

        const auto now = OverlayPlan::Clock::now();
        if (step.stage == Stage::Submit) {
            // The compositor uses a global publication barrier. Never start a
            // replacement job while the engine is still publishing another.
            if (!IDENTITY_TIME("engine.barrier", step.id, IsFaceTexturePublicationIdle())) return Result::Wait;
            if (NeedsFaceTextureComposite(target)) {
                output = CreateFaceTextureComposite();
                if (!output) return Result::Disable;
                if (!IDENTITY_TIME("engine.submit", step.id, StartFaceTextureComposite(output, target))) {
                    DestroyUnstartedFaceTextureComposite(output);
                    REX::WARN("[OverlayRuntime] submission failed for base=0x{:08X}, disabling base", step.id);
                    return Result::Disable;
                }
                IDENTITY_DEBUG("[OverlayRuntime] face-texture composition started for base=0x{:08X} pack='{}'", step.id, assignment.packID);
                return Result::Submitted;
            }
        } else if (step.stage == Stage::Compose) {
            if (!output) return Result::Disable;
            bool ready = IDENTITY_TIME("engine.poll", step.id, IsFaceTextureCompositeReady(output));
#ifdef OSF_IDENTITY_RECOVERY
            if (step.id == 0x124AD && HoldCloneForCellExit(step)) return Result::Wait;
            // Exercise the real deadline and give another base time to queue.
            if (step.id == 0x124A4 || step.id == 0x29A8EB) ready = false;
#endif
            if (!ready) {
                if (!step.Expired(now)) return Result::Wait;
                // Submitted carriers keep their engine references. Abandon the
                // result without publishing it or freeing in-use render data.
                REX::WARN("[OverlayRuntime] face-texture composition timed out for base=0x{:08X}, disabling base", step.id);
                return Result::Disable;
            }
            if (!Current(step)) return Result::Wait;
            if (!IDENTITY_TIME("engine.finalize", step.id, FinalizeFaceTextureComposite(output))) {
                REX::WARN("[OverlayRuntime] face-texture finalization failed for base=0x{:08X}, disabling base", step.id);
                return Result::Disable;
            }
            return Result::Finalized;
        } else if (step.stage == Stage::Publish) {
            // A consumed update replaces only the empty arming dispatch.
            // Finalization always yields and CharGen must still be idle.
            if (!step.barrierArmed && !WasFaceTextureUpdateConsumed(output)) return Result::Wait;
            if (!IDENTITY_TIME("engine.barrier", step.id, IsFaceTexturePublicationIdle())) {
                if (!step.Expired(now)) return Result::Wait;
                REX::WARN("[OverlayRuntime] face-texture publication barrier timed out for base=0x{:08X}, disabling base", step.id);
                return Result::Disable;
            }
        } else {
            return Result::Disable;
        }

        if (!Current(step)) return Result::Wait;
        if (output && !RetainFaceTextures(output, step.id)) {
            REX::WARN("[OverlayRuntime] face textures missing or superseded for base=0x{:08X}", step.id);
            return Result::Disable;
        }
        IDENTITY_TIME("texture.publish", step.id, EnableRuntimeGeneratedFace(target));
        IDENTITY_DEBUG("[OverlayRuntime] face-texture publication barrier cleared for base=0x{:08X} pack='{}'", step.id, assignment.packID);
        return Result::Ready;
    }

    OverlayRuntime::Result OverlayRuntime::ApplyActor(
        Step& step, RE::TESNPC& target, const Config::PreparedAssignment& assignment)
    {
        const auto& binding = step.actor;
        if (step.bindMaterial && OverlayPlan::Clock::now() < step.nextSample) return Result::Wait;
        const bool clone = binding.base != binding.configured;
        auto* actor = RE::TESForm::LookupByID<RE::Actor>(binding.ref);
        auto* base = BaseOf(actor);
        if (!actor || !base || Token(actor) != binding.actorToken || Token(base) != binding.baseToken ||
            base->GetFormID() != binding.base || base->IsCreated() != clone ||
            (clone ? GetConfiguredLeveledBase(actor) != &target : base != &target) || !HasLoaded3D(*actor)) {
            IDENTITY_DEBUG("[OverlayRuntime] waiting ref=0x{:08X} for configuredBase=0x{:08X} changed or unloaded, refresh skipped",
                binding.ref, step.id);
            return Result::Unloaded;
        }

        const bool layered = !assignment.dependencies.avmLayers.empty();
        if (step.bindMaterial) {
            const auto face = FindFaceGeometry(*actor, *base);
            const auto now = OverlayPlan::Clock::now();
            if (!step.FaceReady(Token(face.get()), now)) {
                if (!step.Expired(now) && step.previousFace != Token(face.get())) {
                    step.previousFace = Token(face.get());
                    return Result::Settling;
                }
                if (!step.Expired(now)) return Result::Wait;
                REX::WARN("[OverlayRuntime] face geometry unavailable for ref=0x{:08X}", binding.ref);
                return Result::Rejected;
            }
            if (!Current(step)) return Result::Wait;
            if (!BindFaceTextures(step.id, *face)) return Result::Retry;
            IDENTITY_DEBUG("[OverlayRuntime] queued face material ref=0x{:08X} configuredBase=0x{:08X} layers={} elapsedMs={}",
                binding.ref, step.id, assignment.dependencies.avmLayers.size(),
                std::chrono::duration_cast<std::chrono::milliseconds>(now - step.started).count());
            return Result::Applied;
        }
        if (clone) {
            // Defer the entire clone mutation until textures exist. A clone
            // unloaded during composition has no half-applied state to resume.
            const auto result = IDENTITY_TIME("apply.clone", step.id,
                ApplyPresetToNPC(base, *assignment.preset, assignment.dependencies, true, true, &target));
            if (result != Application::Applied) {
                const bool retry = result == Application::Retry && step.attempt < OverlayPlan::maxAttempts;
                REX::WARN("[OverlayRuntime] clone application {} ref=0x{:08X} base=0x{:08X} attempt={}",
                    retry ? "retry" : "rejected", binding.ref, binding.base, step.attempt);
                return retry ? Result::Retry : Result::Rejected;
            }
        }
        if (!Current(step)) return Result::Wait;

#ifndef NDEBUG
        const auto beforeFormChangeFlags = base->formChangeFlags;
        const auto beforeChangeFlags = base->changeFlags;
#endif
        try {
            IDENTITY_TIME("engine.refresh", step.id, actor->RefreshAppearance(false, 0x28, false));
        } catch (...) {
            REX::WARN("[OverlayRuntime] refresh failed for ref=0x{:08X} attempt={}", binding.ref, step.attempt);
            return Result::Retry;
        }
        IDENTITY_DEBUG("[OverlayRuntime] refreshed actor ref=0x{:08X} base=0x{:08X} pack='{}' formChangeFlags=0x{:02X}->0x{:02X} changeFlags=0x{:08X}->0x{:08X}",
            binding.ref, binding.base, assignment.packID, beforeFormChangeFlags, base->formChangeFlags,
            static_cast<std::uint32_t>(beforeChangeFlags), static_cast<std::uint32_t>(base->changeFlags));
        return layered ? Result::Refreshed : Result::Applied;
    }
}
