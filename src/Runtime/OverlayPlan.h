#pragma once

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <unordered_map>
#include <vector>

namespace Runtime
{
    enum class AppearanceError { kMissingTarget, kMissingOriginal, kRejected, kRetryLater, kIncomplete, kCloneRestore };

    // Engine-free scheduler. The caller serializes access. Tokens are equality
    // checks against fresh lookups, never addresses to dereference.
    class OverlayPlan
    {
    public:
        using ID = std::uint32_t;
        using Clock = std::chrono::steady_clock;
        enum class Stage { Dormant, Submit, Compose, Publish, Rebind, Ready, Disabled };
        enum class Result { Wait, Submitted, Finalized, Ready, Refreshed, Settling, Applied, Unloaded, Retry, Rejected, Disable };
        enum class Transition { BeginLoad, Refused, Loaded, Reset };

        struct Binding
        {
            ID ref{};
            ID base{};
            ID configured{};
            std::uintptr_t actorToken{};
            std::uintptr_t baseToken{};
            bool operator==(const Binding&) const = default;
        };

        struct Step
        {
            std::uint64_t serial{};
            ID id{};
            std::uintptr_t configuredToken{};
            Stage stage{};
            Binding actor{};
            Clock::time_point started{};
            unsigned attempt{};
            bool bindMaterial{};
            std::uintptr_t previousFace{};
            Clock::time_point firstSeen{};
            Clock::time_point nextSample{};

            bool FaceReady(std::uintptr_t current, Clock::time_point now) const noexcept
            {
                // Native materials can overwrite an early update even after
                // the refreshed mesh exists. Restart on every mesh change.
                return current && current == previousFace && now - firstSeen >= std::chrono::milliseconds(400);
            }

            bool Expired(Clock::time_point now) const noexcept
            {
                return now - started >= std::chrono::seconds(30);
            }

            // A submission has no deadline. Its wait starts at the first blocked poll.
            bool SubmitOverdue(Clock::time_point now) const noexcept
            {
                return stage == Stage::Submit && started != Clock::time_point{} && Expired(now);
            }

            bool FinalAttempt() const noexcept { return attempt >= maxAttempts; }
        };

        void Add(ID id, std::uintptr_t token, std::size_t layerCount)
        {
            auto& slot = slots[id];
            slot = Slot{};
            slot.token = token;
            slot.layers = layerCount;
            slot.stage = layerCount ? Stage::Dormant : Stage::Ready;
        }

        // A rejected write leaves the previous slot valid unless a preview already changed the NPC.
        bool FailChange(ID id, AppearanceError error, bool previewed)
        {
            if (Blocked(id)) return false;
            failures.insert_or_assign(id, error);
            if (!previewed && error != AppearanceError::kIncomplete) return false;
            // An executing rebind owns the queue head until Finish(Disable).
            if (inFlight && inFlightID == id && StageOf(id) == Stage::Rebind) return false;
            const bool detached = UnlinkAndClear(id);
            slots.erase(id);
            return detached;
        }

        [[nodiscard]] bool Blocked(ID id) const
        {
            const auto it = failures.find(id);
            return it != failures.end() && it->second == AppearanceError::kIncomplete;
        }

        [[nodiscard]] const auto& Failures() const noexcept { return failures; }

        void ClearRejection(ID id)
        {
            const auto it = failures.find(id);
            if (it != failures.end() && it->second != AppearanceError::kCloneRestore && it->second != AppearanceError::kIncomplete) {
                failures.erase(it);
            }
        }

        static bool SameAssignment(const auto& left, const auto& right) noexcept
        {
            return left == right || (left && right && left->packID == right->packID &&
                left->presetLabel == right->presetLabel && left->preset == right->preset);
        }

        // Only the drain converts a full selection into changes. A null entry is an explicit restore.
        template <class Assignments>
        void CollectChanges(const Assignments& current, const Assignments& previews, Assignments& desired)
        {
            for (const auto& [id, previous] : current) {
                const auto [it, remove] = desired.try_emplace(id, nullptr);
                if (!remove && !previews.contains(id) && SameAssignment(previous, it->second)) {
                    ClearRejection(id);
                    desired.erase(it);
                }
            }
            for (const auto& [id, preview] : previews) {
                desired.try_emplace(id, nullptr);
            }
            for (const auto& [id, error] : failures) {
                if (error == AppearanceError::kIncomplete) desired.erase(id);
            }
        }

