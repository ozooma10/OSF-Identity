#pragma once

#include <chrono>
#include <cstdint>
#include <deque>
#include <optional>
#include <unordered_map>

namespace Runtime
{
    enum class Application { Applied, Rejected, Retry };

    // Engine-free scheduler. The caller serializes access. Tokens are equality
    // checks against fresh lookups, never addresses to dereference.
    class OverlayPlan
    {
    public:
        using ID = std::uint32_t;
        using Clock = std::chrono::steady_clock;
        enum class Stage { Dormant, Submit, Compose, Publish, Rebind, Ready, Disabled };
        enum class Result { Wait, Submitted, Finalized, Ready, Applied, Unloaded, Retry, Rejected, Disable };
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
            bool barrierArmed{};

            bool Expired(Clock::time_point now) const noexcept
            {
                return now - started >= std::chrono::seconds(30);
            }
        };

        void Add(ID id, std::uintptr_t token, bool needsComposite)
        {
            auto& slot = slots[id];
            slot.token = token;
            slot.stage = needsComposite ? Stage::Dormant : Stage::Ready;
        }

        bool Observe(const Binding& actor)
        {
            auto it = slots.find(actor.configured);
            if (it == slots.end() || it->second.stage == Stage::Disabled) return false;
            if (loading) {
                return deferred.insert_or_assign(actor.ref, actor).second;
            }
            auto& slot = it->second;
            if (slot.stage == Stage::Ready && actor.configured == actor.base) return false;
            if (const auto seen = finished.find(actor.ref); seen != finished.end() && seen->second.actor == actor)
                return false;
            if (inFlight && checking == actor) {
                // A new 3D event can race the unloaded check. Remember it
                // only until that check finishes. Self-refreshes coalesce.
                observedAgain = true;
                return false;
            }
            for (const auto& pending : slot.waiting) {
                if (pending.actor == actor) return false;
            }
            slot.waiting.push_back({ actor });
            if (slot.stage == Stage::Dormant) slot.stage = Stage::Submit;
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
                for (auto& [id, slot] : slots) {
                    slot.waiting.clear();
                    // Loading can restore the on-disk flag on plugin-owned
                    // forms even when no actor 3D event is emitted for them.
                    if (slot.stage == Stage::Ready || slot.stage == Stage::Rebind)
                        slot.stage = reset ? Stage::Ready : Stage::Rebind;
                    else if (slot.stage != Stage::Disabled)
                        slot.stage = Stage::Dormant;
                }
            }
            if (reset) {
                deferred.clear();
            } else {
                loading = false;
                for (const auto& [id, ref] : deferred) Observe(ref);
                deferred.clear();
            }
            return retire;
        }

        bool Pending() const noexcept
        {
            if (loading) return false;
            if (active) return true;
            for (const auto& [id, slot] : slots) {
                if (slot.stage == Stage::Rebind || !slot.waiting.empty()) return true;
            }
            return false;
        }

        std::optional<Step> Take()
        {
            if (loading || inFlight) return {};
            // A slow compositor must not delay actors whose textures are ready.
            // Alternate with polling so a stream of spawns cannot starve it.
            ID id = active;
            if (!active || !servedReady) {
                ID ready{}, submit{};
                for (const auto& [candidate, slot] : slots) {
                    if (!active && slot.stage == Stage::Rebind) {
                        id = candidate;
                        break;
                    }
                    if (!ready && slot.stage == Stage::Ready && !slot.waiting.empty()) ready = candidate;
                    if (!submit && slot.stage == Stage::Submit) submit = candidate;
                }
                if (active && ready) id = ready;
                if (!id) id = ready && (!servedReady || !submit) ? ready : submit;
            }
            if (!id) return {};
            auto& slot = slots.at(id);
            servedReady = slot.stage == Stage::Ready;
            Step step{ ++sequence, id, slot.token, slot.stage };
            step.started = slot.started;
            step.barrierArmed = slot.barrierArmed;
            if (servedReady) {
                step.actor = slot.waiting.front().actor;
                step.attempt = slot.waiting.front().failures + 1;
            }
            inFlight = step.serial;
            checking = step.actor;
            observedAgain = false;
            return step;
        }

        bool Current(const Step& step) const noexcept { return inFlight && step.serial == inFlight; }
        std::uint64_t Generation() const noexcept { return generation; }
        bool Loading() const noexcept { return loading; }

        bool Finish(const Step& step, Result result, Clock::time_point now = Clock::now())
        {
            if (!Current(step)) return false;
            auto& slot = slots.at(step.id);
            inFlight = 0;
            switch (result) {
            case Result::Wait:
                if (slot.stage == Stage::Publish) slot.barrierArmed = true;
                break;
            case Result::Submitted:
                slot.stage = Stage::Compose;
                slot.started = now;
                active = step.id;
                break;
            case Result::Finalized:
                slot.stage = Stage::Publish;
                slot.barrierArmed = false;
                slot.started = now;
                break;
            case Result::Ready:
                slot.stage = Stage::Ready;
                active = 0;
                break;
            case Result::Disable:
                slot.stage = Stage::Disabled;
                slot.waiting.clear();
                if (active == step.id) active = 0;
                break;
            case Result::Unloaded:
                // An unloaded actor is still eligible on its next 3D event.
                if (!observedAgain) slot.waiting.pop_front();
                break;
            case Result::Retry:
                if (++slot.waiting.front().failures < maxAttempts) break;
                result = Result::Rejected;
                [[fallthrough]];
            case Result::Rejected:
            case Result::Applied:
                finished.insert_or_assign(step.actor.ref, Receipt{ step.actor, result });
                slot.waiting.pop_front();
                break;
            }
            return true;
        }

        // A refused post is not a compositor poll or an application attempt.
        void Drop(const Step& step) noexcept { if (Current(step)) inFlight = 0; }

        std::optional<Result> Outcome(const Binding& actor) const
        {
            const auto it = finished.find(actor.ref);
            if (it != finished.end() && it->second.actor == actor) return it->second.result;
            return {};
        }

        static constexpr unsigned maxAttempts = 3;

    private:
        void Cancel() noexcept { ++generation; inFlight = 0; }
        struct Request { Binding actor; unsigned failures{}; };
        struct Receipt { Binding actor; Result result; };
        struct Slot
        {
            Stage stage{};
            std::uintptr_t token{};
            std::deque<Request> waiting;
            Clock::time_point started{};
            bool barrierArmed{};
        };

        std::unordered_map<ID, Slot> slots;
        std::unordered_map<ID, Binding> deferred;
        std::unordered_map<ID, Receipt> finished;
        Binding checking{};
        std::uint64_t sequence{}, inFlight{}, generation{};
        ID active{};
        bool observedAgain{}, servedReady{}, loading{};
    };
}
