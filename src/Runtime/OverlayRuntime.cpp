#include "OverlayRuntime.h"
#include "Config/PackScanner.h"
#include "Config/PluginLookup.h"
#include "Util/Log.h"
#include "Util/Performance.h"

#include "FaceTextureCompositor.h"
#include "FaceSaveGuard.h"
#include "NPCPresetApplicator.h"
#include "ServiceSnapshot.h"

#include <REX/TScopeExit.h>
#include <Util/NativeMainThreadQueue.h>

#include <unordered_set>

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

        RE::TESBoundObject* GetConfiguredLeveledBase(RE::TESObjectREFR* ref)
        {
            if (!ref || !ref->extraDataList) {
                return nullptr;
            }

            return ref->extraDataList->GetConfiguredLeveledBase();
        }
    }

    struct OverlayRuntime::RebindCache
    {
        Config::PluginLookupCache plugins;
        Config::ResolverContext context;

        explicit RebindCache(const RE::TESDataHandler* handler)
            : plugins(handler), context{ &plugins } {}
    };

    OverlayRuntime::~OverlayRuntime() = default;

    OverlayRuntime& GetOverlayRuntime()
    {
        // Process-lifetime singleton; avoid releasing engine-backed BSFixedString
        // storage inside AVMData during DLL_PROCESS_DETACH.
        static auto* instance = new OverlayRuntime();
        return *instance;
    }

    std::expected<void, AppearanceError> OverlayRuntime::WriteBase(RE::TESNPC& npc, const Config::PreparedAssignment* next)
    {
        using enum AppearanceError;
        const auto id = npc.GetFormID();
        const auto saved = m_vanillaSnapshots.find(id);
        if (!next) {
            if (saved == m_vanillaSnapshots.end()) return std::unexpected(kMissingOriginal);
            return RestoreVanillaAppearance(npc, saved->second);
        }
        if (saved == m_vanillaSnapshots.end()) {
            VanillaAppearanceSnapshot original;
            if (!CaptureVanillaAppearance(npc, original)) return std::unexpected(kMissingOriginal);
            m_vanillaSnapshots.emplace(id, std::move(original));
        } else if (saved->second.npcToken != Token(&npc)) {
            return std::unexpected(kMissingOriginal);
        }
        return ApplyPresetToNPC(npc, *next, FaceGeneration::kAfterComposition);
    }

    bool OverlayRuntime::Arm(
        const AssignmentMap& assignments, bool allowEmpty, std::vector<std::uint32_t>& failedBases)
    {
        IDENTITY_SCOPE("startup.arm", 0);
        failedBases.clear();
        AssignmentMap bases;
        OverlayPlan plan;
        bases.reserve(assignments.size());
        m_vanillaSnapshots.reserve(assignments.size());

        std::size_t readyCount = 0;
        std::size_t avmPendingCount = 0;

        for (const auto& [baseID, assignment] : assignments) {
            if (!assignment) {
                continue;
            }

            auto* target = RE::TESForm::LookupByID<RE::TESNPC>(baseID);
            if (!target) {
                plan.FailChange(baseID, AppearanceError::kMissingTarget, false);
                REX::WARN("[OverlayRuntime] configured base=0x{:08X} did not resolve at startup; skipped", baseID);
                failedBases.push_back(baseID);
                continue;
            }

            const bool needsComposite = !assignment->dependencies.avmLayers.empty();
            const auto result = IDENTITY_TIME("apply.template", baseID, WriteBase(*target, assignment.get()));
            if (!result) {
                plan.FailChange(baseID, result.error(), false);
                REX::ERROR("[OverlayRuntime] startup apply failed base=0x{:08X} pack='{}'", baseID, assignment->packID);
                failedBases.push_back(baseID);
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

        if (bases.empty() && !allowEmpty) {
            REX::WARN("[OverlayRuntime] no presets applied cleanly at startup (failed={})", failedBases.size());
            return false;
        }

        {
            const std::unique_lock assignLock{ m_assignmentsMutex };
            const std::scoped_lock lock{ m_stateMutex };
            m_assignments = std::move(bases);
            m_plan = std::move(plan);
            m_armed.store(true, std::memory_order_release);
        }
        SFSE::GetTaskInterface()->AddPermanentTask([this] {
            try {
                PumpPendingBases();
            } catch (...) {
                REX::ERROR("[OverlayRuntime] failed to dispatch appearance work");
            }
        });

        REX::INFO("[OverlayRuntime] startup apply complete: ready={} awaitingAVM={} failed={}", readyCount, avmPendingCount, failedBases.size());
        return true;
    }

    bool OverlayRuntime::IsArmed() const
    {
        return m_armed.load(std::memory_order_acquire);
    }

    void OverlayRuntime::SetMenuSuspended(const bool suspended) noexcept
    {
        const std::scoped_lock write{ m_writeMutex };
        const auto now = OverlayPlan::Clock::now();
        const std::scoped_lock lock{ m_stateMutex };
        m_managerSuspended = suspended;
        m_plan.SetMenuSuspended(m_managerSuspended || m_studioSessionDepth > 0, now);
        m_generation.store(m_plan.Generation(), std::memory_order_release);
        UpdatePumpSchedule(now);
    }

    bool OverlayRuntime::BeginStudioEdit(const std::uint32_t configuredBaseId, const std::uint32_t liveCloneBaseId) noexcept
    {
        try {
            const std::scoped_lock write{ m_writeMutex };
            if (configuredBaseId == 0) {
                return false;
            }
            {
                const std::scoped_lock lock{ m_stateMutex };
                if (!IsArmed() || m_plan.Loading() || FaceSaveInProgress() ||
                    m_managerSuspended || m_plan.Blocked(configuredBaseId)) {
                    return false;
                }
                const auto now = OverlayPlan::Clock::now();
                ++m_studioSessionDepth;
                m_plan.SetMenuSuspended(true, now);
                m_generation.store(m_plan.Generation(), std::memory_order_release);
                UpdatePumpSchedule(now);
            }

            bool committed = false;
            const REX::TScopeExit rollback{ [this, &committed]() noexcept {
                if (committed) {
                    return;
                }
                const auto now = OverlayPlan::Clock::now();
                const std::scoped_lock lock{ m_stateMutex };
                if (m_studioSessionDepth > 0) {
                    --m_studioSessionDepth;
                }
                m_plan.SetMenuSuspended(m_managerSuspended || m_studioSessionDepth > 0, now);
                m_generation.store(m_plan.Generation(), std::memory_order_release);
                UpdatePumpSchedule(now);
            } };

            ClearRetiredState(false);

            auto* configured = RE::TESForm::LookupByID<RE::TESNPC>(configuredBaseId);
            if (!configured) {
                return false;
            }

            // Capture pristine vanilla snapshots BEFORE CharUI mutates TESNPC for live preview.
            if (const auto it = m_vanillaSnapshots.find(configuredBaseId); it == m_vanillaSnapshots.end()) {
                VanillaAppearanceSnapshot original;
                if (!CaptureVanillaAppearance(*configured, original)) {
                    REX::WARN("[OverlayRuntime] failed to capture vanilla snapshot for studio base=0x{:08X}", configuredBaseId);
                    return false;
                }
                m_vanillaSnapshots.emplace(configuredBaseId, std::move(original));
            } else if (it->second.npcToken != Token(configured)) {
                REX::WARN("[OverlayRuntime] vanilla snapshot token mismatch for studio base=0x{:08X}", configuredBaseId);
                return false;
            }

            if (liveCloneBaseId != 0 && liveCloneBaseId != configuredBaseId) {
                auto* clone = RE::TESForm::LookupByID<RE::TESNPC>(liveCloneBaseId);
                if (!clone || !clone->IsCreated()) {
                    return false;
                }
                if (const auto cloneIt = m_cloneVanillaSnapshots.find(liveCloneBaseId);
                    cloneIt == m_cloneVanillaSnapshots.end()) {
                    VanillaAppearanceSnapshot cloneOriginal;
                    if (!CaptureVanillaAppearance(*clone, cloneOriginal)) {
                        REX::WARN("[OverlayRuntime] failed to capture vanilla snapshot for studio clone=0x{:08X}", liveCloneBaseId);
                        return false;
                    }
                    m_cloneVanillaSnapshots.emplace(
                        liveCloneBaseId,
                        CloneVanillaEntry{ configuredBaseId, std::move(cloneOriginal), false });
                } else if (cloneIt->second.incomplete ||
                           cloneIt->second.configuredBaseFormID != configuredBaseId ||
                           cloneIt->second.snapshot.npcToken != Token(clone)) {
                    REX::WARN("[OverlayRuntime] clone snapshot mismatch or incomplete for studio clone=0x{:08X}", liveCloneBaseId);
                    return false;
                }
            }

            committed = true;
            return true;
        } catch (const std::exception& e) {
            REX::ERROR("[OverlayRuntime] BeginStudioEdit failed for base=0x{:08X}: {}", configuredBaseId, e.what());
        } catch (...) {
            REX::ERROR("[OverlayRuntime] BeginStudioEdit threw unknown exception for base=0x{:08X}", configuredBaseId);
        }
        return false;
    }

    bool OverlayRuntime::ApplyStudioChange(
        const std::uint64_t world,
        const std::uint32_t configuredBaseId,
        const std::uint32_t liveCloneBaseId,
        std::shared_ptr<const Config::PreparedAssignment> next,
        const bool refreshLiveNow) noexcept
    {
        try {
            std::unique_lock write{ m_writeMutex };
            bool hadLiveBase = false;
            {
                const std::shared_lock assignLock{ m_assignmentsMutex };
                const std::scoped_lock lock{ m_stateMutex };
                if (!IsArmed() || world != WorldGeneration() || m_plan.Loading() ||
                    FaceSaveInProgress() || m_plan.Blocked(configuredBaseId)) {
                    return false;
                }
                hadLiveBase = m_assignments.contains(configuredBaseId) || m_previews.contains(configuredBaseId);
            }

            ClearRetiredState(true);

            auto* configured = RE::TESForm::LookupByID<RE::TESNPC>(configuredBaseId);
            if (!configured) {
                return false;
            }

            // Clearing an inactive/disabled/already-vanilla Studio override requires no base restore.
            const bool alreadyVanilla = !next && !hadLiveBase && !m_vanillaSnapshots.contains(configuredBaseId);
            if (!alreadyVanilla) {
                const auto writeResult = WriteBase(*configured, next.get());
                if (!writeResult) {
                    const std::scoped_lock lock{ m_stateMutex };
                    if (m_plan.FailChange(configuredBaseId, writeResult.error(), false)) m_output = nullptr;
                    REX::ERROR("[OverlayRuntime] Studio change failed for base=0x{:08X} error={}",
                        configuredBaseId, std::to_underlying(writeResult.error()));
                    return false;
                }
            }

            const std::size_t layers = next ? next->dependencies.avmLayers.size() : 0u;
            {
                const std::unique_lock assignLock{ m_assignmentsMutex };
                const std::scoped_lock lock{ m_stateMutex };
                if (next) {
                    if (m_plan.ReplaceSlot(configuredBaseId, Token(configured), layers)) m_output = nullptr;
                    m_assignments.insert_or_assign(configuredBaseId, next);
                } else {
                    if (m_plan.RemoveSlot(configuredBaseId)) m_output = nullptr;
                    m_assignments.erase(configuredBaseId);
                }
                m_previews.erase(configuredBaseId);
                UpdatePumpSchedule(OverlayPlan::Clock::now());
            }

            if (!layers) {
                ReleaseRetainedFaceTextures(configuredBaseId);
            }

            AssignmentMap singleChange;
            singleChange.emplace(configuredBaseId, next);
            std::unordered_set<std::uint32_t> unrestoredClones;
            bool cloneUpdated = false;
            if (!next) {
                unrestoredClones = RestoreClones(singleChange);
            } else if (refreshLiveNow && liveCloneBaseId != 0 && liveCloneBaseId != configuredBaseId) {
                if (auto* clone = RE::TESForm::LookupByID<RE::TESNPC>(liveCloneBaseId); clone && clone->IsCreated()) {
                    auto saved = m_cloneVanillaSnapshots.find(liveCloneBaseId);
                    if (saved == m_cloneVanillaSnapshots.end()) {
                        VanillaAppearanceSnapshot original;
                        if (CaptureVanillaAppearance(*clone, original)) {
                            saved = m_cloneVanillaSnapshots.emplace(
                                liveCloneBaseId, CloneVanillaEntry{ configuredBaseId, std::move(original), false }).first;
                        }
                    }
                    if (saved != m_cloneVanillaSnapshots.end() &&
                        !saved->second.incomplete &&
                        saved->second.configuredBaseFormID == configuredBaseId &&
                        saved->second.snapshot.npcToken == Token(clone)) {
                        const auto cloneRes = ApplyPresetToNPC(*clone, *next, FaceGeneration::kImmediate, configured);
                        if (cloneRes) {
                            cloneUpdated = true;
                        } else if (cloneRes.error() == AppearanceError::kIncomplete) {
                            saved->second.incomplete = true;
                            const std::scoped_lock lock{ m_stateMutex };
                            m_plan.FailChange(configuredBaseId, AppearanceError::kCloneRestore, false);
                        }
                    }
                }
            }
            if (refreshLiveNow && next && !next->dependencies.avmLayers.empty()) {
                // While Studio is still open and paused, keep 0x8000 enabled so fallback pack
                // tints render immediately in-place; OverlayRuntime still composites & retains
                // the per-base texture once Studio closes.
                EnableRuntimeGeneratedFace(*configured);
            }
            write.unlock();

            // Observe all currently loaded actors for this base so Identity composites/retains
            // per-base AVM textures and refreshes/propagates to other instances & leveled clones.
            auto* lists = RE::ProcessLists::GetSingleton();
            if (lists) {
                for (const auto& handle : lists->highActorHandles) {
                    if (world != WorldGeneration() || FaceSaveInProgress()) break;
                    auto actor = handle.get();
                    if (!actor || !HasLoaded3D(*actor)) continue;
                    auto* base = BaseOf(actor.get());
                    if (!base) continue;
                    const bool created = base->IsCreated();
                    auto* owner = created ? GetConfiguredLeveledBase(actor.get()) : base;
                    if (!owner || (created && owner == base) || owner->GetFormID() != configuredBaseId) continue;

                    if (!next) {
                        if (refreshLiveNow && !alreadyVanilla && (!created || !unrestoredClones.contains(base->GetFormID()))) {
                            actor->RefreshAppearance(false, 0x08, false);
                        }
                    } else {
                        if (refreshLiveNow && (!created || (cloneUpdated && base->GetFormID() == liveCloneBaseId))) {
                            actor->RefreshAppearance(false, 0x08, false);
                        }
                        const OverlayPlan::Binding binding{
                            actor->GetFormID(), base->GetFormID(), configuredBaseId, Token(actor.get()), Token(base) };
                        const std::scoped_lock lock{ m_stateMutex };
                        if (world != WorldGeneration()) break;
                        m_plan.Observe(binding, true, true);
                    }
                }
            }

            {
                const std::scoped_lock lock{ m_stateMutex };
                UpdatePumpSchedule(OverlayPlan::Clock::now());
            }
            REX::INFO("[OverlayRuntime] Studio applied base=0x{:08X} pack='{}' layers={} refreshNow={}",
                configuredBaseId, next ? next->packID : "vanilla", layers, refreshLiveNow);
            return true;
        } catch (const std::exception& e) {
            REX::ERROR("[OverlayRuntime] ApplyStudioChange threw for base=0x{:08X}: {}", configuredBaseId, e.what());
        } catch (...) {
            REX::ERROR("[OverlayRuntime] ApplyStudioChange threw unknown exception for base=0x{:08X}", configuredBaseId);
        }
        return false;
    }

    void OverlayRuntime::EndStudioEdit(
        const std::uint32_t configuredBaseId,
        const std::uint32_t liveCloneBaseId,
        const bool committed) noexcept
    {
        try {
            const auto world = WorldGeneration();
            bool needRebind = false;
            {
                const std::shared_lock assignLock{ m_assignmentsMutex };
                const std::scoped_lock lock{ m_stateMutex };
                if (m_studioSessionDepth == 0) {
                    return;
                }
                if (!committed && configuredBaseId != 0) {
                    if (const auto it = m_assignments.find(configuredBaseId);
                        it != m_assignments.end() && it->second && !it->second->dependencies.avmLayers.empty()) {
                        needRebind = true;
                    }
                }
            }

            // Observe cancelled targets BEFORE resuming the pump so waiting/in-flight
            // bindings cannot race ahead of the forced rebind observation.
            if (needRebind) {
                static_cast<void>(liveCloneBaseId);
                auto* lists = RE::ProcessLists::GetSingleton();
                if (lists) {
                    for (const auto& handle : lists->highActorHandles) {
                        if (world != WorldGeneration() || FaceSaveInProgress()) break;
                        auto actor = handle.get();
                        if (!actor || !HasLoaded3D(*actor)) continue;
                        auto* base = BaseOf(actor.get());
                        if (!base) continue;
                        const bool created = base->IsCreated();
                        auto* owner = created ? GetConfiguredLeveledBase(actor.get()) : base;
                        if (!owner || (created && owner == base) || owner->GetFormID() != configuredBaseId) continue;
                        const OverlayPlan::Binding binding{
                            actor->GetFormID(), base->GetFormID(), configuredBaseId, Token(actor.get()), Token(base) };
                        const std::scoped_lock lock{ m_stateMutex };
                        if (world != WorldGeneration()) break;
                        m_plan.Observe(binding, true, true);
                    }
                }
            }

            {
                const std::scoped_lock write{ m_writeMutex };
                const auto now = OverlayPlan::Clock::now();
                const std::scoped_lock lock{ m_stateMutex };
                if (m_studioSessionDepth > 0) {
                    --m_studioSessionDepth;
                }
                m_plan.SetMenuSuspended(m_managerSuspended || m_studioSessionDepth > 0, now);
                m_generation.store(m_plan.Generation(), std::memory_order_release);
                UpdatePumpSchedule(now);
            }
        } catch (const std::exception& e) {
            REX::ERROR("[OverlayRuntime] EndStudioEdit failed for base=0x{:08X}: {}", configuredBaseId, e.what());
        } catch (...) {
            REX::ERROR("[OverlayRuntime] EndStudioEdit threw unknown exception for base=0x{:08X}", configuredBaseId);
        }
    }

    void OverlayRuntime::ClearRetiredState(bool textures)
    {
        bool clearTextures;
        bool clearVanilla;
        bool clearClones;
        {
            const std::scoped_lock lock{ m_stateMutex };
            clearTextures = textures && std::exchange(m_clearRetainedTextures, false);
            clearVanilla = std::exchange(m_clearVanillaSnapshots, false);
            clearClones = std::exchange(m_clearCloneSnapshots, false);
        }
        if (clearTextures) {
            m_rebindCache.reset();
            ReleaseAllRetainedFaceTextures();
        }
        if (clearVanilla) m_vanillaSnapshots.clear();
        if (clearClones) m_cloneVanillaSnapshots.clear();
    }

    std::expected<bool, AppearanceError> OverlayRuntime::ApplyPreviewAppearanceOnGameThread(
        std::uint64_t world, std::uint32_t id, std::shared_ptr<const Config::PreparedAssignment> next)
    {
        using enum AppearanceError;
        const std::scoped_lock write{ m_writeMutex };
        {
            const std::shared_lock assignments{ m_assignmentsMutex };
            const std::scoped_lock lock{ m_stateMutex };
            if (!IsArmed() || world != WorldGeneration() || !m_plan.MenuSuspended()) return false;
            if (m_plan.Blocked(id)) return std::unexpected(kIncomplete);
            if (m_plan.Loading() || FaceSaveInProgress()) return std::unexpected(kRetryLater);
            const auto& source = m_previews.contains(id) ? m_previews : m_assignments;
            const auto it = source.find(id);
            if (it == source.end() ? !next : OverlayPlan::SameAssignment(it->second, next)) return false;
        }

        ClearRetiredState(false);
        auto* npc = RE::TESForm::LookupByID<RE::TESNPC>(id);
        auto result = npc ? WriteBase(*npc, next.get()) : std::expected<void, AppearanceError>{ std::unexpected(kMissingTarget) };
        const std::scoped_lock lock{ m_stateMutex };
        if (result) {
            try {
                m_previews.insert_or_assign(id, std::move(next));
                m_plan.ClearRejection(id);
                return true;
            } catch (const std::exception& e) {
                REX::ERROR("[OverlayRuntime] preview tracking failed base=0x{:08X}: {}", id, e.what());
                result = std::unexpected(kIncomplete);
            }
        }
        if (m_plan.FailChange(id, result.error(), m_previews.contains(id))) m_output = nullptr;
        REX::ERROR("[OverlayRuntime] preview failed base=0x{:08X} look='{}' error={}",
            id, next ? next->packID : "vanilla", std::to_underlying(result.error()));
        return std::unexpected(result.error());
    }

    void OverlayRuntime::RequestLiveReconcile(std::uint64_t world, std::expected<AssignmentMap, std::uint32_t> desired)
    {
        const std::scoped_lock lock{ m_stateMutex };
        if (!IsArmed() || world != WorldGeneration()) return;
        if (desired) {
            m_pendingReconcile = std::move(*desired);
        } else {
            m_pendingReconcile.reset();
            // No valid batch will replace slots for NPCs already mutated by preview.
            for (const auto& [previewID, preview] : m_previews) {
                if (m_plan.FailChange(previewID, AppearanceError::kRejected, true)) m_output = nullptr;
            }
            const auto id = desired.error();
            if (m_plan.FailChange(id, AppearanceError::kRejected, m_previews.contains(id))) m_output = nullptr;
            REX::ERROR("[OverlayRuntime] could not prepare base=0x{:08X}, live changes cancelled", id);
        }
        UpdatePumpSchedule(OverlayPlan::Clock::now());
    }

    bool OverlayRuntime::NeedsReconcile() const
    {
        const std::scoped_lock lock{ m_stateMutex };
        return m_pendingReconcile || m_reconcileInFlight || !m_previews.empty() || !m_plan.Failures().empty();
    }

    bool OverlayRuntime::HasLiveAppearance(std::uint32_t id) const
    {
        const std::shared_lock assignments{ m_assignmentsMutex };
        const std::scoped_lock lock{ m_stateMutex };
        return !m_plan.Blocked(id) && (m_assignments.contains(id) || m_previews.contains(id));
    }

    bool OverlayRuntime::IsBaseFailed(std::uint32_t id) const
    {
        const std::scoped_lock lock{ m_stateMutex };
        if (m_plan.Failures().contains(id)) {
            return true;
        }
        const auto stage = m_plan.StageOf(id);
        return stage.has_value() && *stage == OverlayPlan::Stage::Disabled;
    }

    void OverlayRuntime::SnapshotLiveState(ServiceSnapshot& snapshot) const
    {
        const std::shared_lock assignments{ m_assignmentsMutex };
        const std::scoped_lock lock{ m_stateMutex };
        snapshot.runtimeStages = m_plan.SnapshotStages();
        snapshot.failures = m_plan.Failures();
        for (const auto& npc : snapshot.catalog.npcs) {
            if (!npc.targetResolved) continue;
            const auto id = npc.runtimeFormID;
            if (m_plan.Blocked(id)) continue;
            const auto applied = m_assignments.find(id);
            if (npc.activeCandidateIndex) {
                const auto& winner = npc.candidates[*npc.activeCandidateIndex];
                if (applied != m_assignments.end() && applied->second->packID == winner.packID &&
                    applied->second->presetLabel == winner.relativeLabel) continue;
            } else if (applied == m_assignments.end()) {
                continue;
            }
            snapshot.pendingReconcileBases.insert(id);
        }
        snapshot.pendingLiveChanges = snapshot.pendingReconcileBases.size();
        for (const auto& [id, preview] : m_previews) snapshot.pendingReconcileBases.insert(id);
    }

    std::unordered_set<std::uint32_t> OverlayRuntime::SnapshotNearbyConfiguredBases() const
    {
        std::unordered_set<std::uint32_t> bases;
        auto* processLists = RE::ProcessLists::GetSingleton();
        if (!processLists) {
            return bases;
        }
        for (const auto& handle : processLists->highActorHandles) {
            auto actor = handle.get();
            if (!actor || !HasLoaded3D(*actor)) {
                continue;
            }
            auto* base = BaseOf(actor.get());
            if (!base) {
                continue;
            }
            const bool created = base->IsCreated();
            auto* configured = created ? GetConfiguredLeveledBase(actor.get()) : base;
            if (configured && (!created || configured != base)) {
                bases.insert(configured->GetFormID());
            }
        }
        return bases;
    }

    void OverlayRuntime::UpdatePumpSchedule(const OverlayPlan::Clock::time_point now) noexcept
    {
        if (m_reconcileInFlight) {
            m_nextPumpAtNs.store(0, std::memory_order_release);
            m_hasPendingWork.store(false, std::memory_order_release);
            return;
        }
        if (m_pendingReconcile.has_value() && !m_plan.Loading() && !m_plan.MenuSuspended()) {
            m_nextPumpAtNs.store(0, std::memory_order_release);
            m_hasPendingWork.store(true, std::memory_order_release);
            return;
        }
        const bool dispatchable = IDENTITY_TIME("queue.pending", 0, m_plan.Dispatchable());
        if (!dispatchable) {
            m_nextPumpAtNs.store(0, std::memory_order_release);
            m_hasPendingWork.store(false, std::memory_order_release);
            return;
        }
        const auto nextAt = m_plan.NextDispatchTime(now);
        m_nextPumpAtNs.store(
            nextAt == OverlayPlan::Clock::time_point{} ? 0 : nextAt.time_since_epoch().count(),
            std::memory_order_release);
        m_hasPendingWork.store(true, std::memory_order_release);
    }

    void OverlayRuntime::OnWorldEvent(OverlayPlan::Transition event) noexcept
    {
        IDENTITY_SCOPE("world.transition", static_cast<std::uint32_t>(event));
        try {
            const std::scoped_lock write{ m_writeMutex };
            std::unique_lock assignLock{ m_assignmentsMutex, std::defer_lock };
            if (event == OverlayPlan::Transition::Reset) {
                assignLock.lock();
            }
            const std::scoped_lock lock{ m_stateMutex };
            if (m_plan.TransitionWorld(event)) {
                // Renderer references may outlive this world. Never destroy,
                // finalize or publish a detached carrier from its old callback.
                m_output = nullptr;
                m_clearCloneSnapshots = true;
                m_studioSessionDepth = 0;
                m_plan.SetMenuSuspended(m_managerSuspended, OverlayPlan::Clock::now());
                ForgetGeneratedFaces();
                if (event == OverlayPlan::Transition::Reset) {
                    // Release retained GPU face textures on the next native drain
                    // because GameResetEvent can arrive off-thread.
                    m_clearRetainedTextures = true;
                    m_clearVanillaSnapshots = true;
                    ++m_worldGeneration;
                    m_previews.clear();
                    // Only owned inputs can cross reset. Rebind resolves fresh form pointers.
                    const auto& selection = m_pendingReconcile ? *m_pendingReconcile : m_assignments;
                    AssignmentMap stripped;
                    std::vector<std::pair<OverlayPlan::ID, std::size_t>> resetSlots;
                    stripped.reserve(selection.size());
                    resetSlots.reserve(selection.size());
                    for (const auto& [baseID, assign] : selection) {
                        if (!assign || !assign->preset) {
                            continue;
                        }
                        auto owned = std::make_shared<Config::PreparedAssignment>(Config::PreparedAssignment{
                            .target = assign->target,
                            .packID = assign->packID,
                            .presetLabel = assign->presetLabel,
                            .preset = assign->preset,
                            .dependencies = {}
                        });
                        resetSlots.emplace_back(baseID, owned->preset->postBlendLayers.size());
                        stripped.emplace(baseID, std::move(owned));
                    }
                    m_assignments = std::move(stripped);
                    m_plan.ResetSlotsForWorldReset(resetSlots);
                    m_pendingReconcile.reset();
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
            m_armed.store(false, std::memory_order_release);
            REX::CRITICAL("[OverlayRuntime] world transition failed; appearance runtime disabled");
        }
    }

    void OverlayRuntime::OnReferenceSet3d(RE::TESObjectREFR* ref)
    {
        IDENTITY_SCOPE("event.set3d", 0);
        if (!IsArmed()) return;
        const auto generation = m_generation.load(std::memory_order_acquire);
        auto* actor = ref ? ref->As<RE::Actor>() : nullptr;
        auto* base = BaseOf(actor);
        if (!base) return;
        const bool created = base->IsCreated();
        auto* configured = created ? GetConfiguredLeveledBase(actor) : base;
        if (!configured || (created && configured == base)) return;
        const OverlayPlan::Binding binding{ actor->GetFormID(), base->GetFormID(), configured->GetFormID(),
            Token(actor), Token(base) };
        {
            const std::shared_lock assignLock{ m_assignmentsMutex };
            if (!m_assignments.contains(binding.configured)) return;
        }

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

    void OverlayRuntime::PumpPendingBases()
    {
        if (!m_hasPendingWork.load(std::memory_order_acquire) || !IsArmed() || FaceSaveInProgress()) return;
        const auto nextAt = m_nextPumpAtNs.load(std::memory_order_acquire);
        const auto now = OverlayPlan::Clock::now();
        if (nextAt && now.time_since_epoch().count() < nextAt) return;
        IDENTITY_SCOPE("queue.pump", 0);
        if (!Util::NativeMainThreadQueue::CanPost()) return;

        std::optional<std::uint64_t> reconcileWorld;
        std::optional<Step> work;
        {
            const std::scoped_lock lock{ m_stateMutex };
            if (m_reconcileInFlight) {
                m_nextPumpAtNs.store(0, std::memory_order_release);
                m_hasPendingWork.store(false, std::memory_order_release);
            } else if (m_pendingReconcile.has_value() &&
                !m_plan.Loading() && !m_plan.MenuSuspended()) {
                m_reconcileInFlight = true;
                reconcileWorld = WorldGeneration();
                m_nextPumpAtNs.store(0, std::memory_order_release);
                m_hasPendingWork.store(false, std::memory_order_release);
            } else {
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
        }

        if (reconcileWorld) {
            const auto clearInFlight = [this] {
                const std::scoped_lock lock{ m_stateMutex };
                m_reconcileInFlight = false;
                UpdatePumpSchedule(OverlayPlan::Clock::now());
            };
            try {
                const auto result = Util::NativeMainThreadQueue::Post(
                    [this, world = *reconcileWorld] { RunLiveReconcile(world); },
                    "OverlayRuntime.LiveReconcile",
                    clearInFlight);
                if (result == Util::NativeMainThreadQueue::PostResult::kUnavailable) {
                    clearInFlight();
                }
            } catch (...) {
                clearInFlight();
                throw;
            }
            return;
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

    void OverlayRuntime::RunLiveReconcile(std::uint64_t world) noexcept
    {
        const REX::TScopeExit finish{ [this]() noexcept {
            const std::scoped_lock lock{ m_stateMutex };
            m_reconcileInFlight = false;
            UpdatePumpSchedule(OverlayPlan::Clock::now());
        } };
        try {
            std::unique_lock write{ m_writeMutex };
            AssignmentMap changes;
            {
                const std::shared_lock assignments{ m_assignmentsMutex };
                const std::scoped_lock lock{ m_stateMutex };
                if (world != WorldGeneration() || !IsArmed() || FaceSaveInProgress() ||
                    m_plan.Loading() || m_plan.MenuSuspended() || !m_pendingReconcile) return;
                changes = std::move(*m_pendingReconcile);
                m_pendingReconcile.reset();
                m_plan.CollectChanges(m_assignments, m_previews, changes);
            }
            ClearRetiredState(true);

            for (auto it = changes.begin(); it != changes.end();) {
                const auto& [id, next] = *it;
                auto* npc = RE::TESForm::LookupByID<RE::TESNPC>(id);
                auto result = npc ? WriteBase(*npc, next.get()) :
                    std::expected<void, AppearanceError>{ std::unexpected(AppearanceError::kMissingTarget) };
                const auto layers = next ? next->dependencies.avmLayers.size() : 0;
                {
                    const std::unique_lock assignments{ m_assignmentsMutex };
                    const std::scoped_lock lock{ m_stateMutex };
                    if (result) {
                        try {
                            if (next) {
                                if (m_plan.ReplaceSlot(id, Token(npc), layers)) m_output = nullptr;
                                m_assignments.insert_or_assign(id, next);
                            } else {
                                if (m_plan.RemoveSlot(id)) m_output = nullptr;
                                m_assignments.erase(id);
                            }
                            m_previews.erase(id);
                        } catch (const std::exception& e) {
                            REX::ERROR("[OverlayRuntime] tracking failed base=0x{:08X}: {}", id, e.what());
                            result = std::unexpected(AppearanceError::kIncomplete);
                        }
                    }
                    if (!result && m_plan.FailChange(id, result.error(), m_previews.contains(id))) m_output = nullptr;
                }
                if (!result) {
                    REX::ERROR("[OverlayRuntime] live change failed base=0x{:08X} look='{}' error={}",
                        id, next ? next->packID : "vanilla", std::to_underlying(result.error()));
                    it = changes.erase(it);
                    continue;
                }
                // RetainFaceTextures exchanges the old set only after successful publication.
                if (!layers) ReleaseRetainedFaceTextures(id);
                REX::INFO("[OverlayRuntime] live switched base=0x{:08X} to pack='{}' layers={}",
                    id, next ? next->packID : "vanilla", layers);
                ++it;
            }
            const auto unrestoredClones = RestoreClones(changes);
            write.unlock();
            if (!changes.empty()) RefreshActors(world, changes, unrestoredClones);
        } catch (const std::exception& e) {
            REX::ERROR("[OverlayRuntime] live reconcile failed: {}", e.what());
        } catch (...) {
            REX::ERROR("[OverlayRuntime] live reconcile threw unknown exception");
        }
    }

    std::unordered_set<std::uint32_t> OverlayRuntime::RestoreClones(const AssignmentMap& changes)
    {
        std::unordered_set<std::uint32_t> unrestored;
        for (auto it = m_cloneVanillaSnapshots.begin(); it != m_cloneVanillaSnapshots.end();) {
            auto& [cloneID, saved] = *it;
            const auto id = saved.configuredBaseFormID;
            const auto change = changes.find(id);
            if (change == changes.end() || change->second) {
                ++it;
                continue;
            }
            auto* clone = RE::TESForm::LookupByID<RE::TESNPC>(cloneID);
            if (!clone || !clone->IsCreated() || Token(clone) != saved.snapshot.npcToken) {
                // Despawned or recycled dynamic clone no longer requires restoration.
                it = m_cloneVanillaSnapshots.erase(it);
                continue;
            }
            if (!saved.incomplete) {
                const auto restored = RestoreVanillaAppearance(*clone, saved.snapshot);
                if (restored) {
                    it = m_cloneVanillaSnapshots.erase(it);
                    continue;
                }
                saved.incomplete = restored.error() == AppearanceError::kIncomplete;
            }
            unrestored.insert(cloneID);
            REX::ERROR("[OverlayRuntime] failed to restore clone=0x{:08X} base=0x{:08X}", cloneID, id);
            const std::scoped_lock lock{ m_stateMutex };
            m_plan.FailChange(id, AppearanceError::kCloneRestore, false);
            ++it;
        }
        return unrestored;
    }

    void OverlayRuntime::RefreshActors(
        std::uint64_t world,
        const AssignmentMap& changes,
        const std::unordered_set<std::uint32_t>& unrestoredClones)
    {
        auto* lists = RE::ProcessLists::GetSingleton();
        if (!lists) return;
        for (const auto& handle : lists->highActorHandles) {
            if (world != WorldGeneration() || FaceSaveInProgress()) return;
            auto actor = handle.get();
            if (!actor || !HasLoaded3D(*actor)) continue;
            auto* base = BaseOf(actor.get());
            if (!base) continue;
            const bool created = base->IsCreated();
            auto* configured = created ? GetConfiguredLeveledBase(actor.get()) : base;
            if (!configured || (created && configured == base)) continue;
            const auto id = configured->GetFormID();
            const auto change = changes.find(id);
            if (change == changes.end()) continue;
            if (!change->second) {
                if (!created || !unrestoredClones.contains(base->GetFormID())) {
                    actor->RefreshAppearance(false, 0x28, false);
                }
                continue;
            }
            const OverlayPlan::Binding binding{ actor->GetFormID(), base->GetFormID(), id, Token(actor.get()), Token(base) };
            const std::scoped_lock lock{ m_stateMutex };
            if (world != WorldGeneration()) return;
            m_plan.Observe(binding, true, true);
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
                {
                    const std::shared_lock assignLock{ m_assignmentsMutex };
                    const std::scoped_lock lock{ m_stateMutex };
                    if (!m_plan.Current(step)) return;
                    if (FaceSaveInProgress() || !IsArmed()) {
                        m_plan.Drop(step);
                        UpdatePumpSchedule(OverlayPlan::Clock::now());
                        return;
                    }
                    const auto it = m_assignments.find(step.id);
                    if (it == m_assignments.end() || !it->second) {
                        const bool actor = step.stage == OverlayPlan::Stage::Ready;
                        m_plan.Finish(step, actor ? Result::Unloaded : Result::Disable);
                        if (!actor) m_output = nullptr;
                        UpdatePumpSchedule(OverlayPlan::Clock::now());
                        return;
                    }
                    output = m_output;
                    assignment = it->second;
                }

                {
                    const std::scoped_lock write{ m_writeMutex };
                    if (!Current(step)) {
                        Drop(step);
                        return;
                    }
                    ClearRetiredState(true);
                }

                std::uintptr_t replacement{};
                const auto result = Execute(step, output, assignment, replacement);
                if (result == Result::Disable && step.stage != OverlayPlan::Stage::Ready) {
                    ReleaseRetainedFaceTextures(step.id);
                }
                const auto now = OverlayPlan::Clock::now();
                bool releaseRebindCache = false;
                std::optional<Step> next;
                {
                    std::unique_lock assignLock{ m_assignmentsMutex, std::defer_lock };
                    if (replacement) {
                        assignLock.lock();
                    }
                    const std::scoped_lock lock{ m_stateMutex };
                    if (!IDENTITY_TIME("queue.finish", step.id, m_plan.Finish(step, result, now, replacement))) return;
                    if (replacement) {
                        if (const auto it = m_assignments.find(step.id); it != m_assignments.end()) {
                            it->second = std::move(assignment);
                        }
                    }
                    if (step.stage != OverlayPlan::Stage::Ready) {
                        m_output = (result == Result::Ready || result == Result::Disable || result == Result::Retry)
                                       ? nullptr
                                       : output;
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
            const std::scoped_lock write{ m_writeMutex };
            if (!Current(step)) return Result::Wait;
            if (!m_rebindCache) {
                const auto* handler = RE::TESDataHandler::GetSingleton();
                if (!handler) return Result::Disable;
                m_rebindCache = std::make_unique<RebindCache>(handler);
            }
            auto* npc = Config::ResolveTarget(prepared->target, m_rebindCache->plugins);
            if (!npc || npc->GetFormID() != step.id) return Result::Disable;
            auto fresh = std::make_shared<Config::PreparedAssignment>(Config::PreparedAssignment{
                .target = prepared->target,
                .packID = prepared->packID,
                .presetLabel = prepared->presetLabel,
                .preset = prepared->preset,
                .dependencies = Config::ResolveAppearanceDependencies(*prepared->preset, npc, &m_rebindCache->context)
            });
            if (!Current(step)) return Result::Wait;
            if (const auto result = WriteBase(*npc, fresh.get()); !result) {
                const std::scoped_lock lock{ m_stateMutex };
                if (m_plan.FailChange(step.id, result.error(), false)) m_output = nullptr;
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
            // Loading another save can revert the entire base even when its
            // generated-face bit survives. The published textures are still valid.
            const std::scoped_lock write{ m_writeMutex };
            if (!Current(step)) return Result::Wait;
            if (const auto result = ApplyPresetToNPC(*target, assignment, FaceGeneration::kImmediate); !result) {
                const std::scoped_lock lock{ m_stateMutex };
                if (m_plan.FailChange(step.id, result.error(), false)) m_output = nullptr;
                REX::WARN("[OverlayRuntime] could not restore preset after load for base=0x{:08X}", step.id);
                return Result::Disable;
            }
            return Result::Ready;
        }

        const auto now = OverlayPlan::Clock::now();
        if (step.stage == Stage::Submit) {
            // Wait until no prior Identity finalization is uncommitted in the
            // renderer and CharGen / BSFaceGenManager is idle.
            if (const auto* blocker = IDENTITY_TIME("engine.barrier", step.id, FindFaceTextureSubmitBlocker())) {
                if (step.SubmitOverdue(now) && now >= m_nextSubmitWarning) {
                    m_nextSubmitWarning = now + std::chrono::minutes(1);
                    REX::WARN("[OverlayRuntime] face-texture submission for base=0x{:08X} has waited {}s because {}",
                        step.id, std::chrono::duration_cast<std::chrono::seconds>(now - step.started).count(), blocker);
                }
                return Result::Wait;
            }
            if (!NeedsFaceTextureComposite(target)) {
                REX::WARN("[OverlayRuntime] face textures missing for base=0x{:08X}", step.id);
                return Result::Disable;
            }
            output = CreateFaceTextureComposite();
            if (!IDENTITY_TIME("engine.submit", step.id, StartFaceTextureComposite(output, target))) {
                DestroyUnstartedFaceTextureComposite(output);
                REX::WARN("[OverlayRuntime] submission failed for base=0x{:08X}, disabling base", step.id);
                return Result::Disable;
            }
            IDENTITY_DEBUG("[OverlayRuntime] face-texture composition started for base=0x{:08X} pack='{}'", step.id, assignment.packID);
            return Result::Submitted;
        } else if (step.stage == Stage::Compose) {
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
                REX::WARN("[OverlayRuntime] face-texture composition superseded before finalization for base=0x{:08X}, {}", step.id,
                    step.FinalAttempt() ? "disabling base" : "retrying");
                return Result::Retry;
            }
            return Result::Finalized;
        } else if (step.stage == Stage::Publish) {
            // Require both renderer queue consumption and StorageTable epoch
            // commit plus CharGen idle on every poll. Never bypass on a second
            // drain before Main_RenderSubmit commits the finalized frame.
            if (!IDENTITY_TIME("engine.barrier", step.id, IsFaceTexturePublicationReady(output))) {
                if (!step.Expired(now)) return Result::Wait;
                REX::WARN("[OverlayRuntime] face-texture publication barrier timed out for base=0x{:08X}, disabling base", step.id);
                return Result::Disable;
            }
        } else {
            return Result::Disable;
        }

        if (!Current(step)) return Result::Wait;
        switch (RetainFaceTextures(output, step.id)) {
        case FaceTextureRetainResult::kRetained:
            break;
        case FaceTextureRetainResult::kSuperseded:
            REX::WARN("[OverlayRuntime] face textures superseded before retention for base=0x{:08X}, {}", step.id,
                step.FinalAttempt() ? "disabling base" : "retrying");
            return Result::Retry;
        case FaceTextureRetainResult::kMissingTexture:
            REX::WARN("[OverlayRuntime] face textures missing for base=0x{:08X}", step.id);
            return Result::Disable;
        }
        IDENTITY_TIME("texture.publish", step.id, EnableRuntimeGeneratedFace(*target));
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
            if (!BindFaceTextures(step.id, *face)) {
                if (step.FinalAttempt()) {
                    REX::WARN("[OverlayRuntime] could not enqueue face material ref=0x{:08X} configuredBase=0x{:08X}",
                        binding.ref, step.id);
                }
                return Result::Retry;
            }
            IDENTITY_DEBUG("[OverlayRuntime] queued face material ref=0x{:08X} configuredBase=0x{:08X} layers={} elapsedMs={}",
                binding.ref, step.id, assignment.dependencies.avmLayers.size(),
                std::chrono::duration_cast<std::chrono::milliseconds>(now - step.started).count());
            return Result::Applied;
        }
        if (clone) {
            const std::scoped_lock write{ m_writeMutex };
            if (!Current(step)) return Result::Wait;
            auto saved = m_cloneVanillaSnapshots.find(binding.base);
            if (saved == m_cloneVanillaSnapshots.end()) {
                VanillaAppearanceSnapshot original;
                if (!CaptureVanillaAppearance(*base, original)) return Result::Rejected;
                saved = m_cloneVanillaSnapshots.emplace(binding.base, CloneVanillaEntry{ step.id, std::move(original) }).first;
            } else if (saved->second.incomplete || saved->second.configuredBaseFormID != step.id || saved->second.snapshot.npcToken != Token(base)) {
                REX::WARN("[OverlayRuntime] clone identity changed base=0x{:08X}", binding.base);
                return Result::Rejected;
            }
            // Defer the entire clone mutation until textures exist. A clone
            // unloaded during composition has no half-applied state to resume.
            const auto result = IDENTITY_TIME("apply.clone", step.id,
                ApplyPresetToNPC(*base, assignment, FaceGeneration::kImmediate, &target));
            if (!result) {
                if (result.error() == AppearanceError::kIncomplete) {
                    saved->second.incomplete = true;
                    const std::scoped_lock lock{ m_stateMutex };
                    m_plan.FailChange(step.id, AppearanceError::kCloneRestore, false);
                }
                const bool retry = result.error() == AppearanceError::kRetryLater && step.attempt < OverlayPlan::maxAttempts;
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
        IDENTITY_TIME("engine.refresh", step.id, actor->RefreshAppearance(false, 0x28, false));
        IDENTITY_DEBUG("[OverlayRuntime] refreshed actor ref=0x{:08X} base=0x{:08X} pack='{}' formChangeFlags=0x{:02X}->0x{:02X} changeFlags=0x{:08X}->0x{:08X}",
            binding.ref, binding.base, assignment.packID, beforeFormChangeFlags, base->formChangeFlags,
            static_cast<std::uint32_t>(beforeChangeFlags), static_cast<std::uint32_t>(base->changeFlags));
        return layered ? Result::Refreshed : Result::Applied;
    }
}