        // Replaces or inserts a configured base during a live switch.
        // Returns true if this base owned the active compositor slot (caller must detach m_output).
        bool ReplaceSlot(ID id, std::uintptr_t token, std::size_t layerCount)
        {
            failures.erase(id);
            const bool detachedActive = UnlinkAndClear(id);
            auto& slot = slots[id];
            slot = Slot{};
            slot.token = token;
            slot.layers = layerCount;
            slot.stage = layerCount ? Stage::Dormant : Stage::Ready;
            return detachedActive;
        }

        // Removes a configured base during a live revert-to-vanilla.
        // Returns true if this base owned the active compositor slot (caller must detach m_output).
        bool RemoveSlot(ID id)
        {
            failures.erase(id);
            const bool detachedActive = UnlinkAndClear(id);
            slots.erase(id);
            return detachedActive;
        }

        // Replaces the slot table after a GameResetEvent when a queued live reconcile
        // is adopted into the new world. Every slot starts Dormant with token=0 so the
        // next Loaded transition schedules a fresh Rebind in the new world.
        void ResetSlotsForWorldReset(const std::vector<std::pair<ID, std::size_t>>& a_entries)
        {
            Cancel();
            slots.clear();
            deferred.clear();
            finished.clear();
            active = 0;
            ready = submit = rebind = {};
            servedReady = false;
            slots.reserve(a_entries.size());
            for (const auto& [id, layerCount] : a_entries) {
                auto& slot = slots[id];
                slot.token = 0;
                slot.layers = layerCount;
                slot.stage = Stage::Dormant;
            }
        }

        // Suspends dispatch and shifts active deadlines while a pausing modal menu is open.
        void SetMenuSuspended(bool suspended, Clock::time_point now = Clock::now())
        {
            if (menuSuspended == suspended) {
                return;
            }
            if (suspended) {
                menuSuspended = true;
                suspendedAt = now;
                Cancel();
                return;
            }
            const auto paused = now > suspendedAt ? (now - suspendedAt) : Clock::duration::zero();
            if (paused > Clock::duration::zero()) {
                for (auto& [id, slot] : slots) {
                    static_cast<void>(id);
                    if (slot.started != Clock::time_point{}) {
                        slot.started += paused;
                    }
                    if (slot.submitNextTry != Clock::time_point{}) {
                        slot.submitNextTry += paused;
                    }
                    for (auto& req : slot.waiting) {
                        if (req.started != Clock::time_point{}) req.started += paused;
                        if (req.firstSeen != Clock::time_point{}) req.firstSeen += paused;
                        if (req.nextSample != Clock::time_point{}) req.nextSample += paused;
                    }
                }
            }
            menuSuspended = false;
        }

        [[nodiscard]] bool MenuSuspended() const noexcept { return menuSuspended; }

        [[nodiscard]] std::optional<Stage> StageOf(ID id) const noexcept
        {
            const auto it = slots.find(id);
            return it != slots.end() ? std::optional<Stage>{ it->second.stage } : std::nullopt;
        }

        [[nodiscard]] std::unordered_map<ID, Stage> SnapshotStages() const
        {
            std::unordered_map<ID, Stage> out;
            out.reserve(slots.size());
            for (const auto& [id, slot] : slots) {
                out.emplace(id, slot.stage);
            }
            return out;
        }

        bool Observe(const Binding& actor, bool new3D = false, bool forceRefresh = false)
        {
            auto it = slots.find(actor.configured);
            if (it == slots.end() || it->second.stage == Stage::Disabled) return false;
            if (loading) {
                return deferred.insert_or_assign(actor.ref, actor).second;
            }
            auto& slot = it->second;
            bool bindOnly = !forceRefresh && slot.stage == Stage::Ready && actor.configured == actor.base;
            if (!forceRefresh) {
                if (const auto seen = finished.find(actor.ref); seen != finished.end() && seen->second.actor == actor) {
                    if (seen->second.result != Result::Applied) return false;
                    bindOnly = true;
                }
            }
            if (bindOnly && (!new3D || !slot.layers)) return false;
            if (inFlight && checking == actor) {
                // A new 3D event can race the unloaded check. Remember it
                // only until that check finishes. Self-refreshes coalesce, while
                // an explicit forceRefresh requests a fresh pass after completion.
                observedAgain = true;
                if (forceRefresh) observedForceRefresh = true;
                return false;
            }
            for (auto& pending : slot.waiting) {
                if (pending.actor == actor) {
                    if (forceRefresh && pending.bindMaterial) {
                        pending.bindMaterial = false;
                        pending.previousFace = 0;
                        pending.firstSeen = {};
                        pending.nextSample = {};
                        pending.started = Clock::now();
                        return true;
                    }
                    return false;
                }
            }
            slot.waiting.push_back({ actor, 0, bindOnly, 0, Clock::now() });
            if (slot.stage == Stage::Dormant) {
                slot.stage = slot.token ? Stage::Submit : Stage::Rebind;
                Enqueue(actor.configured, slot);
            } else if (slot.stage == Stage::Ready && slot.waiting.size() == 1)
                Enqueue(actor.configured, slot);
            return true;
        }

