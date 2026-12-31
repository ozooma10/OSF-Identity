#include "Config/Config.h"
#include "Config/RuntimeFormID.h"
#include "Runtime/GeneratedFaceFlags.h"
#include "Runtime/OverlayPlan.h"
#include "Runtime/PublicationTicket.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <ranges>
#include <stdexcept>
#include <string_view>

namespace
{
    std::size_t g_failed = 0;

    void Check(const bool a_condition, const char* a_name)
    {
        std::cout << (a_condition ? "PASS " : "FAIL ") << a_name << '\n';
        if (!a_condition) {
            ++g_failed;
        }
    }

    void Write(const std::filesystem::path& a_path,
               const std::string_view a_text = "fixture")
    {
        std::filesystem::create_directories(a_path.parent_path());
        std::ofstream stream{ a_path, std::ios::binary };
        stream.write(a_text.data(), static_cast<std::streamsize>(a_text.size()));
        if (!stream) {
            throw std::runtime_error{ "could not write test fixture" };
        }
    }

    void CreateDirectory(const std::filesystem::path& a_path)
    {
        std::error_code ec;
        std::filesystem::create_directories(a_path, ec);
        if (ec) {
            throw std::runtime_error{ "could not create test directory: " +
                                      ec.message() };
        }
    }

    [[nodiscard]] bool HasIssue(const Config::DiscoveryResult& a_result,
                                const std::string_view a_code)
    {
        return std::ranges::any_of(a_result.issues, [&](const auto& a_issue) {
            return a_issue.code == a_code;
        });
    }

    [[nodiscard]] std::size_t CountIssues(
        const Config::DiscoveryResult& a_result,
        const std::string_view a_code)
    {
        return static_cast<std::size_t>(std::ranges::count_if(
            a_result.issues, [&](const auto& a_issue) {
                return a_issue.code == a_code;
            }));
    }

    [[nodiscard]] const Config::Pack* FindPack(
        const Config::DiscoveryResult& a_result,
        const std::string_view a_id)
    {
        const auto found = std::ranges::find_if(
            a_result.packs, [&](const auto& a_pack) {
                return a_pack.id == a_id;
            });
        return found == a_result.packs.end() ? nullptr : &*found;
    }
}

