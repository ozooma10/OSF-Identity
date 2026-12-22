// Benchmark-only executable. The plugin never links the allocation overrides.
#include "Config/IdentityCatalog.h"
#include "Config/Config.h"
#include "Config/Preset.h"
#include "Runtime/GeneratedFaceFlags.h"
#include "Runtime/OverlayPlan.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <iostream>
#include <malloc.h>
#include <new>
#include <numeric>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>
#include <Windows.h>

namespace
{
    struct Counts { std::size_t calls{}, bytes{}; };
    // Single-threaded executable. Only enable during separate allocation probes.
    Counts* counting{};
    void* Record(void* p, std::size_t n)
    {
        if (!p) throw std::bad_alloc{};
        if (counting) {
            ++counting->calls;
            counting->bytes += n;
        }
        return p;
    }
}

void* operator new(std::size_t n) { return Record(std::malloc(n ? n : 1), n); }
void* operator new[](std::size_t n) { return ::operator new(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }
void* operator new(std::size_t n, std::align_val_t a)
{
    return Record(_aligned_malloc(n ? n : 1, static_cast<std::size_t>(a)), n);
}
void* operator new[](std::size_t n, std::align_val_t a) { return ::operator new(n, a); }
void operator delete(void* p, std::align_val_t) noexcept { _aligned_free(p); }
void operator delete[](void* p, std::align_val_t) noexcept { _aligned_free(p); }
void operator delete(void* p, std::size_t, std::align_val_t) noexcept { _aligned_free(p); }
void operator delete[](void* p, std::size_t, std::align_val_t) noexcept { _aligned_free(p); }

namespace
{
    using Clock = std::chrono::steady_clock;
    using Plan = Runtime::OverlayPlan;
    using R = Plan::Result;
    using S = Plan::Stage;
    using ID = std::uint32_t;
    using Task = std::function<std::size_t()>;
    struct Case
    {
        std::string name;
        std::size_t units;
        Task work;
        unsigned batch{1};
    };
    volatile std::size_t consumed{};

    void Require(bool ok, const char* why)
    {
        if (!ok) throw std::runtime_error(why);
    }

    long long Time(const Case& c)
    {
        std::size_t total{};
        const auto begin = Clock::now();
        for (unsigned i = 0; i < c.batch; ++i) {
            std::atomic_signal_fence(std::memory_order_seq_cst);
            total += c.work();
        }
        const auto end = Clock::now();
        consumed = total;
        Require(total == c.units * c.batch, "unexpected amount of work");
        return std::chrono::duration_cast<std::chrono::nanoseconds>(end - begin).count();
    }

    std::vector<Case> LoaderCases()
    {
        const std::filesystem::path root{"fixtures/osf-identity/Packs"};
        const auto packs = Config::DiscoverPacks(root);
        Require(packs.packs.size() == 3 && packs.issues.empty(), "unexpected pack layout");
        std::vector<Case> cases;
        std::vector<std::filesystem::path> paths;
        for (const auto& pack : packs.packs)
            for (const auto& item : pack.assignments) paths.push_back(item.presetPath);
        Require(paths.size() == 9, "missing shipped test inputs");
        cases.push_back({"startup.discover", paths.size(), [root] {
            auto result = Config::DiscoverPacks(root);
            Require(result.issues.empty(), "discovery failed");
            std::size_t total{};
            for (const auto& pack : result.packs) total += pack.assignments.size();
            return total;
        }});
        cases.push_back({"startup.read_parse", paths.size(), [paths] {
            std::size_t count{};
            for (const auto& path : paths) count += !Config::LoadPreset(path).HasFatalError();
            return count;
        }});
        for (const auto& suffix : {std::string{".npc"}, std::string{".json"}}) {
            std::vector<std::string> corpus;
            for (const auto& path : paths) {
                if (path.extension() != suffix) continue;
                std::ifstream input(path, std::ios::binary);
                corpus.emplace_back(std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{});
                Require(!corpus.back().empty(), "empty preset");
            }
            const auto parse = suffix == ".npc" ? Config::ParseCkPreset : Config::ParseCharGenJsonPreset;
            cases.push_back({"parse" + suffix, corpus.size(), [corpus, parse] {
                std::size_t count{};
                for (const auto& bytes : corpus) count += !parse(bytes, {}).HasFatalError();
                return count;
            }});
            for (auto& bytes : corpus) bytes.resize(bytes.size() / 2);
            cases.push_back({"reject" + suffix, corpus.size(), [corpus, parse] {
                std::size_t count{};
                for (const auto& bytes : corpus) count += parse(bytes, {}).HasFatalError();
                return count;
            }});
        }
        return cases;
    }

    Plan::Binding Actor(ID i, ID base)
    {
        return {0xFF100000 + i, 0xFF200000 + i, base, 10000 + i, 20000 + i};
    }

    // The stage transitions are real. Only engine responses are scripted.
    std::size_t Drain(Plan& plan, bool retry = false)
    {
        std::size_t applied{};
        ID waitedPublish{};
        while (auto step = plan.Take()) {
            R result{};
            switch (step->stage) {
            case S::Submit: result = R::Submitted; break;
            case S::Compose: result = R::Finalized; break;
            case S::Publish:
                if (waitedPublish != step->id) {
                    waitedPublish = step->id;
                    result = R::Wait;
                } else {
                    waitedPublish = 0;
                    result = R::Ready;
                }
                break;
            case S::Rebind: result = R::Ready; break;
            case S::Ready:
                result = retry && step->attempt == 1 ? R::Retry : R::Applied;
                applied += result == R::Applied;
                break;
            default: throw std::runtime_error("unexpected stage");
            }
            const std::uintptr_t replacement = step->stage == S::Rebind && !step->configuredToken ? step->id : 0;
            Require(plan.Finish(*step, result, Plan::Clock::now(), replacement), "stale work");
        }
        Require(!plan.Pending(), "scheduler stalled");
        return applied;
    }

    void AddScale(std::vector<Case>& cases, ID n)
    {
        const auto suffix = "." + std::to_string(n);
        for (const ID fanIn : {1U, 8U}) {
            Config::IdentityCatalog catalog;
            for (ID i = 0; i < fanIn; ++i) {
                catalog.packs.push_back({ .id = "osf.identity.benchmark.pack." + std::to_string(9 - i) });
            }
            for (ID i = 0; i < n / fanIn; ++i) {
                auto& npc = catalog.npcs.emplace_back();
                npc.canonicalKey = Config::CanonicalTargetKey("Starfield.esm", i + 1);
                npc.targetResolved = true;
                for (const auto& pack : catalog.packs) npc.candidates.push_back({ .packID = pack.id });
            }
            const auto expected = catalog.packs.back().id;
            cases.push_back({(fanIn == 1 ? "select.unique" : "select.shadowed") + suffix, n,
                [catalog = std::move(catalog), fanIn, n, expected]() {
                    auto work = catalog;
                    Config::RecomputeCatalogState(work, {});
                    const auto& first = work.packs.front();
                    Require(first.activeCount == n / fanIn && first.id == expected &&
                        (fanIn == 1 || work.packs.back().shadowedCount == first.activeCount), "selection winner changed");
                    return first.activeCount * fanIn;
                }});
        }
        for (bool shared : {true, false}) {
            cases.push_back({(shared ? "spawn.shared" : "spawn.distinct") + suffix, n, [n, shared] {
                Plan plan;
                if (shared) plan.Add(1, 1, true);
                for (ID i = 0; i < n; ++i) {
                    if (!shared) plan.Add(i + 1, i + 1, true);
                    plan.Observe(Actor(i, shared ? 1 : i + 1));
                }
                return Drain(plan);
            }});
        }
        // Reuse the same pending queue and probe its tail to expose lookup scaling.
        Plan pending;
        pending.Add(1, 1, true);
        for (ID i = 0; i < n; ++i) pending.Observe(Actor(i, 1));
        cases.push_back({"event.duplicate_tail" + suffix, 1, [p = std::move(pending), n]() mutable {
            return !p.Observe(Actor(n - 1, 1));
        }});
        cases.push_back({"recovery.retry" + suffix, n, [n] {
            Plan plan;
            plan.Add(1, 1, false);
            for (ID i = 0; i < n; ++i) plan.Observe(Actor(i, 1));
            return Drain(plan, true);
        }});
        Plan world;
        for (ID i = 1; i <= n; ++i) world.Add(i, i, false);
        // One check with a growing set of configured but inactive templates.
        // Dropping the dispatch preserves the same waiting actor for the next probe.
        cases.push_back({"queue.idle" + suffix, 1, [p = world] { return !p.Pending(); }});
        Plan sparse = world;
        sparse.Observe(Actor(1, 1));
        cases.push_back({"queue.take_drop" + suffix, 1, [p = std::move(sparse)]() mutable {
            auto step = p.Take().value();
            p.Drop(step);
            return step.id == 1 && step.stage == S::Ready;
        }});
        cases.push_back({"reload.rebind" + suffix, n, [p = std::move(world), n]() mutable {
            using T = Plan::Transition;
            p.TransitionWorld(T::BeginLoad);
            p.TransitionWorld(T::Reset);
            for (ID i = 0; i < n; ++i) p.Observe(Actor(i, i + 1));
            Require(p.TransitionWorld(T::Loaded), "load failed");
            return Drain(p);
        }});
        Runtime::GeneratedFaceFlags flags;
        for (ID i = 1; i <= n; ++i) (void)flags.Set(i, i, false, true);
        cases.push_back({"save.roundtrip" + suffix, n, [flags, bits = std::vector<unsigned char>(n + 1, 1)]() mutable {
            auto exchange = [&](ID id, std::uintptr_t token, bool expected, bool desired) noexcept {
                if (token != id || static_cast<bool>(bits[id]) != expected) return false;
                bits[id] = desired;
                return true;
            };
            const auto paused = flags.Begin(exchange);
            const auto resumed = flags.End(exchange);
            Require(paused == resumed && !flags.Saving(), "save did not resume");
            return resumed;
        }});
    }

    void AddEvents(std::vector<Case>& cases)
    {
        Plan resolved;
        resolved.Add(1, 1, false);
        resolved.Observe(Actor(1, 1));
        Require(Drain(resolved) == 1, "missing completed actor");
        for (ID base : {1U, 2U}) {
            cases.push_back({base == 1 ? "event.completed" : "event.miss", 1, [resolved, base]() mutable {
                return !resolved.Observe(Actor(1, base));
            }});
        }
        Plan poll;
        poll.Add(1, 1, true);
        poll.Observe(Actor(0, 1));
        poll.Finish(poll.Take().value(), R::Submitted);
        cases.push_back({"queue.poll", 1, [poll]() mutable {
            auto next = poll.Take();
            return next && next->stage == S::Compose && poll.Finish(*next, R::Wait);
        }});
        cases.push_back({"recovery.refused", 1, [poll]() mutable {
            using T = Plan::Transition;
            auto old = poll.Take().value();
            poll.TransitionWorld(T::BeginLoad);
            poll.TransitionWorld(T::Refused);
            return !poll.Current(old) && poll.Pending();
        }});
    }
}

int main(int argc, char** argv)
try {
    Require(argc == 3, "usage: identity-bench quick|full core");
    const bool quick = std::string_view(argv[1]) == "quick";
    Require(quick || std::string_view(argv[1]) == "full", "unknown suite");
    const int core = std::stoi(argv[2]);
    Require(core >= -1 && core < 64, "invalid logical processor");
    if (core >= 0)
        Require(SetThreadAffinityMask(GetCurrentThread(), DWORD_PTR{1} << core) != 0, "processor unavailable");
    const int rounds = quick ? 13 : 61;
    const int warmup = quick ? 2 : 5;
    const auto target = quick ? 200000LL : 1000000LL;
    auto cases = LoaderCases();
    AddEvents(cases);
    for (auto n : {8U, 64U, 256U, 1024U}) AddScale(cases, n);
    std::cout << "{\"type\":\"start\",\"version\":2,\"rounds\":" << rounds << ",\"warmup\":" << warmup
              << ",\"target_ns\":" << target << ",\"core\":" << core << ",\"compiler\":" << _MSC_FULL_VER
              << ",\"iterator_debug\":" << _ITERATOR_DEBUG_LEVEL << "}\n";
    for (auto& c : cases) {
        while (Time(c) < target && c.batch < 1048576) c.batch *= 2;
        for (int i = 0; i < warmup; ++i) Time(c);
        Counts allocations;
        counting = &allocations;
        const auto amount = c.work();
        counting = nullptr;
        Require(amount == c.units && amount, "allocation probe work mismatch");
        std::cout << "{\"type\":\"case\",\"id\":\"" << c.name << "\",\"units\":" << c.units
                  << ",\"batch\":" << c.batch << ",\"allocations\":" << allocations.calls
                  << ",\"bytes\":" << allocations.bytes << "}\n";
    }
    std::vector<std::size_t> order(cases.size());
    std::iota(order.begin(), order.end(), 0);
    std::mt19937 rng(0x124AD);
    for (int i = 0; i < rounds; ++i) {
        std::shuffle(order.begin(), order.end(), rng);
        // Write samples only between rounds. Never include I/O in the timer.
        std::vector<long long> elapsed(cases.size());
        for (auto k : order) elapsed[k] = Time(cases[k]);
        for (auto k : order)
            std::cout << "{\"type\":\"sample\",\"id\":\"" << cases[k].name << "\",\"round\":" << i
                      << ",\"ns\":" << elapsed[k] << "}\n";
        std::cout.flush();
    }
    std::cout << "{\"type\":\"end\",\"cases\":" << cases.size() << "}\n";
    return 0;
} catch (const std::exception& error) {
    counting = nullptr;
    std::cerr << error.what() << '\n';
    return 2;
}