        // A request can fail before the world is retired. Keep the old work
        // intact but fence its posted callbacks until the outcome is known.
        bool TransitionWorld(Transition event)
        {
            if (event == Transition::BeginLoad) {
                if (!loading) {
                    loading = true;
                    Cancel();
                }
                return false;
            }
            const bool reset = event == Transition::Reset;
            if (!reset && !loading) return false;
            const bool retire = reset || event == Transition::Loaded;
            if (retire) {
                Cancel();
                finished.clear();
                active = 0;
                ready = submit = rebind = {};
                servedReady = false;
                for (auto& [id, slot] : slots) {
                    slot.next = 0;
                    slot.composeRetries = 0;
                    slot.started = {};
                    slot.submitNextTry = {};
                    slot.waiting.clear();
                    // A reset can replace the entire form table, even if the
                    // allocator reuses addresses. Re-resolve every template.
                    if (reset) {
                        slot.token = 0;
                        slot.stage = Stage::Dormant;
                        continue;
                    }
                    // Loading can restore the on-disk flag on plugin-owned
                    // forms even when no actor 3D event is emitted for them.
                    if (!slot.token || slot.stage == Stage::Ready || slot.stage == Stage::Rebind)
                        slot.stage = Stage::Rebind;
                    else if (slot.stage != Stage::Disabled)
                        slot.stage = Stage::Dormant;
                    if (slot.stage == Stage::Rebind) Enqueue(id, slot);
                }
            }
            if (reset) {
                failures.clear();
                deferred.clear();
            } else {
                loading = false;
                for (const auto& [id, ref] : deferred) Observe(ref, true);
                deferred.clear();
                if (retire && submit.head != submit.tail) OrderLoadSubmissions();
            }
            return retire;
        }

        bool Pending() const noexcept
        {
            return !loading && !menuSuspended && (active || rebind.head || submit.head || ready.head);
        }

        bool Dispatchable() const noexcept { return !inFlight && Pending(); }
        bool HasPendingRebinds() const noexcept { return rebind.head != 0; }

        // Earliest time the pump should post work. Returns epoch when work is
        // ready now, or the earliest nextSample / submitNextTry when only
        // throttled material settles or blocked submissions remain.
        Clock::time_point NextDispatchTime(Clock::time_point now) const noexcept
        {
            if (!Dispatchable()) return Clock::time_point::max();
            if (active || rebind.head) return Clock::time_point{};
            auto earliest = Clock::time_point::max();
            if (submit.head) {
                const auto submitAt = slots.at(submit.head).submitNextTry;
                if (submitAt <= now) return Clock::time_point{};
                earliest = submitAt;
            }
            for (ID id = ready.head; id; id = slots.at(id).next) {
                for (const auto& req : slots.at(id).waiting) {
                    if (!req.bindMaterial || req.nextSample <= now) return Clock::time_point{};
                    if (req.nextSample < earliest) earliest = req.nextSample;
                }
            }
            return earliest;
        }

        // A new composition must wait for the previous publication. Once it
        // starts, a different, already published base can refresh while the engine works.
        static constexpr unsigned maxBatch = 4;
        static constexpr auto batchBudget = std::chrono::microseconds{ 500 };
        std::optional<Step> ContinueReady(Result result, unsigned completed, Clock::duration elapsed, Clock::time_point now)
        {
            if (completed >= maxBatch || elapsed >= batchBudget || loading || menuSuspended || inFlight) return {};
            if (active) {
                // Submission may share this drain with a ready actor, never
                // with its own poll. A ready actor on a later drain may be
                // followed by the poll it would otherwise delay by one post.
                if (result == Result::Submitted) {
                    if (const ID due = FindDueReady(now)) return Reserve(due);
                    return {};
                }
                if (result == Result::Applied && completed == 1 && slots.at(active).stage == Stage::Compose)
                    return TakeReady(now);
                return {};
            }
            if (result != Result::Applied && result != Result::Ready) return {};
            if (result == Result::Ready && submit.head && !rebind.head && completed + 1 < maxBatch &&
                (now == Clock::time_point::max() || slots.at(submit.head).submitNextTry <= now))
                return Reserve(submit.head);
            return TakeReady(now);
        }