int main()
{
    {
        using Plan = Runtime::OverlayPlan;
        using R = Plan::Result;
        using T = Plan::Transition;
        using S = Plan::Stage;
        Plan plan;
        const Plan::Binding clone{ 11, 0xFF001111, 1, 10, 20 };
        const Plan::Binding next{ 12, 0xFF001112, 2, 30, 40 };
        const Plan::Binding third{ 13, 0xFF001113, 3, 50, 60 };
        const auto take = [&] { return plan.Take().value(); };
        plan.Add(1, 101, true);
        plan.Add(2, 102, false);
        plan.Add(3, 103, true);
        Check(plan.Observe(clone) && !plan.Observe(clone), "duplicate 3D coalesced");
        auto step = take();
        Check(step.stage == S::Submit && !plan.Take(), "only one actor task dispatched");
        plan.Drop(step);
        Check(!plan.Finish(step, R::Submitted) && plan.Pending(), "dropped step cannot complete");
        const auto start = Plan::Clock::now();
        plan.Finish(take(), R::Submitted, start);
        step = take();
        Check(step.stage == S::Compose && !step.Expired(start + std::chrono::seconds(29)) &&
              step.Expired(start + std::chrono::seconds(30)), "composition deadline");
        plan.Finish(step, R::Finalized, start);
        step = take();
        Check(step.stage == S::Publish && !step.Expired(start + std::chrono::seconds(29)) &&
              step.Expired(start + std::chrono::seconds(30)), "publication stage enforces commit deadline");
        plan.Finish(step, R::Wait);
        step = take();
        Check(step.stage == S::Publish, "waiting publish stays in Publish without bypassing barrier");
        plan.Finish(step, R::Wait);
        step = take();
        Check(step.stage == S::Publish, "repeated publish waits still require renderer commit");
        plan.Finish(step, R::Ready);
        plan.Finish(take(), R::Unloaded);
        Check(!plan.Pending() && !plan.Outcome(clone) && plan.Observe(clone), "unloaded clone eligible on return");
        step = take();
        Check(step.stage == S::Ready && step.attempt == 1, "reentry reuses published template");
        plan.Observe(clone);
        plan.Finish(step, R::Unloaded);
        Check(plan.Pending() && !plan.Outcome(clone), "3D event during unload check survives");
        step = take();
        plan.Finish(step, R::Retry);
        Check(!plan.Outcome(clone) && plan.Pending(), "failed clone not marked complete");
        step = take();
        Check(step.attempt == 2, "transient failure retried");
        plan.Observe(clone);
        plan.Finish(step, R::Applied);
        Check(!plan.Pending(), "own refresh event does not repeat a completed application");
        Check(plan.Outcome(clone) == R::Applied && !plan.Observe(clone), "success coalesces later event");
        plan.Observe(next);
        step = take();
        plan.TransitionWorld(T::BeginLoad);
        Check(!plan.Current(step) && !plan.Take(), "load suspends dispatch and fences old callback");
        plan.TransitionWorld(T::Refused);
        Check(plan.Outcome(clone) == R::Applied && plan.Pending(), "refused load preserves pending work and receipts");
        step = take();
        plan.Finish(step, R::Rejected);
        Check(plan.Outcome(next) == R::Rejected && !plan.Pending(), "rejection is terminal and distinct from success");
        auto replacement = next;
        ++replacement.baseToken;
        Check(plan.Observe(replacement), "new base token retries same ID");
        for (unsigned i = 0; i < Plan::maxAttempts; ++i) plan.Finish(take(), R::Retry);
        Check(plan.Outcome(replacement) == R::Rejected && !plan.Pending(), "transient retries bounded");
        plan.TransitionWorld(T::BeginLoad);
        plan.TransitionWorld(T::Reset);
        plan.Observe(clone);
        Check(plan.Loading() && !plan.Take(), "reset during load preserves suspension");
        plan.TransitionWorld(T::Loaded);
        unsigned rebound{};
        while ((step = take()).stage == S::Rebind) {
            rebound |= 1u << step.id;
            Check(!step.configuredToken, "reset invalidates all configured form tokens");
            plan.Finish(step, R::Ready, Plan::Clock::now(), step.id + 200);
        }
        Check(rebound == 14 && step.stage == S::Submit && step.configuredToken == 201,
              "reset rebuilds dormant and ready templates and recomposes only observed bases");
        plan.Finish(step, R::Ready);
        step = take();
        Check(!plan.Outcome(clone) && step.actor == clone, "new-world event survives reuse of identical IDs and addresses");
        plan.TransitionWorld(T::Reset);
        Check(!plan.Pending() && !plan.Loading(), "standalone reset retires old work");
        plan.Observe(third);
        auto fresh = take();
        plan.Drop(step);
        Check(plan.Current(fresh) && !plan.Finish(step, R::Applied), "retired task cannot release new owner");
        Check(fresh.stage == S::Rebind, "first encounter after standalone reset must rebuild");
        plan.Finish(fresh, R::Ready, Plan::Clock::now(), 303);
        plan.Observe(next);
        plan.Finish(take(), R::Ready, Plan::Clock::now(), 302);
        fresh = take();
        if (fresh.stage == S::Ready) {
            plan.Drop(fresh);
            fresh = take();
        }
        Check(fresh.stage == S::Submit, "rebuilt template submits fresh work");
        plan.Finish(fresh, R::Submitted);
        step = take();
        Check(step.id == 2 && step.stage == S::Ready, "ready clone can bypass a stalled composite");
        plan.Finish(step, R::Applied);
        plan.Finish(take(), R::Disable);
        Check(!plan.Observe(third) && plan.Observe(clone) && take().id == 1, "isolated failure leaves unrelated bases usable");
        plan.TransitionWorld(T::Reset);
        plan.Add(3, 103, true);
        plan.Observe(third);
        plan.Finish(take(), R::Submitted);
        const auto poll = take();
        plan.TransitionWorld(T::BeginLoad);
        plan.TransitionWorld(T::Reset);
        plan.Observe(third);
        plan.TransitionWorld(T::Loaded);
        while ((fresh = take()).stage == S::Rebind) plan.Finish(fresh, R::Ready, Plan::Clock::now(), 100 + fresh.id);
        Check(!plan.Finish(poll, R::Finalized) && fresh.stage == S::Submit && plan.Current(fresh),
              "reset discards pending composition and its stale result");
        plan.Finish(fresh, R::Submitted);
        plan.TransitionWorld(T::BeginLoad);
        plan.TransitionWorld(T::Refused);
        Check(take().stage == S::Compose, "refusal keeps the original composition alive");
    }
    {
        using Plan = Runtime::OverlayPlan;
        using R = Plan::Result;
        Plan plan;
        const Plan::Binding actor{ 8, 88, 1, 10, 20 };
        const Plan::Binding direct{ 9, 1, 1, 30, 40 };
        plan.Add(1, 101, 8);
        plan.Observe(actor, true);
        const auto take = [&] { return plan.Take().value(); };
        for (auto result : { R::Submitted, R::Finalized, R::Ready }) plan.Finish(take(), result);
        auto step = take();
        const auto now = Plan::Clock::now();
        plan.Finish(step, R::Refreshed, now);
        Check(!plan.Outcome(actor) && !plan.Observe(actor, true), "refresh waits for material and coalesces 3D");
        step = take();
        step.previousFace = 42;
        plan.Finish(step, R::Settling, now);
        step = take();
        const auto later = now + std::chrono::milliseconds(400);
        Check(step.bindMaterial && !step.FaceReady(0, later) && !step.FaceReady(42, now) &&
              !step.FaceReady(43, later) && step.FaceReady(42, later),
              "wait for a stable face and recheck its identity after refresh");
        plan.Finish(step, R::Wait);
        plan.Finish(take(), R::Applied);
        Check(plan.Observe(actor, true) && plan.Observe(direct, true), "new 3D reuses published template");
        step = take();
        Check(step.bindMaterial && step.previousFace == 0, "returning actor only needs a material");
        plan.Finish(step, R::Unloaded);
        step = take();
        Check(step.bindMaterial && step.actor == direct, "direct spawns also receive a material");
        plan.TransitionWorld(Plan::Transition::BeginLoad);
        Check(!plan.Finish(step, R::Applied), "retired material work cannot complete");
        plan.TransitionWorld(Plan::Transition::Loaded);
        step = take();
        Check(step.stage == Plan::Stage::Rebind && step.id == direct.configured && step.configuredToken == 101,
            "loading a different cell rebinds the published base without an actor event");
        plan.Finish(step, R::Ready);
        Check(!plan.Pending(), "off-screen rebind reuses textures without submitting or refreshing");
        plan.TransitionWorld(Plan::Transition::BeginLoad);
        plan.Observe(direct, true);
        plan.TransitionWorld(Plan::Transition::Loaded);
        step = take();
        Check(step.stage == Plan::Stage::Rebind, "returning save rebinds the base before servicing its actor");
        plan.Finish(step, R::Ready);
        step = take();
        Check(step.stage == Plan::Stage::Ready && step.actor == direct && !step.bindMaterial,
            "an actor loaded before rebind gets a full refresh");
    }
    {
        using Plan = Runtime::OverlayPlan;
        using R = Plan::Result;
        using S = Plan::Stage;
        Plan plan;
        const Plan::Binding settling{ 21, 21, 1, 210, 210 };
        const Plan::Binding immediate{ 22, 0xFF000022, 2, 220, 221 };
        plan.Add(1, 101, 4);
        plan.Add(2, 102, 0);
        plan.Observe(settling, true);
        const auto t0 = Plan::Clock::now();
        for (auto result : { R::Submitted, R::Finalized, R::Ready }) plan.Finish(plan.TakeReady(t0).value(), result, t0);
        auto step = plan.TakeReady(t0).value();
        plan.Finish(step, R::Refreshed, t0);
        step = plan.TakeReady(t0).value();
        step.previousFace = 77;
        plan.Finish(step, R::Settling, t0);
        const auto wake = t0 + std::chrono::milliseconds(50);
        Check(!plan.TakeReady(t0 + std::chrono::milliseconds(10)) && plan.NextDispatchTime(t0) == wake,
            "settling material sleeps pump until nextSample instead of spinning");
        plan.Observe(immediate, true);
        Check(plan.NextDispatchTime(t0) == Plan::Clock::time_point{},
            "new ready actor wakes pump immediately past a sleeping material");
        step = plan.TakeReady(t0 + std::chrono::milliseconds(10)).value();
        Check(step.id == 2 && step.stage == S::Ready && !step.bindMaterial,
            "ready actor promotes past sleeping material without breaking queue pop");
        plan.Finish(step, R::Applied, t0 + std::chrono::milliseconds(10));
        Check(!plan.ContinueReady(R::Applied, 1, std::chrono::microseconds(10), t0 + std::chrono::milliseconds(10)) &&
              plan.NextDispatchTime(t0 + std::chrono::milliseconds(10)) == wake,
            "continuation yields when only sleeping material remains");
        step = plan.TakeReady(wake).value();
        Check(step.id == 1 && step.bindMaterial && step.previousFace == 77,
            "sleeping material wakes cleanly once nextSample elapses");
        plan.Finish(step, R::Applied, wake);
        Check(!plan.Pending(), "material throttle queue drains cleanly");

        // Same-template clones must not head-of-line block behind an earlier clone's
        // 400 ms material settle timer.
        const Plan::Binding cloneA{ 31, 0xFF000031, 1, 310, 311 };
        const Plan::Binding cloneB{ 32, 0xFF000032, 1, 320, 321 };
        plan.Observe(cloneA, true);
        plan.Observe(cloneB, true);
        step = plan.TakeReady(wake).value();
        Check(step.actor == cloneA && !step.bindMaterial, "first shared-template clone refreshes first");
        plan.Finish(step, R::Refreshed, wake);
        step = plan.TakeReady(wake).value();
        Check(step.actor == cloneB && !step.bindMaterial,
            "second shared-template clone refreshes immediately while first awaits material");
        plan.Finish(step, R::Refreshed, wake);
        step = plan.TakeReady(wake).value();
        Check(step.actor == cloneA && step.bindMaterial, "first clone begins settling after queue rotates");
        step.previousFace = 101;
        plan.Finish(step, R::Settling, wake);
        step = plan.TakeReady(wake).value();
        Check(step.actor == cloneB && step.bindMaterial, "second clone begins settling without waiting 50ms for first");
        step.previousFace = 102;
        plan.Finish(step, R::Settling, wake);
        Check(!plan.TakeReady(wake + std::chrono::milliseconds(10)) &&
              plan.NextDispatchTime(wake) == wake + std::chrono::milliseconds(50),
            "pump sleeps once all shared-template clones are settling");
        const auto wake2 = wake + std::chrono::milliseconds(50);
        plan.Finish(plan.TakeReady(wake2).value(), R::Applied, wake2);
        plan.Finish(plan.TakeReady(wake2).value(), R::Applied, wake2);
        Check(!plan.Pending(), "shared-template settling clones drain cleanly");
    }
    {
        using Plan = Runtime::OverlayPlan;
        using R = Plan::Result;
        using S = Plan::Stage;
        using T = Plan::Transition;
        using namespace std::chrono_literals;
        Plan plan;
        plan.Add(1, 101, false);
        plan.Add(2, 102, false);
        for (unsigned i = 1; i <= 8; ++i)
            plan.Observe({ i, 0xFF000000 + i, i == 8 ? 2u : 1u, i, i });
        auto s = plan.Take().value();
        Check(s.id == 1 && plan.Pending() && !plan.Dispatchable(), "reserved work sleeps the pump");
        plan.Drop(s);
        Check(plan.Dispatchable(), "drop wakes the pump");
        s = plan.Take().value();
        plan.Finish(s, R::Applied);
        s = plan.Continue(R::Applied, 1, 100us).value();
        Check(s.id == 2 && s.actor.ref == 8, "ready bases rotate before a busy template repeats");
        plan.Finish(s, R::Applied);
        Check(!plan.Continue(R::Applied, 2, 500us) && plan.Dispatchable(), "time budget defers remaining work");
        for (unsigned i = 1; i <= 4; ++i) {
            s = (i == 1 ? plan.Take() : plan.Continue(R::Applied, i-1, 1us)).value();
            Check(s.actor.ref == i+1, "batch preserves actor order");
            plan.Finish(s, R::Applied);
        }
        Check(!plan.Continue(R::Applied, 4, 1us) && plan.Dispatchable(), "batch stops at step cap");
        s = plan.Take().value();
        plan.Finish(s, R::Retry);
        Check(!plan.Continue(R::Retry, 1, 1us) && plan.Dispatchable(), "retry needs a new dispatch");
        s = plan.Take().value();
        plan.Finish(s, R::Applied);
        const auto retired = plan.Continue(R::Applied, 1, 10us).value();
        plan.TransitionWorld(T::BeginLoad);
        Check(!plan.Current(retired) && !plan.Dispatchable(), "load fences reserved continuation");
        plan.TransitionWorld(T::Refused);
        auto fresh = plan.Take().value();
        plan.Drop(retired);
        Check(fresh.actor == retired.actor && plan.Current(fresh), "refusal reoffers the reserved actor once");
        plan.Finish(fresh, R::Applied);
        Check(!plan.Pending(), "ready queues drained");

        plan.Add(3, 103, true);
        plan.Add(4, 104, true);
        plan.Observe({ 9, 91, 3, 90, 91 });
        plan.Observe({ 10, 101, 4, 100, 101 });
        s = plan.Take().value();
        plan.Finish(s, R::Submitted);
        Check(s.id == 3 && !plan.Continue(R::Submitted, 1, 1us), "submit FIFO yields before polling");
        plan.Finish(plan.Take().value(), R::Finalized);
        Check(!plan.Continue(R::Finalized, 1, 1us), "no inline publication after finalization");
        plan.Finish(plan.Take().value(), R::Wait);
        Check(!plan.Continue(R::Wait, 1, 1us), "barrier advances only on a later dispatch");
        plan.Finish(plan.Take().value(), R::Ready);
        s = plan.Continue(R::Ready, 1, 10us).value();
        Check(s.stage == S::Submit && s.id == 4, "start the next composition only after publication");
        auto deferred = plan;
        deferred.Finish(s, R::Submitted);
        Check(!deferred.Continue(R::Submitted, 2, 500us), "expensive submission yields");
        auto refresh = deferred.Take().value();
        Check(refresh.stage == S::Ready && refresh.id == 3, "deferred refresh keeps precedence");
        deferred.Finish(refresh, R::Applied);
        auto poll = deferred.Continue(R::Applied, 1, 100us).value();
        Check(poll.stage == S::Compose && poll.id == 4, "later refresh can share the next poll");
        deferred.TransitionWorld(T::BeginLoad);
        Check(!deferred.Current(poll) && !deferred.Take(), "load fences a continuation");
        deferred.TransitionWorld(T::Refused);
        Check(deferred.Take()->stage == S::Compose, "refusal resumes the same composition");
        auto refused = plan;
        refused.Finish(s, R::Wait);
        Check(refused.Take()->id == 3, "busy compositor cannot starve a published actor");
        plan.Finish(s, R::Submitted);
        s = plan.Continue(R::Submitted, 2, 250us).value();
        Check(s.stage == S::Ready && s.id == 3, "published actor refresh overlaps the next wait");
        plan.Finish(s, R::Applied);
        Check(!plan.Continue(R::Applied, 3, 300us), "never poll a new job in its submission callback");
        s = plan.Take().value();
        Check(s.stage == S::Compose && s.id == 4, "later dispatch polls the successor");
        plan.Finish(s, R::Disable);
        Check(!plan.Pending(), "disabled submission leaves no queued slot");
    }
    {
        using Plan = Runtime::OverlayPlan;
        using R = Plan::Result;
        using S = Plan::Stage;
        using T = Plan::Transition;
        for (bool reverse : { false, true }) {
            Plan plan;
            plan.Add(1, 101, 2);
            plan.Add(2, 102, 9);
            plan.Add(3, 103, 15);
            plan.Add(4, 104, 9);
            plan.Add(5, 105, 20);
            plan.Add(6, 106, 0);
            plan.TransitionWorld(T::BeginLoad);
            for (unsigned i = 1; i <= 4; ++i) {
                const auto id = reverse ? 5 - i : i;
                plan.Observe({ id, id, id, id, id });
            }
            plan.Observe({ 7, 77, 3, 7, 77 });
            Check(!plan.Dispatchable() && !plan.Take(), "initial wave stays suspended during load");
            Check(plan.TransitionWorld(T::Loaded) && plan.Dispatchable(), "accepted load can post immediately");
            auto first = plan.Take().value();
            Check(first.stage == S::Rebind && first.id == 6, "load ordering preserves rebind precedence");
            Check(!plan.TransitionWorld(T::Loaded) && !plan.Take() && plan.Current(first),
                "duplicate completion and pump cannot reserve twice");
            plan.Drop(first);
            Check(plan.Dispatchable() && plan.Take()->id == 6, "dropped load post remains available");
            plan.TransitionWorld(T::BeginLoad);
            plan.TransitionWorld(T::Refused);
            plan.Finish(plan.Take().value(), R::Ready);
            plan.Observe({ 5, 5, 5, 5, 5 });
            for (auto id : { 3u, 2u, 4u, 1u, 5u }) {
                const auto step = plan.Take().value();
                Check(step.id == id && step.stage == S::Submit, "descending layers then ID before live arrivals");
                plan.Finish(step, R::Disable);
            }
            Check(!plan.Pending(), "actors sharing one template submit once");
        }
    }
    {
        using Ticket = Runtime::PublicationTicket;
        const auto ticket = Ticket::Capture(19, 20, 100u);
        Check(ticket.Valid() &&
              !ticket.Committed(19, 100u) &&
              !ticket.Committed(19, 101u) &&
              !ticket.Committed(20, 100u),
            "publication requires both cursor consumption and StorageTable writeFrame advance");
        Check(ticket.Committed(20, 101u) && ticket.Committed(22, 105u),
            "committed update clears without stalling on later producer traffic");
        const auto concurrent = Ticket::Capture(19, 21, 100u);
        Check(concurrent.Valid() && !concurrent.Committed(20, 101u) && concurrent.Committed(21, 101u),
            "concurrent ring producer during finalization still yields a valid ticket");
        const auto wrappedCursor = Ticket::Capture(Ticket::kInvalidPosition - 1, 0, 100u);
        Check(wrappedCursor.Valid() &&
              !wrappedCursor.Committed(Ticket::kInvalidPosition - 1, 101u) &&
              wrappedCursor.Committed(0, 101u) &&
              wrappedCursor.Committed(1, 101u),
            "63-bit cursor wraparound commits cleanly");
        const auto wrappedFrame = Ticket::Capture(19, 20, 0xFFFFFFFFu);
        Check(wrappedFrame.Valid() &&
              !wrappedFrame.Committed(20, 0xFFFFFFFFu) &&
              wrappedFrame.Committed(20, 0u),
            "32-bit writeFrame wraparound commits cleanly");
        Check(!Ticket::Capture(19, 19, 100u).Valid() &&
              !Ticket::Capture(19, 20, std::nullopt).Valid() &&
              !Ticket::Capture(Ticket::kInvalidPosition, 1, 100u).Valid() &&
              !Ticket{}.Committed(20, 101u) &&
              !ticket.Committed(Ticket::kInvalidPosition, 101u) &&
              !ticket.Committed(20, std::nullopt) &&
              !ticket.Committed(1, 101u),
            "zero advance, missing writeFrame, sentinel and backward positions fail closed");
        const auto fence = Ticket::Fence(20, 100u);
        Check(fence.Valid() && !fence.Committed(19, 101u) && !fence.Committed(20, 100u) && fence.Committed(20, 101u),
            "fence replaces an unusable ticket and clears after the next full commit");
        Check(!Ticket::Fence(Ticket::kInvalidPosition, 100u).Valid() && !Ticket::Fence(20, std::nullopt).Valid(),
            "fence stays unusable until the renderer state is readable");
        {
            auto delayed = Ticket::Capture(19, 20, 100u);
            Check(!delayed.PollCommitted(19, 101u) && delayed.writeFrame == 101u,
                "delayed consume rebases writeFrame past earlier commits");
            Check(!delayed.PollCommitted(20, 101u),
                "delayed consume waits for the consuming frame's StorageTable commit");
            Check(delayed.PollCommitted(20, 102u),
                "delayed consume clears once the consuming frame commits");

            auto wrapDelayed = Ticket::Capture(19, 20, 0xFFFFFFFFu);
            Check(!wrapDelayed.PollCommitted(19, 0u) && wrapDelayed.writeFrame == 0u &&
                  !wrapDelayed.PollCommitted(20, 0u) &&
                  wrapDelayed.PollCommitted(20, 1u),
                "delayed consume rebase handles 32-bit writeFrame wraparound");
        }

        using Plan = Runtime::OverlayPlan;
        using R = Plan::Result;
        using S = Plan::Stage;
        Plan plan;
        plan.Add(1, 101, true);
        plan.Observe({ 9, 91, 1, 90, 91 });
        plan.Finish(plan.Take().value(), R::Submitted);
        plan.Finish(plan.Take().value(), R::Finalized);
        auto next = plan.Take().value();
        plan.Drop(next);
        next = plan.Take().value();
        Check(next.stage == S::Publish, "a dropped publication stays in Publish");
        plan.Finish(next, R::Retry);
        Check(!plan.Continue(R::Retry, 1, std::chrono::microseconds(1)),
            "superseded publication yields before resubmitting");
        next = plan.Take().value();
        Check(next.stage == S::Submit, "superseded publication requeues to Submit");
        plan.Finish(next, R::Submitted);
        next = plan.Take().value();
        Check(next.stage == S::Compose, "resubmitted template enters Compose");
        plan.Finish(next, R::Retry);
        next = plan.Take().value();
        Check(next.stage == S::Submit, "superseded composition requeues to Submit");
        plan.Finish(next, R::Submitted);
        plan.Finish(plan.Take().value(), R::Finalized);
        plan.Finish(plan.Take().value(), R::Ready);
        Check(plan.Take()->stage == S::Ready, "recovered composition transitions to Ready");

        {
            const auto start = Plan::Clock::time_point{ std::chrono::hours(1) };
            Plan blocked;
            blocked.Add(1, 101, true);
            blocked.Observe({ 9, 91, 1, 90, 91 });
            const auto backoff = std::chrono::milliseconds(50);
            auto step = blocked.TakeReady(start).value();
            Check(!step.SubmitOverdue(start), "first submission poll is never overdue");
            blocked.Finish(step, R::Wait, start);
            Check(blocked.NextDispatchTime(start) == start + backoff &&
                  !blocked.TakeReady(start + std::chrono::milliseconds(10)).has_value(),
                "blocked submission backs off for 50ms instead of spinning every frame");
            step = blocked.TakeReady(start + backoff).value();
            Check(!step.SubmitOverdue(start + std::chrono::seconds(29)) &&
                step.SubmitOverdue(start + std::chrono::seconds(30)), "blocked submission becomes overdue after 30 seconds");
            blocked.Finish(step, R::Wait, start + std::chrono::seconds(30));
            step = blocked.TakeReady(start + std::chrono::seconds(30) + backoff).value();
            Check(step.stage == S::Submit && step.started == start, "repeated waits keep the original start and stay eligible");

            blocked.Finish(step, R::Wait, start + std::chrono::seconds(20));
            blocked.SetMenuSuspended(true, start + std::chrono::seconds(20));
            blocked.SetMenuSuspended(false, start + std::chrono::seconds(50));
            const auto resumed = blocked.TakeReady(start + std::chrono::seconds(50) + backoff);
            Check(resumed.has_value() && !resumed->SubmitOverdue(start + std::chrono::seconds(55)),
                "menu suspension shifts blocked submission start and backoff cleanly");

            blocked.TransitionWorld(Plan::Transition::BeginLoad);
            blocked.TransitionWorld(Plan::Transition::Loaded);
            blocked.Observe({ 9, 91, 1, 90, 91 });
            Check(!blocked.TakeReady(start + std::chrono::hours(1))->SubmitOverdue(start + std::chrono::hours(1)), "a new world restarts the submission wait");
        }

        {
            const auto backoff = std::chrono::milliseconds(50);
            const auto t0 = Plan::Clock::time_point{ std::chrono::hours(2) };
            Plan forced;
            forced.Add(1, 101, true);
            forced.Observe({ 9, 91, 1, 90, 91 });
            forced.Finish(forced.TakeReady(t0).value(), R::Submitted, t0);
            forced.Finish(forced.TakeReady(t0).value(), R::Finalized, t0);
            forced.Finish(forced.TakeReady(t0).value(), R::Ready, t0);
            const auto refresh = forced.TakeReady(t0).value();
            Check(refresh.stage == S::Ready && !refresh.bindMaterial, "initial layered apply requests full refresh");
            forced.Finish(refresh, R::Refreshed, t0);
            const auto firstSample = forced.TakeReady(t0);
            Check(firstSample.has_value() && firstSample->bindMaterial, "Refreshed queues initial material sample");
            if (firstSample) forced.Finish(*firstSample, R::Settling, t0);
            Check(forced.NextDispatchTime(t0) == t0 + backoff && !forced.TakeReady(t0).has_value(),
                "settling material sleeps until sample interval");
            forced.Observe({ 9, 91, 1, 90, 91 }, false, true);
            const auto upgraded = forced.TakeReady(t0);
            Check(upgraded.has_value() && upgraded->stage == S::Ready && !upgraded->bindMaterial,
                "forceRefresh upgrades waiting bindMaterial entry to immediate full refresh");

            // Also verify forceRefresh while actor is currently in-flight during a material check.
            if (upgraded) forced.Finish(*upgraded, R::Refreshed, t0);
            const auto checking = forced.TakeReady(t0);
            Check(checking.has_value() && checking->bindMaterial, "material check starts after refresh");
            forced.Observe({ 9, 91, 1, 90, 91 }, false, true);
            if (checking) forced.Finish(*checking, R::Applied, t0);
            const auto reordered = forced.TakeReady(t0);
            Check(reordered.has_value() && !reordered->bindMaterial,
                "forceRefresh observed during in-flight material check requeues full refresh");
        }

        Plan exhausted;
        exhausted.Add(1, 101, true);
        exhausted.Observe({ 9, 91, 1, 90, 91 });
        for (unsigned i = 0; i < Plan::maxAttempts; ++i) {
            exhausted.Finish(exhausted.Take().value(), R::Submitted);
            const auto compose = exhausted.Take().value();
            Check(compose.FinalAttempt() == (i + 1 == Plan::maxAttempts), "only the attempt that disables the base is final");
            exhausted.Finish(compose, R::Retry);
        }
        Check(exhausted.StageOf(1) == S::Disabled && !exhausted.Pending(),
            "repeated composition supersession is bounded and disables the base");
    }
    {
        using Flags = Runtime::GeneratedFaceFlags;
        Flags state;
        std::uint32_t bits = 0x4020;
        std::uintptr_t token = 1;
        const auto exchange = [&](std::uint32_t, std::uintptr_t expectedToken, bool expected, bool value) noexcept {
            if (token != expectedToken || Flags::Read(bits) != expected) return false;
            bits = Flags::With(bits, value);
            return true;
        };
        const auto set = [&](bool enabled, std::uint32_t id = 0x5983) {
            bits = Flags::With(bits, state.Set(id, token, Flags::Read(bits), enabled));
        };
        set(true);
        set(true);
        Check(state.Begin(exchange) == 1 && bits == 0x4020, "repeated face enable preserves original bit for save");
        Check(state.Begin(exchange) == 0 && !Flags::Read(bits), "nested save keeps original flag");
        bits |= 2;
        Check(state.End(exchange) == 0 && state.Saving() && bits == 0x4022, "inner return cannot resume early");
        Check(state.End(exchange) == 1 && bits == 0xC022, "save return restores only the owned bit");
        Check(state.Begin(exchange) == 1 && bits == 0x4022, "second save still uses original bit");
        Check(state.End(exchange) == 1 && bits == 0xC022, "failed or cancelled save can resume");
        bits &= ~Flags::kMask;
        Check(state.Begin(exchange) == 0 && state.End(exchange) == 0 && bits == 0x4022,
            "outside flag change relinquishes ownership");
        bits |= Flags::kMask;
        set(false);
        Check(state.Begin(exchange) == 1 && bits == 0xC022, "pending compositor preserves original true bit in save");
        set(true);
        Check(state.End(exchange) == 0 && bits == 0xC022, "originally enabled face needs no override after publication");
        set(false);
        state.Begin(exchange);
        ++token;
        Check(state.End(exchange) == 0 && bits == 0xC022, "replacement forms are never resumed");
        bits &= ~Flags::kMask;
        state.Begin(exchange);
        set(true, 0xFF001234);
        Check(!Flags::Read(bits) && state.End(exchange) == 1 && Flags::Read(bits),
            "new override during a save waits for return");
        state.ForgetGenerated();
        Check(state.Begin(exchange) == 0 && state.End(exchange) == 0, "reset retires generated IDs even at reused addresses");
    }

    Check(
        Config::EncodeRuntimeFormID(
            0x00123456u, Config::PluginTier::kFull, 5u) ==
                0x05123456u &&
            Config::EncodeRuntimeFormID(
                0x00001234u, Config::PluginTier::kMedium, 3u) ==
                0xFD031234u &&
            Config::EncodeRuntimeFormID(
                0x00000234u, Config::PluginTier::kSmall, 2u) ==
                0xFE002234u,
        "runtime FormID encoding supports all plugin tiers");

    Check(
        !Config::EncodeRuntimeFormID(
            0x01000000u, Config::PluginTier::kFull, 5u) &&
            !Config::EncodeRuntimeFormID(
                0x00010000u, Config::PluginTier::kMedium, 3u) &&
            !Config::EncodeRuntimeFormID(
                0x00001000u, Config::PluginTier::kSmall, 2u),
        "runtime FormID encoding rejects tier-local overflow");

    const auto root = std::filesystem::absolute("tmp/config-tests");
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    if (ec) {
        std::cerr << "could not reset test root: " << ec.message() << '\n';
        return 1;
    }

    const auto missing = Config::DiscoverPacks(root / "missing");
    Check(missing.packs.empty() &&
              HasIssue(missing, "package_root_missing"),
          "missing packs root is diagnosed");

    const auto validRoot = root / "valid";
    Write(validRoot / "Bravo Pack" / "Starfield.esm" / "00005983.npc");
    Write(validRoot / "alpha pack" / "Example.esl" / "A.NPC");
    Write(validRoot / "alpha pack" / "Example.esl" / "B.JsOn", "{}");
    Write(validRoot / "Middle Pack" / "Example.esp" / "00FFFFFF.npc");
    Write(validRoot / "alpha pack" / "package.json", "{}");
    Write(validRoot / "alpha pack" / "Example.esl" / "README.md", "notes");

    const auto valid = Config::DiscoverPacks(validRoot);
    Check(valid.packs.size() == 3 && valid.issues.empty(),
          "valid ESM ESP and ESL filesystem packs are discovered");
    Check(valid.packs.size() == 3 &&
              valid.packs[0].id == "alpha pack" &&
              valid.packs[1].id == "Bravo Pack" &&
              valid.packs[2].id == "Middle Pack",
          "packs use deterministic case-insensitive folder order");

    const auto* alpha = FindPack(valid, "alpha pack");
    Check(alpha && alpha->rootPath == validRoot / "alpha pack" &&
              alpha->assignments.size() == 2 &&
              alpha->assignments[0].target.plugin == "Example.esl" &&
              alpha->assignments[0].target.localFormID == 0xAu &&
              alpha->assignments[0].presetPath.is_absolute() &&
              alpha->assignments[1].target.localFormID == 0xBu &&
              alpha->assignments[1].presetPath.extension() == ".JsOn",
          "NPC and JSON targets come from the filesystem with their native extensions");
    Check(alpha && alpha->assignments.size() == 2,
          "legacy package metadata and unrelated files do not become assignments");

    const auto layoutRoot = root / "invalid-layout";
    Write(layoutRoot / "loose.txt", "stray");
    Write(layoutRoot / "Layout Pack" / "5983.npc");
    Write(layoutRoot / "Layout Pack" / "5984.json", "{}");
    Write(layoutRoot / "Layout Pack" / "not-a-plugin" / "5983.npc");
    Write(layoutRoot / "Layout Pack" / "Starfield.esm" / "Nested" /
          "5984.npc");

    const auto layout = Config::DiscoverPacks(layoutRoot);
    const auto* layoutPack = FindPack(layout, "Layout Pack");
    Check(layoutPack && layoutPack->assignments.empty(),
          "invalid pack layouts produce no assignments");
    Check(HasIssue(layout, "stray_package_root_file") &&
              HasIssue(layout, "invalid_convention_plugin") &&
              HasIssue(layout, "invalid_convention_layout"),
          "root files invalid plugin folders and nesting are diagnosed");

    const auto formRoot = root / "invalid-form-ids";
    Write(formRoot / "Form Pack" / "Starfield.esm" / "0x5983.npc");
    Write(formRoot / "Form Pack" / "Starfield.esm" / "01000000.npc");
    Write(formRoot / "Form Pack" / "Starfield.esm" / "G.npc");
    Write(formRoot / "Form Pack" / "Starfield.esm" / "-1.npc");
    Write(formRoot / "Form Pack" / "Starfield.esm" / "5983.txt");

    const auto invalidForms = Config::DiscoverPacks(formRoot);
    const auto* formPack = FindPack(invalidForms, "Form Pack");
    Check(formPack && formPack->assignments.empty(),
          "invalid plugin-local FormIDs produce no assignments");
    Check(CountIssues(invalidForms, "invalid_convention_form_id") == 4,
          "prefix overflow signs and non-hex FormIDs are rejected");

    const auto emptyRoot = root / "empty-preset";
    Write(emptyRoot / "Empty Pack" / "Starfield.esm" / "5983.npc", "");
    const auto emptyPreset = Config::DiscoverPacks(emptyRoot);
    const auto* emptyPack = FindPack(emptyPreset, "Empty Pack");
    Check(emptyPack && emptyPack->assignments.empty() &&
              HasIssue(emptyPreset, "invalid_preset"),
          "empty preset is rejected without rejecting its pack");

    const auto duplicateTargetRoot = root / "duplicate-target";
    Write(duplicateTargetRoot / "Duplicate Pack" / "Starfield.esm" /
          "5983.npc");
    Write(duplicateTargetRoot / "Duplicate Pack" / "Starfield.esm" /
          "00005983.json", "{}");
    const auto duplicateTarget = Config::DiscoverPacks(duplicateTargetRoot);
    const auto* duplicatePack = FindPack(duplicateTarget, "Duplicate Pack");
    Check(duplicatePack && duplicatePack->assignments.empty() &&
              CountIssues(duplicateTarget, "duplicate_target") == 2,
          "equivalent cross-format FormIDs are rejected as duplicate targets");

    const auto ambiguousRoot = root / "ambiguous";
    const auto mixed = ambiguousRoot / "Mixed" / "Starfield.esm";
    const auto external = root / "external";
    Write(mixed / "5983.npc");
    Write(mixed / "00005983.ref", "Sarah.npc");
    Write(mixed / "59A7.npc");
    Write(mixed / "000059A7.json", "");
    Write(ambiguousRoot / "Fallback" / "Starfield.esm" / "5983.npc");
    CreateDirectory(external);
    for (const bool installed : { false, true }) {
        if (installed) Write(external / "Sarah.npc");
        const auto scan = Config::DiscoverPacks(ambiguousRoot, external);
        const auto* ambiguous = FindPack(scan, "Mixed");
        const auto* fallback = FindPack(scan, "Fallback");
        Check(ambiguous && ambiguous->assignments.empty() && fallback && fallback->assignments.size() == 1 &&
                  CountIssues(scan, "duplicate_target") == 4 && CountIssues(scan, "invalid_preset") == 1 &&
                  HasIssue(scan, "referenced_preset_missing") == !installed,
              installed ? "installing a reference keeps ambiguous targets excluded"
                        : "broken siblings still conflict without blocking another pack");
    }

#ifndef _WIN32
    const auto duplicateFilenameRoot = root / "duplicate-filename";
    Write(duplicateFilenameRoot / "Filename Pack" / "Starfield.esm" /
          "5983.npc");
    Write(duplicateFilenameRoot / "Filename Pack" / "Starfield.esm" /
          "5983.NPC");
    const auto duplicateFilename =
        Config::DiscoverPacks(duplicateFilenameRoot);
    const auto* filenamePack = FindPack(duplicateFilename, "Filename Pack");
    Check(filenamePack && filenamePack->assignments.empty() &&
              HasIssue(duplicateFilename, "duplicate_convention_filename"),
          "case-insensitive duplicate filenames are rejected");
#endif

    const auto independentRoot = root / "independent-packs";
    Write(independentRoot / "Pack A" / "Starfield.esm" / "5983.npc");
    Write(independentRoot / "Pack B" / "Starfield.esm" / "00005983.npc");
    CreateDirectory(independentRoot / "Empty Pack");
    const auto independent = Config::DiscoverPacks(independentRoot);
    Check(independent.packs.size() == 3 && independent.issues.empty(),
          "different packs may target the same NPC and empty packs remain inert");
    Check(FindPack(independent, "Pack A") &&
              FindPack(independent, "Pack A")->assignments.size() == 1 &&
              FindPack(independent, "Pack B") &&
              FindPack(independent, "Pack B")->assignments.size() == 1,
          "duplicate-target isolation is per pack");

    // Distribution pack .ref pointers resolving against Data/SFSE/Plugins/Chargen/Presets/
    const auto distData = root / "dist-data" / "SFSE" / "Plugins";
    const auto distPacks = distData / "OSF" / "Identity" / "Packs";
    const auto distPresets = distData / "Chargen" / "Presets";
    Write(distPresets / "Example Sarah.json", "{}");
    Write(distPresets / "Subfolder" / "Example Andreja.npc", "{}");
    Write(distPresets / "EmptyTarget.json", "");
    Write(distPacks / "Example Dist" / "Starfield.esm" / "00005983.ref",
          "\xEF\xBB\xBF" "Example Sarah.json\r\n");
    Write(distPacks / "Example Dist" / "Starfield.esm" / "000059A7.REF",
          "Subfolder\\Example Andreja.npc\n");

    const auto distDerived = Config::DiscoverPacks(distPacks);
    const auto* distPack = FindPack(distDerived, "Example Dist");
    Check(distDerived.issues.empty() && distPack &&
              distPack->assignments.size() == 2 &&
              distPack->assignments[0].target.localFormID == 0x5983u &&
              distPack->assignments[0].presetPath.filename() == "Example Sarah.json" &&
              distPack->assignments[0].sourcePath.filename() == "00005983.ref" &&
              distPack->assignments[0].referencedPreset == "Example Sarah.json" &&
              distPack->assignments[1].target.localFormID == 0x59A7u &&
              distPack->assignments[1].presetPath.filename() == "Example Andreja.npc" &&
              distPack->assignments[1].referencedPreset == "Subfolder/Example Andreja.npc",
          "valid .ref files resolve relative to SFSE/Plugins/Chargen/Presets (including nested and BOM)");

    const auto distTrailing = Config::DiscoverPacks(distPacks / "");
    const auto* distTrailingPack = FindPack(distTrailing, "Example Dist");
    Check(distTrailing.issues.empty() && distTrailingPack && distTrailingPack->assignments.size() == 2,
          "trailing slash on packs root still derives SFSE/Plugins/Chargen/Presets cleanly");

    const auto refIssuesPacks = root / "ref-issues-packs";
    Write(refIssuesPacks / "Bad Refs" / "00005983.ref", "Example Sarah.json\n");
    Write(refIssuesPacks / "Bad Refs" / "Starfield.esm" / "00005983.ref",
          "Missing Preset.json\n");
    Write(refIssuesPacks / "Bad Refs" / "Starfield.esm" / "00005984.ref",
          "../OSF/Identity/Packs/other.json\n");
    Write(refIssuesPacks / "Bad Refs" / "Starfield.esm" / "00005985.ref",
          "/Example Sarah.json\n");
    Write(refIssuesPacks / "Bad Refs" / "Starfield.esm" / "00005986.ref",
          "C:\\Example Sarah.json\n");
    Write(refIssuesPacks / "Bad Refs" / "Starfield.esm" / "00005987.ref",
          "Example Sarah.json\nExtraLine.json\n");
    Write(refIssuesPacks / "Bad Refs" / "Starfield.esm" / "00005988.ref",
          "Chained.ref\n");
    Write(refIssuesPacks / "Bad Refs" / "Starfield.esm" / "00005989.ref",
          "NotAPreset.txt\n");
    Write(refIssuesPacks / "Bad Refs" / "Starfield.esm" / "0000598A.ref",
          "   \n");
    Write(refIssuesPacks / "Bad Refs" / "Starfield.esm" / "0000598B.ref",
          "EmptyTarget.json\n");
    Write(refIssuesPacks / "Bad Refs" / "Starfield.esm" / "0000598C.ref",
          "Example Sarah.json\n");
    Write(refIssuesPacks / "Bad Refs" / "Starfield.esm" / "0000598C.json", "{}");
    Write(refIssuesPacks / "Fallback Pack" / "Starfield.esm" / "00005983.json", "{}");

    const auto refIssues = Config::DiscoverPacks(refIssuesPacks, distPresets);
    const auto* badRefPack = FindPack(refIssues, "Bad Refs");
    const auto* fallbackPack = FindPack(refIssues, "Fallback Pack");
    Check(badRefPack && badRefPack->assignments.empty() &&
              fallbackPack && fallbackPack->assignments.size() == 1,
          "missing or invalid .ref files are skipped without blocking fallback packs");
    Check(CountIssues(refIssues, "referenced_preset_missing") == 1 &&
              CountIssues(refIssues, "invalid_reference") == 7 &&
              CountIssues(refIssues, "invalid_preset") == 1 &&
              CountIssues(refIssues, "duplicate_target") == 2 &&
              CountIssues(refIssues, "invalid_convention_layout") == 1,
          "missing targets, traversal, chaining, empty targets, root .ref, and .ref/.json duplicates are diagnosed");

    const auto missingPresetsDirPacks = root / "missing-presets-dir-packs";
    Write(missingPresetsDirPacks / "Dist Only" / "Starfield.esm" / "00005983.ref",
          "Example Sarah.json\n");
    const auto missingPresetsDir =
        Config::DiscoverPacks(missingPresetsDirPacks, root / "no-such-chargen-dir");
    Check(FindPack(missingPresetsDir, "Dist Only") &&
              FindPack(missingPresetsDir, "Dist Only")->assignments.empty() &&
              HasIssue(missingPresetsDir, "referenced_preset_missing"),
          "missing Chargen/Presets directory diagnoses referenced_preset_missing");

    const auto missingStudio = Config::DiscoverStudioPack(root / "no-such-studio");
    Check(missingStudio.packs.empty() && missingStudio.issues.empty(),
          "missing Studio directory is quiet and empty");

    const auto emptyStudioRoot = root / "empty-studio";
    std::filesystem::create_directories(emptyStudioRoot, ec);
    const auto emptyStudio = Config::DiscoverStudioPack(emptyStudioRoot);
    Check(emptyStudio.packs.empty() && emptyStudio.issues.empty(),
          "empty Studio directory produces no empty pack entry");

    const auto studioRoot = root / "studio";
    Write(studioRoot / "Starfield.esm" / "00005983.npc", "{}");
    const auto studioDiscovery = Config::DiscoverStudioPack(studioRoot);
    const auto* studioPack = FindPack(studioDiscovery, std::string(Config::kStudioPackID));
    Check(studioDiscovery.packs.size() == 1 && studioDiscovery.issues.empty() &&
              studioPack && studioPack->assignments.size() == 1 &&
              studioPack->assignments.front().target.plugin == "Starfield.esm" &&
              studioPack->assignments.front().target.localFormID == 0x5983u,
          "Studio directory is discovered as the built-in CharUI Studio pack");

    const auto reservedRoot = root / "reserved-studio-name";
    Write(reservedRoot / "charui studio" / "Starfield.esm" / "00005983.npc", "{}");
    Write(reservedRoot / "Regular Pack" / "Starfield.esm" / "00005983.npc", "{}");
    const auto reserved = Config::DiscoverPacks(reservedRoot);
    Check(reserved.packs.size() == 1 &&
              reserved.packs.front().id == "Regular Pack" &&
              HasIssue(reserved, "reserved_pack_name"),
          "Packs folder named CharUI Studio (case-insensitively) is rejected as reserved_pack_name");

    std::filesystem::remove_all(root, ec);
    std::cout << "RESULT failed=" << g_failed << '\n';
    return g_failed == 0 ? 0 : 1;
}