        std::optional<Step> Continue(Result result, unsigned completed, Clock::duration elapsed)
        {
            return ContinueReady(result, completed, elapsed, Clock::time_point::max());
        }

        std::optional<Step> TakeReady(Clock::time_point now)
        {
            if (loading || menuSuspended || inFlight) return {};
            const bool submitDue = submit.head &&
                (now == Clock::time_point::max() || slots.at(submit.head).submitNextTry <= now);
            // A slow compositor must not delay actors whose textures are ready.
            // Alternate with polling so a stream of spawns cannot starve it.
            ID id = active ? active : rebind.head;
            if (!rebind.head && (!servedReady || (!active && !submitDue))) {
                if (const ID due = FindDueReady(now)) id = due;
            }
            if (!id && submitDue) id = submit.head;
            if (!id) return {};
            return Reserve(id);
        }

        std::optional<Step> Take()
        {
            return TakeReady(Clock::time_point::max());
        }

        bool Current(const Step& step) const noexcept { return inFlight && step.serial == inFlight; }
        std::uint64_t Generation() const noexcept { return generation; }
        bool Loading() const noexcept { return loading; }

        bool Finish(const Step& step, Result result, Clock::time_point now = Clock::now(),
                    std::uintptr_t replacement = 0)
        {
            if (!Current(step)) return false;
            auto& slot = slots.at(step.id);
            inFlight = 0;
            inFlightID = 0;
            const bool rerunForced = step.stage == Stage::Ready && observedForceRefresh;
            observedForceRefresh = false;
            switch (result) {
            case Result::Wait:
                if (step.stage == Stage::Submit) {
                    if (slot.started == Clock::time_point{}) slot.started = now;
                    slot.submitNextTry = now + std::chrono::milliseconds(50);
                }
                if (rerunForced) {
                    slot.waiting.front() = Request{ step.actor, 0, false, 0, now };
                } else if (step.bindMaterial) {
                    if (now >= step.nextSample) {
                        slot.waiting.front().nextSample = now + std::chrono::milliseconds(50);
                    }
                    RotateWaitingFront(slot);
                }
                break;
            case Result::Submitted:
                slot.stage = Stage::Compose;
                slot.started = now;
                slot.submitNextTry = {};
                active = step.id;
                break;
            case Result::Finalized:
                slot.stage = Stage::Publish;
                slot.started = now;
                break;
            case Result::Ready:
                slot.stage = Stage::Ready;
                slot.composeRetries = 0;
                slot.submitNextTry = {};
                if (step.stage == Stage::Rebind && !step.configuredToken) {
                    slot.token = replacement;
                    if (!replacement) {
                        slot.stage = Stage::Disabled;
                        slot.waiting.clear();
                    } else if (slot.layers) {
                        slot.stage = slot.waiting.empty() ? Stage::Dormant : Stage::Submit;
                    }
                }
                if (active == step.id) active = 0;
                break;
            case Result::Disable:
                slot.stage = Stage::Disabled;
                slot.submitNextTry = {};
                slot.waiting.clear();
                if (active == step.id) active = 0;
                break;
            case Result::Unloaded:
                // An unloaded actor is still eligible on its next 3D event.
                if (rerunForced) {
                    slot.waiting.front() = Request{ step.actor, 0, false, 0, now };
                } else if (!observedAgain) {
                    slot.waiting.pop_front();
                }
                break;
            case Result::Refreshed:
                if (rerunForced) {
                    slot.waiting.front() = Request{ step.actor, 0, false, 0, now };
                } else {
                    slot.waiting.front().bindMaterial = true;
                    slot.waiting.front().started = now;
                    RotateWaitingFront(slot);
                }
                break;
            case Result::Settling:
                if (rerunForced) {
                    slot.waiting.front() = Request{ step.actor, 0, false, 0, now };
                } else {
                    slot.waiting.front().previousFace = step.previousFace;
                    slot.waiting.front().firstSeen = now;
                    slot.waiting.front().nextSample = now + std::chrono::milliseconds(50);
                    RotateWaitingFront(slot);
                }
                break;
            case Result::Retry:
                if (step.stage == Stage::Compose || step.stage == Stage::Publish) {
                    if (active == step.id) active = 0;
                    slot.started = {};
                    slot.submitNextTry = {};
                    if (++slot.composeRetries < maxAttempts) {
                        slot.stage = Stage::Submit;
                    } else {
                        slot.stage = Stage::Disabled;
                        slot.waiting.clear();
                    }
                    break;
                }
                if (++slot.waiting.front().failures < maxAttempts) break;
                result = Result::Rejected;
                [[fallthrough]];
            case Result::Rejected:
            case Result::Applied:
                if (result == Result::Applied && rerunForced) {
                    slot.waiting.front() = Request{ step.actor, 0, false, 0, now };
                    break;
                }
                finished.insert_or_assign(step.actor.ref, Receipt{ step.actor, result });
                slot.waiting.pop_front();
                break;
            }
            // Reserve the head until completion so a dropped post or
            // refused load needs no list repair. Rotate after serving an actor.
            if (step.stage == Stage::Submit && slot.stage != Stage::Submit) Pop(submit, slot);
            if (step.stage == Stage::Rebind && slot.stage != Stage::Rebind) Pop(rebind, slot);
            if (step.stage == Stage::Ready) Pop(ready, slot);
            if ((slot.stage == Stage::Ready && !slot.waiting.empty()) ||
                ((step.stage == Stage::Rebind || step.stage == Stage::Compose || step.stage == Stage::Publish) &&
                 slot.stage == Stage::Submit)) Enqueue(step.id, slot);
            return true;
        }

        // A refused post is not a compositor poll or an application attempt.
        void Drop(const Step& step) noexcept { if (Current(step)) { inFlight = 0; inFlightID = 0; } }

        std::optional<Result> Outcome(const Binding& actor) const
        {
            const auto it = finished.find(actor.ref);
            if (it != finished.end() && it->second.actor == actor) return it->second.result;
            return {};
        }

        static constexpr unsigned maxAttempts = 3;

    private:
        // Locate the first ready template due at or before `now` and promote it
        // to ready.head so Finish()'s Pop(ready, slot) invariant stays intact.
        ID FindDueReady(Clock::time_point now) noexcept
        {
            if (!ready.head) return 0;
            if (now == Clock::time_point::max()) return ready.head;
            if (PromoteDueRequest(slots.at(ready.head), now)) return ready.head;
            ID prev = ready.head;
            ID curr = slots.at(prev).next;
            while (curr) {
                auto& slot = slots.at(curr);
                if (PromoteDueRequest(slot, now)) {
                    slots.at(prev).next = slot.next;
                    if (ready.tail == curr) ready.tail = prev;
                    slot.next = ready.head;
                    ready.head = curr;
                    return curr;
                }
                prev = curr;
                curr = slot.next;
            }
            return 0;
        }

        Step Reserve(ID id)
        {
            auto& slot = slots.at(id);
            servedReady = slot.stage == Stage::Ready;
            Step step{ ++sequence, id, slot.token, slot.stage };
            step.started = slot.started;
            step.attempt = slot.composeRetries + 1;
            if (servedReady) {
                step.actor = slot.waiting.front().actor;
                step.attempt = slot.waiting.front().failures + 1;
                step.bindMaterial = slot.waiting.front().bindMaterial;
                step.previousFace = slot.waiting.front().previousFace;
                step.firstSeen = slot.waiting.front().firstSeen;
                step.nextSample = slot.waiting.front().nextSample;
                step.started = slot.waiting.front().started;
            }
            inFlight = step.serial;
            inFlightID = id;
            checking = step.actor;
            observedAgain = false;
            observedForceRefresh = false;
            return step;
        }

        void Cancel() noexcept { ++generation; inFlight = 0; inFlightID = 0; observedForceRefresh = false; }
        struct Request
        {
            Binding actor;
            unsigned failures{};
            bool bindMaterial{};
            std::uintptr_t previousFace{};
            Clock::time_point started{};
            Clock::time_point firstSeen{};
            Clock::time_point nextSample{};
        };
        struct Receipt { Binding actor; Result result; };
        struct Slot
        {
            Stage stage{};
            ID next{};
            std::uintptr_t token{};
            std::size_t layers{};
            std::deque<Request> waiting;
            Clock::time_point started{};
            Clock::time_point submitNextTry{};
            unsigned composeRetries{};
        };

        // Each configured form belongs to at most one FIFO. Link by stable
        // nonzero form ID, so moves, map rehashes and plan copies stay safe.
        struct Queue { ID head{}, tail{}; };
        Queue ready, submit, rebind;

        // The first readiness check after loading often arrives late.
        // Give that interval to the most layered template in the load.
        // Leave later arrivals, retries and actor order within a base alone.
        void OrderLoadSubmissions()
        {
            std::vector<ID> ids;
            for (ID id = submit.head; id; id = slots.at(id).next) ids.push_back(id);
            std::sort(ids.begin(), ids.end(), [this](ID a, ID b) {
                const auto left = slots.at(a).layers;
                const auto right = slots.at(b).layers;
                return left != right ? left > right : a < b;
            });
            submit = {};
            for (ID id : ids) {
                auto& slot = slots.at(id);
                slot.next = 0;
                Enqueue(id, slot);
            }
        }

        static void RotateWaitingFront(Slot& slot) noexcept
        {
            if (slot.waiting.size() > 1) {
                std::rotate(slot.waiting.begin(), slot.waiting.begin() + 1, slot.waiting.end());
            }
        }

        // Promote the first due request within `slot.waiting` to front() so a
        // settling material bind cannot head-of-line block other clones sharing
        // the same template.
        static bool PromoteDueRequest(Slot& slot, Clock::time_point now) noexcept
        {
            if (slot.waiting.empty()) return false;
            if (now == Clock::time_point::max()) return true;
            const auto due = [now](const Request& req) noexcept {
                return !req.bindMaterial || req.nextSample <= now;
            };
            if (due(slot.waiting.front())) return true;
            for (auto it = slot.waiting.begin() + 1; it != slot.waiting.end(); ++it) {
                if (due(*it)) {
                    std::rotate(slot.waiting.begin(), it, it + 1);
                    return true;
                }
            }
            return false;
        }

        void Enqueue(ID id, Slot& slot)
        {
            auto& queue = slot.stage == Stage::Ready ? ready : slot.stage == Stage::Submit ? submit : rebind;
            if (queue.tail) slots.at(queue.tail).next = id;
            else queue.head = id;
            queue.tail = id;
        }

        static void Pop(Queue& queue, Slot& slot) noexcept
        {
            queue.head = slot.next;
            if (!queue.head) queue.tail = 0;
            slot.next = 0;
        }

        void UnlinkFrom(Queue& queue, ID target) noexcept
        {
            if (!queue.head) return;
            if (queue.head == target) {
                Pop(queue, slots.at(target));
                return;
            }
            ID prev = queue.head;
            ID curr = slots.at(prev).next;
            while (curr) {
                if (curr == target) {
                    auto& slot = slots.at(curr);
                    slots.at(prev).next = slot.next;
                    if (queue.tail == curr) queue.tail = prev;
                    slot.next = 0;
                    return;
                }
                prev = curr;
                curr = slots.at(curr).next;
            }
        }

        bool UnlinkAndClear(ID id)
        {
            bool detachedActive = false;
            if (slots.contains(id)) {
                UnlinkFrom(ready, id);
                UnlinkFrom(submit, id);
                UnlinkFrom(rebind, id);
                if (active == id) {
                    active = 0;
                    detachedActive = true;
                }
                if (inFlight && (inFlightID == id || checking.configured == id)) {
                    Cancel();
                } else if (detachedActive && inFlight) {
                    Cancel();
                }
            }
            std::erase_if(finished, [id](const auto& pair) { return pair.second.actor.configured == id; });
            std::erase_if(deferred, [id](const auto& pair) { return pair.second.configured == id; });
            return detachedActive;
        }

        std::unordered_map<ID, AppearanceError> failures;
        std::unordered_map<ID, Slot> slots;
        std::unordered_map<ID, Binding> deferred;
        std::unordered_map<ID, Receipt> finished;
        Binding checking{};
        std::uint64_t sequence{}, inFlight{}, generation{};
        ID active{}, inFlightID{};
        Clock::time_point suspendedAt{};
        bool observedAgain{}, observedForceRefresh{}, servedReady{}, loading{}, menuSuspended{};
    };
}
