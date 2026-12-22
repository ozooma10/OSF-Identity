#include "Config/IdentityCatalog.h"
#include "Config/ManagerConfig.h"
#include "Config/Preset.h"
#include "Config/StudioStore.h"
#include "Integration/SettingsBridge.h"
#include "OSFIdentityAPI.h"
#include "Runtime/OverlayPlan.h"
#include "UI/ManagerViewModel.h"

#include <algorithm>
#include <atomic>
#include <barrier>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#ifdef _WIN32
#include <Windows.h>
#endif

namespace
{
    int g_failures = 0;

    void Check(const bool a_cond, const char* a_expr, const int a_line)
    {
        if (!a_cond) {
            std::cerr << "[FAIL] line " << a_line << ": " << a_expr << "\n";
            ++g_failures;
        }
    }

#define EXPECT(expr) Check(static_cast<bool>(expr), #expr, __LINE__)

    std::filesystem::path MakeTempDir(const std::string& a_name)
    {
        const auto dir = std::filesystem::temp_directory_path() / ("osf_identity_mgr_test_" + a_name);
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        std::filesystem::create_directories(dir, ec);
        return dir;
    }

    void TestCanonicalTargetKey()
    {
        const Config::Target t{ "Starfield.esm", 0x5983 };
        const auto key = Config::CanonicalTargetKey(t);
        EXPECT(key == "Starfield.esm:00005983");

        Config::Target parsed{};
        EXPECT(Config::ParseCanonicalTargetKey("Starfield.esm:00005983", parsed));
        EXPECT(parsed.plugin == "Starfield.esm");
        EXPECT(parsed.localFormID == 0x5983);

        EXPECT(Config::ParseCanonicalTargetKey("MyMod.esl:80A", parsed));
        EXPECT(parsed.plugin == "MyMod.esl");
        EXPECT(parsed.localFormID == 0x80A);

        EXPECT(!Config::ParseCanonicalTargetKey("NotAPlugin.txt:00005983", parsed));
        EXPECT(!Config::ParseCanonicalTargetKey("Starfield.esm:0x5983", parsed));
        EXPECT(!Config::ParseCanonicalTargetKey("Starfield.esm:01000000", parsed));
        EXPECT(!Config::ParseCanonicalTargetKey("no_colon", parsed));
    }

    void TestNpcOverrideKeys()
    {
        using enum Config::NpcOverrideMode;
        Config::ManagerConfig config;
        config.SetNpcOverride("Starfield.esm:59a7", { kVanilla });
        EXPECT(config.GetNpcOverride("Starfield.esm:59a7").mode == kVanilla);
        EXPECT(config.GetNpcOverride("STARFIELD.ESM:000059A7").mode == kVanilla);
        EXPECT(config.GetNpcOverride("Other.esm:000059A7").mode == kAuto);
        config.SetNpcOverride("Other.esm:59A7", { kVanilla });
        config.SetNpcOverride("starfield.esm:000059A7", { kPack, "New" });
        EXPECT(config.npcOverrides.size() == 2);
        EXPECT(config.GetNpcOverride("Starfield.esm:59A7").pack == "New");
        config.SetNpcOverride("STARFIELD.ESM:059a7", {});
        EXPECT(config.GetNpcOverride("Starfield.esm:000059A7").mode == kAuto);
        EXPECT(config.GetNpcOverride("OTHER.esm:59a7").mode == kVanilla);
    }

    void TestSettingsHandoff()
    {
        using Handoff = Integration::SettingsHandoff;
        using Invocation = Handoff::Invocation;
        struct Result
        {
            Invocation token;
            bool success;
        };
        static std::vector<Result> results;
        static int shows = 0;
        const auto hide = [](Invocation) { return true; };
        const auto show = [](Invocation) { ++shows; return true; };
        const auto refused = [](Invocation) { return false; };
        const auto broken = [](Invocation) -> bool { throw std::runtime_error("dispatch failed"); };
        Handoff handoff{ [](Invocation token, const char* error) noexcept {
            results.push_back({ token, !error });
        } };
        const auto expectResult = [](Invocation token, bool success) {
            EXPECT(results.size() == 1 && results.front().token == token && results.front().success == success);
            results.clear();
        };

        // Registration is only enabled after a usable manager has been published.
        handoff.Open(1, broken);
        expectResult(1, false);
        handoff.Enable();
        handoff.Open(2, hide);
        handoff.Finish(2);  // no show yet
        EXPECT(results.empty() && !handoff.Opening());
        handoff.Finish(2, "timeout");
        handoff.SettingsClosed(show);
        EXPECT(shows == 0);
        expectResult(2, false);

        handoff.Open(3, hide);
        handoff.SettingsClosed(show);
        handoff.SettingsClosed(show);
        EXPECT(results.empty() && shows == 1 && handoff.Opening() == 3);
        handoff.Cancel("load started");
        handoff.Finish(3);
        expectResult(3, false);

        handoff.Open(4, hide);
        handoff.SettingsClosed(show);
        handoff.Finish(3, "late timeout");
        handoff.Finish(3);  // retired movie
        EXPECT(results.empty() && handoff.Opening() == 4);
        handoff.Finish(4);
        handoff.Finish(4, "late timeout");
        expectResult(4, true);

        handoff.Open(5, hide);
        handoff.Cancel("Settings reopened");
        handoff.SettingsClosed(show);
        EXPECT(shows == 2);
        expectResult(5, false);
        handoff.Open(6, refused);
        expectResult(6, false);
        handoff.Open(7, hide);
        handoff.SettingsClosed(refused);
        expectResult(7, false);

        for (Invocation token : { 8, 9 }) {
            try {
                if (token == 8) handoff.Open(token, broken);
                else {
                    handoff.Open(token, hide);
                    handoff.SettingsClosed(broken);
                }
                EXPECT(false);
            } catch (const std::runtime_error& error) {
                EXPECT(std::string_view(error.what()) == "dispatch failed");
            }
            expectResult(token, false);
        }

        handoff.Open(10, hide);
        handoff.SettingsClosed(show);
        handoff.Finish(10, "movie never responded");
        handoff.Finish(10);
        expectResult(10, false);
    }

    void TestSettingsCompletionRace()
    {
        using Handoff = Integration::SettingsHandoff;
        static std::atomic<int> completions{};
        Handoff handoff{ [](Handoff::Invocation, const char*) noexcept { ++completions; } };
        handoff.Enable();
        const auto send = [](Handoff::Invocation) { return true; };
        std::barrier race{ 2 };
        constexpr int rounds = 100;
        std::jthread timer([&] {
            for (int i = 1; i <= rounds; ++i) {
                race.arrive_and_wait();
                handoff.Finish(i, "timeout");
                race.arrive_and_wait();
            }
        });
        for (int i = 1; i <= rounds; ++i) {
            handoff.Open(i, send);
            handoff.SettingsClosed(send);
            EXPECT(handoff.Opening() == static_cast<Handoff::Invocation>(i));
            race.arrive_and_wait();
            handoff.Finish(i);
            race.arrive_and_wait();
            EXPECT(completions == i && !handoff.Opening());
        }
    }

    void TestSettingsIssues()
    {
        using enum Config::IssueSeverity;
        using Integration::BuildStartupIssues;
        const auto path = MakeTempDir("settings_issues") / "manager.json";
        Config::IdentityCatalog catalog;
        catalog.discoveryIssues.push_back({ .code = "package_root_missing" });
        EXPECT(BuildStartupIssues(catalog, Config::LoadManagerConfig(path), {}).empty());

        for (const auto json : { "{", R"({"schemaVersion":99})" }) {
            std::ofstream{ path } << json;
            const auto config = Config::LoadManagerConfig(path);
            const auto issues = BuildStartupIssues(catalog, config, {});
            EXPECT(issues.size() == 1);
            if (issues.empty()) return;
            const auto& issue = issues.front();
            EXPECT(std::string_view(issue.id) == "manager-config" && issue.severity == kWarning);
            EXPECT(issue.title.contains("session") && issue.impact == config.error);
            EXPECT(std::string_view(issue.nextSteps).contains(config.unsupportedVersion ? "compatible" : "Back up"));
        }

        catalog.discoveryIssues.push_back({ .code = "missing_preset" });
        const auto warning = BuildStartupIssues(catalog, {}, {});
        EXPECT(warning.size() == 1 && warning.front().title == "1 pack problem" && warning.front().severity == kWarning);
        catalog.npcs.emplace_back().candidates.emplace_back().issues.push_back({ .severity = kError, .code = "invalid_preset" });
        const auto issues = BuildStartupIssues(catalog, Config::LoadManagerConfig(path), "Save protection unavailable");
        EXPECT(issues.size() == 3);
        const auto find = [&](std::string_view id) {
            return std::ranges::find(issues, id, &Integration::StartupIssue::id);
        };
        const auto packs = find("scan-issues");
        EXPECT(packs != issues.end() && packs->severity == kError && packs->title == "2 pack problems");
        const auto runtime = find("runtime-disabled");
        EXPECT(runtime != issues.end() && runtime->severity == kError && runtime->impact == "Save protection unavailable");
        EXPECT(find("manager-config") != issues.end());

        std::ofstream{ path } << "{}";
        EXPECT(BuildStartupIssues({}, Config::LoadManagerConfig(path), {}).empty());
    }

    void TestManagerConfigParsing()
    {
        using enum Config::NpcOverrideMode;
        const auto dir = MakeTempDir("parsing");
        const auto path = dir / "manager.json";
        const auto load = [&](const std::string_view json) {
            std::ofstream{ path, std::ios::binary } << json;
            return Config::LoadManagerConfig(path);
        };
        EXPECT(load("\xEF\xBB\xBF{\"schemaVersion\":1} \r\n").CanSave());
        EXPECT(!load(R"({"schemaVersion":1} {"packOrder":["Keep"]})").CanSave());
        EXPECT(!load(R"({"npcOverrides":{"Starfield.esm:5983":{"mode":"vanilla"},}})").CanSave());
        EXPECT(!load(R"({"disabledPacks":[],"unknown":true})").CanSave());

        EXPECT(!load(R"({"schemaVersion":99,"schemaVersion":1})").CanSave());
        const auto sections = load(R"({"disabledPacks":["B"],"npcOverrides":{"A.esm:1":{"mode":"vanilla"}},"npcOverrides":{}})");
        EXPECT(!sections.CanSave() && sections.error.contains("npcOverrides"));
        EXPECT(sections.config.IsPackDisabled("B") && sections.config.npcOverrides.empty());
        const auto partial = load(R"({"packOrder":["A",42],"npcOverrides":{"A.esm:1":{"mode":"vanilla"}}})");
        EXPECT(!partial.CanSave() && partial.error.contains("packOrder"));
        EXPECT(partial.config.packOrder.empty() && partial.config.GetNpcOverride("A.esm:1").mode == kVanilla);
        EXPECT(!load(R"({"disabledPacks":[""]})").CanSave());

        for (const auto* entries : {
                 R"("Starfield.esm:5983":{"mode":"vanilla"},"starfield.esm:00005983":{"mode":"pack","pack":"B"})",
                 R"("starfield.esm:00005983":{"mode":"pack","pack":"B"},"Starfield.esm:5983":{"mode":"vanilla"})",
                 R"("Starfield.esm:5983":{"mode":"vanilla"},"Starfield.esm:5983":{"mode":"pack","pack":"B"})",
                 R"("Starfield.esm:5983":{"mode":"vanilla"},"STARFIELD.ESM:5983":{},"Starfield.esm:05983":{"mode":"vanilla"})" }) {
            const auto result = load(std::string{ R"({"npcOverrides":{)" } + entries + "}}");
            EXPECT(!result.CanSave() && result.error.contains("00005983"));
            EXPECT(result.config.GetNpcOverride("Starfield.esm:5983").mode == kAuto);
            EXPECT(result.config.npcOverrides.empty());
        }
        for (const auto* bad : { R"({"mode":"pack"})", R"({"mode":"pack","pack":""})", R"({"mode":"bad"})",
                                 R"({"mode":"vanilla","pack":"A"})", R"({"mode":42})", "false",
                                 R"({"mode":"pack","mode":"vanilla"})", R"({"mode":"pack","pack":"A","pack":"B"})" }) {
            const auto result = load(std::string{ R"({"packOrder":["A"],"disabledPacks":["B"],"npcOverrides":{
                "Absent.esm:123":{"mode":"pack","pack":"Uninstalled"},"Starfield.esm:5983":)" } + bad + "}}");
            EXPECT(!result.CanSave() && result.error.contains("00005983"));
            EXPECT(result.config.npcOverrides.size() == 1);
            EXPECT(result.config.GetNpcOverride("Absent.esm:123").pack == "Uninstalled");
            EXPECT(result.config.IsPackDisabled("B") && result.config.PackPriorityRank("A") == 0);
        }
        const auto invalid = load(R"({"npcOverrides":{"bad":{"mode":"vanilla"}}})");
        EXPECT(!invalid.CanSave() && invalid.error.contains("npcOverrides"));
        const auto missing = load(R"({"npcOverrides":{"Absent.esm:123":{"mode":"pack","pack":"Uninstalled"}}})");
        EXPECT(missing.CanSave() && missing.config.GetNpcOverride("Absent.esm:123").pack == "Uninstalled");
        std::filesystem::remove_all(dir);
    }

    void TestManagerSaveLimit()
    {
        constexpr std::size_t kLimit = 4 * 1024 * 1024;
        const auto dir = MakeTempDir("size");
        const auto path = dir / "manager.json";
        const auto bytes = [&] {
            std::ifstream stream{ path, std::ios::binary };
            return std::string{ std::istreambuf_iterator<char>{ stream }, {} };
        };
        Config::ManagerConfig config;
        config.disabledPacks = { "X" };
        std::string error;
        EXPECT(Config::SaveManagerConfigAtomic(path, config, error));
        config.disabledPacks.front().append(kLimit - std::filesystem::file_size(path), 'X');
        EXPECT(Config::SaveManagerConfigAtomic(path, config, error));
        const auto original = bytes();
        EXPECT(original.size() == kLimit && original.back() == '\n');
        const auto loaded = Config::LoadManagerConfig(path);
        EXPECT(loaded.CanSave() && loaded.config == config);

        {
            auto writer = std::make_shared<Config::AsyncManagerConfigWriter>(path);
            UI::ManagerViewModel vm;
            vm.SetData({ .runtimeOperational = true, .configWriter = writer });
            const auto revision = vm.DataRevision();
            EXPECT(vm.ConsumeChanged() && !vm.ConsumeChanged());
            EXPECT(vm.BuildSnapshot().feedbackBanner.empty());

            // The worker finishes after the last movie poll, with no further menu command.
            config.disabledPacks.front() += 'X';
            writer->ScheduleSave(std::move(config));
            writer->Flush();
            EXPECT(vm.ConsumeChanged() && !vm.ConsumeChanged());
            const auto failed = vm.BuildSnapshot();
            EXPECT(failed.feedbackIsError && failed.feedbackBanner.contains("4 MiB"));
            EXPECT(bytes() == original);
            for (const auto& file : std::filesystem::directory_iterator(dir)) EXPECT(file.path() == path);

            writer->ScheduleSave({ .disabledPacks = { "Retry" } });
            writer->Flush();
            EXPECT(vm.ConsumeChanged() && !vm.ConsumeChanged());
            EXPECT(vm.BuildSnapshot().feedbackBanner.empty());
            EXPECT(vm.DataRevision() == revision);
            EXPECT(Config::LoadManagerConfig(path).config.IsPackDisabled("Retry"));
        }
        std::ofstream{ path, std::ios::binary | std::ios::app } << std::string(kLimit, ' ');
        EXPECT(!Config::LoadManagerConfig(path).CanSave());
        std::filesystem::remove_all(dir);
    }

    void TestManagerConfigPersistence()
    {
        const auto dir = MakeTempDir("persistence");
        const auto path = dir / "manager.json";

        const auto firstRun = Config::LoadManagerConfig(path);
        EXPECT(firstRun.CanSave() && firstRun.config.Empty());
        EXPECT(!Config::LoadManagerConfig({}).CanSave());
        EXPECT(!Config::LoadManagerConfig(dir).CanSave());

        const auto broken = dir / "broken.json";
        for (const auto* json : { "", R"({"schemaVersion":1,"packOrder":["Pack_A")" }) {
            std::ofstream{ broken, std::ios::binary } << json;
            const auto result = Config::LoadManagerConfig(broken);
            EXPECT(!result.CanSave() && !result.unsupportedVersion);
            EXPECT(result.error.contains("manager.json"));
        }
        std::filesystem::remove(broken);

        Config::ManagerConfig cfg{};
        cfg.packOrder = { "Pack_B", "Pack_A", "pack_b" };
        cfg.SetPackDisabled("Pack_C", true);
        cfg.SetNpcOverride("Starfield.esm:5983", { Config::NpcOverrideMode::kPack, "Pack_B" });
        cfg.SetNpcOverride("Starfield.esm:5998", { Config::NpcOverrideMode::kVanilla, {} });

        std::string err;
        EXPECT(Config::SaveManagerConfigAtomic(path, cfg, err));
        EXPECT(err.empty());

#ifdef _WIN32
        const auto locked = ::CreateFileW(path.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        EXPECT(locked != INVALID_HANDLE_VALUE);
        if (locked != INVALID_HANDLE_VALUE) {
            const auto blocked = Config::LoadManagerConfig(path);
            EXPECT(!blocked.CanSave() && !blocked.unsupportedVersion);
            ::CloseHandle(locked);
        }
#endif

        // Confirm no stray temporary files remain after atomic replace.
        std::size_t fileCount = 0;
        for (const auto& entry : std::filesystem::directory_iterator(dir)) {
            ++fileCount;
            EXPECT(entry.path().filename() == "manager.json");
        }
        EXPECT(fileCount == 1);

        const Config::ManagerConfig emptyCfg{};
        EXPECT(emptyCfg.GetNpcOverride("Starfield.esm:00005983").mode == Config::NpcOverrideMode::kAuto);

        const auto loaded = Config::LoadManagerConfig(path);
        EXPECT(loaded.CanSave());
        EXPECT(loaded.config.packOrder.size() == 2);
        EXPECT(loaded.config.packOrder[0] == "Pack_B");
        EXPECT(loaded.config.packOrder[1] == "Pack_A");
        EXPECT(loaded.config.IsPackDisabled("pack_c"));
        EXPECT(loaded.config.GetNpcOverride("starfield.esm:00005983").mode == Config::NpcOverrideMode::kPack);
        EXPECT(loaded.config.GetNpcOverride("starfield.esm:00005983").pack == "Pack_B");
        EXPECT(loaded.config.GetNpcOverride("Starfield.esm:00005998").mode == Config::NpcOverrideMode::kVanilla);

        // Unsupported future schemaVersion must fail cleanly and flag unsupportedVersion,
        // even when future field shapes are incompatible with schemaVersion 1.
        const auto futurePath = dir / "future.json";
        {
            std::ofstream out{ futurePath, std::ios::binary };
            out << R"({"schemaVersion": 99, "packOrder": []})";
        }
        const auto futureRes = Config::LoadManagerConfig(futurePath);
        EXPECT(!futureRes.CanSave() && futureRes.unsupportedVersion);

        const auto futureBreakingPath = dir / "future_breaking.json";
        {
            std::ofstream out{ futureBreakingPath, std::ios::binary };
            out << R"({"schemaVersion": 2, "packOrder": [{"id": "Pack_A"}], "npcOverrides": [1, 2, 3]})";
        }
        const auto futureBreakingRes = Config::LoadManagerConfig(futureBreakingPath);
        EXPECT(!futureBreakingRes.CanSave() && futureBreakingRes.unsupportedVersion);

        // Async coalesced writer must flush the latest config cleanly.
        const auto asyncPath = dir / "async_manager.json";
        {
            Config::AsyncManagerConfigWriter writer{ asyncPath };
            cfg.SetPackDisabled("Pack_C", false);
            writer.ScheduleSave(cfg);
            cfg.SetPackDisabled("Pack_A", true);
            writer.ScheduleSave(cfg);
            writer.Flush();
            EXPECT(writer.LastError().empty());
        }
        const auto asyncLoaded = Config::LoadManagerConfig(asyncPath);
        EXPECT(asyncLoaded.CanSave());
        EXPECT(!asyncLoaded.config.IsPackDisabled("Pack_C"));
        EXPECT(asyncLoaded.config.IsPackDisabled("Pack_A"));

        // Rapid burst + destruction without explicit Flush() must still persist the latest state cleanly.
        const auto burstPath = dir / "burst_manager.json";
        {
            Config::AsyncManagerConfigWriter writer{ burstPath };
            for (int i = 0; i < 16; ++i) {
                Config::ManagerConfig next{};
                next.packOrder = { "Pack_" + std::to_string(i) };
                writer.ScheduleSave(std::move(next));
            }
        }
        const auto burstLoaded = Config::LoadManagerConfig(burstPath);
        EXPECT(burstLoaded.CanSave());
        EXPECT(burstLoaded.config.packOrder.size() == 1);
        EXPECT(burstLoaded.config.packOrder[0] == "Pack_15");

        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }

    void TestPriorityAndSelection()
    {
        using enum Config::CandidateStatus;
        Config::IdentityCatalog catalog;
        Config::ManagerConfig config;
        const std::vector<std::string> installed{ "alpha", "Beta", "Gamma" };
        for (const auto& id : installed) catalog.packs.push_back({ .id = id });
        for (const auto* key : { "Starfield.esm:00005983", "Starfield.esm:00005998" }) {
            auto& npc = catalog.npcs.emplace_back();
            npc.canonicalKey = key;
            npc.targetResolved = true;
            npc.candidates = { { .packID = "Gamma" }, { .packID = "Beta" }, { .packID = "alpha" } };
        }
        auto& sarah = catalog.npcs.front();
        auto& other = catalog.npcs.back();
        const auto winner = [](const Config::CatalogNpc& npc) {
            return npc.candidates.at(npc.activeCandidateIndex.value()).packID;
        };
        Config::RecomputeCatalogState(catalog, config);
        EXPECT(winner(sarah) == "alpha" && winner(other) == "alpha");
        EXPECT(catalog.packs.front().activeCount == 2);
        EXPECT(config.MovePack(installed, "Beta", -1));
        Config::RecomputeCatalogState(catalog, config);
        EXPECT(winner(sarah) == "Beta" && winner(other) == "Beta");

        config.SetNpcOverride(sarah.canonicalKey, { Config::NpcOverrideMode::kPack, "GAMMA" });
        config.SetNpcOverride(other.canonicalKey, { Config::NpcOverrideMode::kVanilla, {} });
        Config::RecomputeCatalogState(catalog, config);
        EXPECT(winner(sarah) == "Gamma" && !other.activeCandidateIndex);
        EXPECT(other.candidates.front().status == kDisabledByNpc);
        config.SetPackDisabled("gamma", true);
        Config::RecomputeCatalogState(catalog, config);
        EXPECT(winner(sarah) == "Beta" && sarah.candidates.back().status == kDisabledByPack);

        config.SetPackDisabled("Gamma", false);
        std::vector<std::string> attempted;
        Config::RecomputeCatalogState(catalog, config, [&](const auto& npc, auto& candidate) {
            EXPECT(npc.canonicalKey == sarah.canonicalKey);
            attempted.push_back(candidate.packID);
            if (candidate.packID == "Gamma") candidate.status = kParseFailed;
        });
        EXPECT(attempted == std::vector<std::string>({ "Gamma", "Beta" }));
        EXPECT(winner(sarah) == "Beta" && sarah.candidates[1].status == kShadowed);
        EXPECT(catalog.packs.back().failedCount == 1);
        EXPECT(catalog.packs[1].shadowedCount == 1);

        attempted.clear();
        Config::RecomputeCatalogState(catalog, config, [&](const auto&, auto& candidate) {
            attempted.push_back(candidate.packID);
            candidate.status = kDependencyFailed;
        });
        EXPECT(attempted == std::vector<std::string>({ "Beta", "alpha" }));
        EXPECT(!sarah.activeCandidateIndex && sarah.SelectionFailed(config));
        EXPECT(!other.SelectionFailed(config));
        config.ResetPackOrder();
        Config::RecomputeCatalogState(catalog, config);
        EXPECT(catalog.packs.front().id == "alpha" && !sarah.activeCandidateIndex);
    }

    void TestOverlayPlanLiveTransitionsAndMenuSuspend()
    {
        using Plan = Runtime::OverlayPlan;
        Plan plan;
        const auto t0 = Plan::Clock::now();

        // Add base 1 with 2 AVM layers, observe actor ref 0x100 -> enters Submit.
        plan.Add(0x5983, 0x1111, 2);
        const Plan::Binding actor{ 0x100, 0x5983, 0x5983, 0xAAAA, 0x1111 };
        EXPECT(plan.Observe(actor, true));
        EXPECT(plan.StageOf(0x5983) == Plan::Stage::Submit);

        // Take Submit -> Finish Submitted -> Compose.
        auto step = plan.TakeReady(t0);
        EXPECT(step.has_value() && step->stage == Plan::Stage::Submit);
        EXPECT(plan.Finish(*step, Plan::Result::Submitted, t0));
        EXPECT(plan.StageOf(0x5983) == Plan::Stage::Compose);

        // Opening pausing menu suspends dispatch and shifts deadline forward on close.
        plan.SetMenuSuspended(true, t0 + std::chrono::seconds(5));
        EXPECT(plan.MenuSuspended());
        EXPECT(!plan.Dispatchable());
        EXPECT(!plan.TakeReady(t0 + std::chrono::seconds(40)).has_value());

        // Resume after 45 seconds in menu: deadline must NOT have expired.
        const auto resumeAt = t0 + std::chrono::seconds(50);
        plan.SetMenuSuspended(false, resumeAt);
        EXPECT(!plan.MenuSuspended());
        auto resumedStep = plan.TakeReady(resumeAt);
        EXPECT(resumedStep.has_value() && resumedStep->stage == Plan::Stage::Compose);
        EXPECT(!resumedStep->Expired(resumeAt));

        // Live switch to an unlayered preset detaches the active compositor slot cleanly.
        // Without forceRefresh, an unlayered unique NPC at Stage::Ready stays bind-only (no redundant work).
        EXPECT(plan.ReplaceSlot(0x5983, 0x1111, 0));
        EXPECT(plan.StageOf(0x5983) == Plan::Stage::Ready);
        EXPECT(!plan.Observe(actor, true, false));
        // With forceRefresh=true (live switch/revert reconcile), the actor is queued for RefreshAppearance.
        EXPECT(plan.Observe(actor, true, true));
        auto readyStep = plan.TakeReady(resumeAt);
        EXPECT(readyStep.has_value() && readyStep->stage == Plan::Stage::Ready);
        EXPECT(plan.Finish(*readyStep, Plan::Result::Applied, resumeAt));

        // Live revert to vanilla removes the slot and clears finished receipt.
        EXPECT(!plan.RemoveSlot(0x5983));
        EXPECT(!plan.StageOf(0x5983).has_value());
        EXPECT(!plan.Outcome(actor).has_value());

        // Adopting a pending live reconcile during GameResetEvent resets all slots to
        // Dormant with token=0 so the next Loaded transition schedules fresh Rebinds.
        plan.Add(0x5983, 0x1111, 2);
        plan.Add(0x5998, 0x2222, 0);
        EXPECT(!plan.TransitionWorld(Plan::Transition::BeginLoad));
        EXPECT(plan.TransitionWorld(Plan::Transition::Reset));
        plan.ResetSlotsForWorldReset({ { 0x5983, 2 }, { 0x226761, 0 } });
        EXPECT(plan.StageOf(0x5983) == Plan::Stage::Dormant);
        EXPECT(plan.StageOf(0x226761) == Plan::Stage::Dormant);
        EXPECT(!plan.StageOf(0x5998).has_value());
        EXPECT(plan.TransitionWorld(Plan::Transition::Loaded));
        EXPECT(plan.StageOf(0x5983) == Plan::Stage::Rebind);
        EXPECT(plan.StageOf(0x226761) == Plan::Stage::Rebind);

        std::size_t rebindCount = 0;
        while (const auto rebindStep = plan.TakeReady(resumeAt)) {
            EXPECT(rebindStep->stage == Plan::Stage::Rebind);
            EXPECT(rebindStep->configuredToken == 0);
            EXPECT(plan.Finish(*rebindStep, Plan::Result::Ready, resumeAt, 0x9999 + rebindCount));
            ++rebindCount;
        }
        EXPECT(rebindCount == 2);
    }

    void TestFailedAppearanceChanges()
    {
        using Plan = Runtime::OverlayPlan;
        using enum Runtime::AppearanceError;
        Plan plan;
        const Plan::Binding actor{ 0x100, 1, 1, 0xAAAA, 0x1111 };
        plan.Add(1, actor.baseToken, 2);
        EXPECT(plan.Observe(actor, true));
        const auto submit = plan.TakeReady(Plan::Clock::now());
        EXPECT(submit && plan.Finish(*submit, Plan::Result::Submitted));

        // A rejection before writing must not retire the old composition.
        EXPECT(!plan.FailChange(1, kMissingOriginal, false));
        EXPECT(plan.StageOf(1) == Plan::Stage::Compose);
        const auto compose = plan.TakeReady(Plan::Clock::now());
        EXPECT(compose && compose->stage == Plan::Stage::Compose);

        // A preview has changed the same base. No late publication may bind the old face.
        EXPECT(plan.FailChange(1, kRejected, true));
        EXPECT(!plan.StageOf(1));
        EXPECT(compose && !plan.Finish(*compose, Plan::Result::Finalized));
        EXPECT(!plan.Observe(actor, true));

        struct Look
        {
            std::string packID;
            std::string presetLabel;
            int preset;
        };
        const Look a{ "A", "one", 1 };
        const Look b{ "B", "two", 2 };
        using Looks = std::unordered_map<std::uint32_t, const Look*>;
        const Looks applied{ { 1, &a }, { 2, &a }, { 3, &a } };
        const Looks previews{ { 1, &b }, { 4, nullptr }, { 5, &b } };
        Looks desired{ { 1, &a }, { 2, &b }, { 6, &b } };

        plan.Add(2, 0x2222, 0);
        EXPECT(!plan.FailChange(2, kIncomplete, false));
        EXPECT(!plan.FailChange(2, kRejected, false));
        EXPECT(plan.Blocked(2));
        EXPECT(!plan.TransitionWorld(Plan::Transition::BeginLoad));
        EXPECT(!plan.TransitionWorld(Plan::Transition::Refused));
        EXPECT(plan.Blocked(2));
        plan.CollectChanges(applied, previews, desired);
        EXPECT(desired == Looks({ { 1, &a }, { 3, nullptr }, { 4, nullptr }, { 5, nullptr }, { 6, &b } }));
        EXPECT(!plan.StageOf(2));
        plan.ReplaceSlot(1, actor.baseToken, 2);
        EXPECT(!plan.Failures().contains(1));
        EXPECT(plan.StageOf(1) == Plan::Stage::Dormant);

        // With no previews left, undoing a selection before dispatch is a no-op.
        auto undo = applied;
        plan.CollectChanges(applied, Looks{}, undo);
        EXPECT(undo.empty());
        Looks vanilla;
        plan.CollectChanges(applied, Looks{}, vanilla);
        EXPECT(vanilla == Looks({ { 1, nullptr }, { 3, nullptr } }));
        EXPECT(plan.TransitionWorld(Plan::Transition::Reset));
        EXPECT(plan.Failures().empty());

        plan.ResetSlotsForWorldReset({ { 1, 2 }, { 3, 0 } });
        plan.TransitionWorld(Plan::Transition::BeginLoad);
        plan.TransitionWorld(Plan::Transition::Loaded);
        const auto rebind = plan.TakeReady(Plan::Clock::now());
        EXPECT(rebind && rebind->stage == Plan::Stage::Rebind);
        if (!rebind) return;
        EXPECT(!plan.FailChange(rebind->id, kIncomplete, false));
        EXPECT(plan.Finish(*rebind, Plan::Result::Disable));
        EXPECT(plan.Blocked(rebind->id));
        const auto remaining = plan.TakeReady(Plan::Clock::now());
        EXPECT(remaining && remaining->id != rebind->id);
    }

    void TestUnavailableLookIsNotVanilla()
    {
        Config::ManagerConfig config;
        Config::IdentityCatalog catalog;
        auto& npc = catalog.npcs.emplace_back();
        npc.canonicalKey = "Starfield.esm:00005983";
        npc.targetResolved = true;
        npc.runtimeFormID = 0x5983;
        npc.displayName = "Sarah";
        npc.candidates.push_back({ .packID = "A", .status = Config::CandidateStatus::kDependencyFailed });
        Config::RecomputeCatalogState(catalog, config);
        EXPECT(npc.SelectionFailed(config));
        config.SetPackDisabled("A", true);
        Config::RecomputeCatalogState(catalog, config);
        EXPECT(!npc.SelectionFailed(config));
        config.SetPackDisabled("A", false);
        config.SetNpcOverride(npc.canonicalKey, { Config::NpcOverrideMode::kVanilla, {} });
        Config::RecomputeCatalogState(catalog, config);
        EXPECT(!npc.SelectionFailed(config));

        config.SetNpcOverride(npc.canonicalKey, {});
        npc.candidates.push_back({ .packID = "B", .avmLayerCount = 2 });
        Config::RecomputeCatalogState(catalog, config);
        EXPECT(!npc.SelectionFailed(config));
        EXPECT(npc.activeCandidateIndex && npc.candidates[*npc.activeCandidateIndex].packID == "B");

        UI::ManagerViewModel vm;
        Runtime::ServiceSnapshot data;
        data.catalog = catalog;
        data.pendingReconcileBases.insert(npc.runtimeFormID);
        vm.SetData(data);
        EXPECT(vm.BuildSnapshot().previewHasAvmPending);
        vm.PreviewFailed(npc.runtimeFormID, Runtime::AppearanceError::kRejected);
        const auto rejected = vm.BuildSnapshot();
        EXPECT(rejected.feedbackIsError && rejected.feedbackBanner.contains("Couldn't apply B"));
        EXPECT(!rejected.previewHasAvmPending);
        data.failures[npc.runtimeFormID] = Runtime::AppearanceError::kIncomplete;
        vm.SetData(data);
        const auto incomplete = vm.BuildSnapshot();
        EXPECT(incomplete.feedbackIsError && incomplete.feedbackBanner.contains("Restart Starfield"));
        EXPECT(!incomplete.previewHasAvmPending);
        data.failures.clear();
        data.runtimeStages[npc.runtimeFormID] = Runtime::OverlayPlan::Stage::Disabled;
        vm.SetData(data);
        EXPECT(!vm.BuildSnapshot().previewHasAvmPending);
        EXPECT(vm.BuildSnapshot().feedbackIsError);
    }

    void TestFriendlyNamesAndPlainIssues()
    {
        EXPECT(UI::FriendlyDisplayName("01_Frontier_Sarah") == "Frontier Sarah");
        EXPECT(UI::FriendlyDisplayName("00-Lovely_Andreja") == "Lovely Andreja");
        EXPECT(UI::FriendlyDisplayName("Weathered_Sam") == "Weathered Sam");
        EXPECT(UI::FriendlyDisplayName("PlainPack") == "PlainPack");
        EXPECT(UI::FriendlyDisplayName("").empty());

        Config::CatalogIssue sliderIssue{};
        sliderIssue.code = "bone_slider_not_found";
        const auto sliderPlain = UI::PlainIssueSummary(sliderIssue);
        EXPECT(sliderPlain.find("slider") != std::string::npos);

        Config::CatalogIssue pluginIssue{};
        pluginIssue.code = "plugin_not_loaded";
        pluginIssue.value = "CustomHair.esm";
        const auto pluginPlain = UI::PlainIssueSummary(pluginIssue);
        EXPECT(pluginPlain.find("CustomHair.esm") != std::string::npos);
    }

    void TestManagerDiagnostics()
    {
        Runtime::ServiceSnapshot data;
        auto& npc = data.catalog.npcs.emplace_back();
        npc.canonicalKey = "Starfield.esm:00005983";
        npc.runtimeFormID = 0x5983;
        npc.targetResolved = true;
        npc.displayName = "Sarah";
        npc.editorID = "CompanionSarahMorgan";
        data.runtimeStages[npc.runtimeFormID] = Runtime::OverlayPlan::Stage::Ready;
        for (const std::string id : { "Alpha", "Beta", "Delta" }) {
            data.catalog.packs.push_back({ .id = id });
            auto& candidate = npc.candidates.emplace_back();
            candidate.packID = id;
            candidate.fileName = id + ".npc";
            candidate.parsed = true;
            if (id == "Delta") continue;
            candidate.status = Config::CandidateStatus::kDependencyFailed;
            candidate.issues.push_back({ .code = "warning", .packID = id, .message = "Unrelated warning" });
            candidate.issues.push_back({ .severity = Config::IssueSeverity::kError,
                .code = "bone_slider_not_found", .packID = id, .value = id + "Slider", .message = "Error from " + id });
        }

        UI::ManagerViewModel vm;
        const auto refresh = [&] {
            Config::RecomputeCatalogState(data.catalog, data.config);
            vm.SetData(data);
            return vm.BuildSnapshot();
        };
        data.config.SetNpcOverride(npc.canonicalKey, { Config::NpcOverrideMode::kPack, "bETa" });
        for (const auto& first : { "Alpha", "Beta" }) {
            data.config.packOrder = { first };
            const auto list = refresh();
            EXPECT(list.attentionCount == 1 && list.rows.back().subtitle == "Beta can't load");
            EXPECT(list.previewLookName == "Delta" && list.attentionBanner.contains("slider"));
            EXPECT(!npc.SelectionFailed(data.config));
            EXPECT(vm.HandleCommand("activate"));
            EXPECT(vm.HandleCommand("toggleTechnical"));
            const auto detail = vm.BuildSnapshot();
            const auto value = [&](std::string_view label) -> std::string_view {
                const auto row = std::ranges::find(detail.technicalRows, label, &UI::TechDetailRow::label);
                return row == detail.technicalRows.end() ? std::string_view{} : row->value;
            };
            EXPECT(value("Failed pack") == "Beta" && value("Failed file") == "Beta.npc");
            EXPECT(value("Detail") == "Error from Beta" && value("Missing IDs") == "BetaSlider");
            EXPECT(value("Active pack") == "Delta" && value("Preset file") == "Delta.npc");
            EXPECT(!detail.choices.empty() && detail.choices.front().sublabel.contains("slider"));
            EXPECT(vm.HandleCommand("back"));
        }

        data.config.SetPackDisabled("Beta", true);
        EXPECT(refresh().attentionCount == 0);
        data.config.SetNpcOverride(npc.canonicalKey, {});
        data.config.SetPackDisabled("Delta", true);
        EXPECT(refresh().rows.back().subtitle == "Alpha can't load");
        data.config.SetPackDisabled("Alpha", true);
        const auto off = refresh();
        EXPECT(off.attentionCount == 0 && off.rows.front().title == "Elsewhere");
        EXPECT(off.rows.back().subtitle == "Original look (pack off)" && off.previewLookName == "Original look");
        EXPECT(off.attentionBanner.empty());
        EXPECT(vm.HandleCommand("activate") && vm.HandleCommand("toggleTechnical"));
        EXPECT(std::ranges::none_of(vm.BuildSnapshot().technicalRows, [](const auto& row) { return row.label == "Error code"; }));
        EXPECT(vm.HandleCommand("back"));

        data.config.SetPackDisabled("Alpha", false);
        EXPECT(refresh().attentionCount == 1);
        data.config.SetNpcOverride(npc.canonicalKey, { Config::NpcOverrideMode::kVanilla, {} });
        EXPECT(refresh().attentionCount == 0);
        data.runtimeStages[npc.runtimeFormID] = Runtime::OverlayPlan::Stage::Disabled;
        const auto disabled = refresh();
        EXPECT(disabled.attentionCount == 1 && !disabled.rows.back().subtitle.contains("Alpha"));
        npc.targetResolved = false;
        EXPECT(refresh().attentionBanner.contains("mod isn't loaded"));
    }

    void TestPackProblems()
    {
        Runtime::ServiceSnapshot data;
        auto& catalog = data.catalog;
        catalog.packs.push_back({ .id = "Example" });
        catalog.discoveryIssues.push_back({ .code = "invalid_reference", .packID = "Example" });

        const auto checkProblem = [&](std::string_view message, std::size_t failed, std::size_t issues) {
            Config::RecomputeCatalogState(catalog, data.config);
            EXPECT(catalog.packs.front().failedCount == failed);
            EXPECT(catalog.packs.front().issueCount == issues);
            UI::ManagerViewModel vm;
            vm.SetData(data);
            EXPECT(vm.HandleCommand("tab", "1"));
            const auto list = vm.BuildSnapshot();
            EXPECT(list.attentionBanner == message);
            EXPECT(list.rows.at(0).subtitle.ends_with(message));
            EXPECT(vm.HandleCommand("activate"));
            EXPECT(vm.BuildSnapshot().attentionBanner == message);
        };
        checkProblem("Check pack files.", 0, 1);

        auto& npc = catalog.npcs.emplace_back();
        npc.targetResolved = true;
        auto& candidate = npc.candidates.emplace_back();
        candidate.packID = "Example";
        candidate.status = Config::CandidateStatus::kDependencyFailed;
        for (const auto* slider : { "Jaw", "Nose", "Chin" }) {
            candidate.issues.push_back({ .code = "bone_slider_not_found", .packID = "Example", .value = slider });
        }
        checkProblem("1 look can't load.", 1, 4);
        catalog.discoveryIssues.clear();
        checkProblem("1 look can't load.", 1, 3);
        catalog.npcs.emplace_back().candidates.push_back({ .packID = "Example" });
        checkProblem("2 looks can't load.", 2, 3);
    }

    void TestManagerViewModelFlow()
    {
        Config::IdentityCatalog catalog{};
        catalog.packs.push_back(Config::CatalogPack{ .id = "01_Frontier_Sarah" });
        catalog.packs.push_back(Config::CatalogPack{ .id = "02_Lovely_Companions" });
        catalog.packs.push_back(Config::CatalogPack{ .id = "03_Weathered_Sam" });

        Config::CatalogNpc sam{};
        sam.canonicalKey = "Starfield.esm:0029D488";
        sam.target = { "Starfield.esm", 0x29D488 };
        sam.runtimeFormID = 0x0029D488;
        sam.displayName = "Sam Coe";
        sam.editorID = "MQ101SamCoe";
        sam.raceName = "Human";
        sam.sex = "Male";
        sam.isUnique = true;
        sam.targetResolved = true;
        sam.candidates.push_back(Config::CatalogCandidate{
            .packID = "03_Weathered_Sam",
            .relativeLabel = "03_Weathered_Sam/Starfield.esm/0029D488.npc",
            .fileName = "0029D488.npc",
            .format = ".npc",
            .status = Config::CandidateStatus::kDependencyFailed,
            .issues = { Config::CatalogIssue{
                .severity = Config::IssueSeverity::kError,
                .code = "bone_slider_not_found",
                .packID = "03_Weathered_Sam",
                .targetKey = "Starfield.esm:0029D488",
                .npcName = "Sam Coe",
                .fileLabel = "03_Weathered_Sam/Starfield.esm/0029D488.npc",
                .value = "Jaw_Width_Extra",
                .message = "Missing slider",
                .hint = Config::DiagnosticHintForCode("bone_slider_not_found")
            } }
        });
        catalog.npcs.push_back(sam);

        Config::CatalogNpc sarah{};
        sarah.canonicalKey = "Starfield.esm:00005983";
        sarah.target = { "Starfield.esm", 0x5983 };
        sarah.runtimeFormID = 0x00005983;
        sarah.displayName = "Sarah Morgan";
        sarah.editorID = "MQ101SarahMorgan";
        sarah.raceName = "Human";
        sarah.sex = "Female";
        sarah.isUnique = true;
        sarah.targetResolved = true;
        sarah.candidates.push_back(Config::CatalogCandidate{
            .packID = "01_Frontier_Sarah",
            .relativeLabel = "01_Frontier_Sarah/Starfield.esm/00005983.json",
            .fileName = "00005983.json",
            .format = ".json",
            .parsed = true,
            .avmLayerCount = 4,
            .headPartCount = 6
        });
        sarah.candidates.push_back(Config::CatalogCandidate{
            .packID = "02_Lovely_Companions",
            .relativeLabel = "02_Lovely_Companions/Starfield.esm/00005983.ref -> Sarah_Studio_V2.json",
            .fileName = "00005983.ref",
            .format = ".ref",
            .referencedPreset = "Sarah_Studio_V2.json"
        });
        catalog.npcs.push_back(sarah);

        Config::CatalogNpc amelia{};
        amelia.canonicalKey = "Starfield.esm:00226761";
        amelia.target = { "Starfield.esm", 0x226761 };
        amelia.runtimeFormID = 0x00226761;
        amelia.displayName = "Amelia Earhart";
        amelia.raceName = "Human";
        amelia.sex = "Female";
        amelia.isUnique = true;
        amelia.targetResolved = true;
        amelia.candidates.push_back(Config::CatalogCandidate{
            .packID = "02_Lovely_Companions",
            .relativeLabel = "02_Lovely_Companions/Starfield.esm/00226761.json",
            .fileName = "00226761.json",
            .format = ".json",
            .parsed = true
        });
        catalog.npcs.push_back(amelia);

        Config::ManagerConfig cfg{};
        Config::RecomputeCatalogState(catalog, cfg);

        std::size_t pendingChanges = 0;
        const auto buildData = [&]() {
            Config::RecomputeCatalogState(catalog, cfg);
            Runtime::ServiceSnapshot ds{};
            ds.catalog = catalog;
            ds.config = cfg;
            ds.nearbyBases.insert(0x00005983);
            ds.runtimeStages.emplace(0x00005983, Runtime::OverlayPlan::Stage::Ready);
            ds.pendingLiveChanges = pendingChanges;
            return ds;
        };

        UI::ManagerViewModel vm{ UI::ManagerCallbacks{
            .togglePack = [&](std::string_view p) {
                cfg.SetPackDisabled(p, !cfg.IsPackDisabled(p));
                ++pendingChanges;
                return true;
            },
            .movePack = [&](std::string_view p, int d) {
                std::vector<std::string> ids{ "01_Frontier_Sarah", "02_Lovely_Companions", "03_Weathered_Sam" };
                if (!cfg.MovePack(ids, p, d)) return false;
                ++pendingChanges;
                return true;
            },
            .resetPackOrder = [&]() {
                cfg.ResetPackOrder();
                return true;
            },
            .setNpcOverride = [&](std::string_view key, const Config::NpcOverride& ov) {
                cfg.SetNpcOverride(key, ov);
                ++pendingChanges;
                return true;
            },
            .refreshData = buildData
        } };
        vm.SetData(buildData());

        // Initial People list groups into: Needs attention (Sam), Nearby (Sarah), Elsewhere (Amelia).
        auto snap = vm.BuildSnapshot();
        EXPECT(snap.tab == UI::ManagerTab::kPeople);
        EXPECT(snap.mode == UI::ViewMode::kList);
        EXPECT(snap.packCount == 3);
        EXPECT(snap.peopleCount == 3);
        EXPECT(snap.attentionCount == 1);
        EXPECT(snap.selectableCount == 3);
        EXPECT(snap.rows.size() == 6); // 3 section headers + 3 people
        EXPECT(snap.rows[0].isHeader && snap.rows[0].title == "Needs attention");
        EXPECT(!snap.rows[1].isHeader && snap.rows[1].title == "Sam Coe");
        EXPECT(snap.rows[1].subtitle == "Weathered Sam can't load");
        EXPECT(snap.rows[1].subtitleKind == UI::StatusKind::kWarning);
        EXPECT(snap.rows[2].isHeader && snap.rows[2].title == "Nearby");
        EXPECT(!snap.rows[3].isHeader && snap.rows[3].title == "Sarah Morgan");
        EXPECT(snap.rows[3].subtitle == "Frontier Sarah");
        EXPECT(snap.rows[3].rightTag == "2 packs");
        EXPECT(snap.rows[4].isHeader && snap.rows[4].title == "Elsewhere");
        EXPECT(!snap.rows[5].isHeader && snap.rows[5].title == "Amelia Earhart");
        EXPECT(snap.previewNpcFormID == 0x0029D488); // Sam selected first
        EXPECT(vm.PreviewNpcFormID() == snap.previewNpcFormID);
        EXPECT(snap.attentionBanner.find("slider") != std::string::npos); // The list already says why

        // Hovering Sarah updates the 3D portrait target without leaving the list.
        EXPECT(vm.HandleCommand("hoverRow", "1"));
        snap = vm.BuildSnapshot();
        EXPECT(snap.mode == UI::ViewMode::kList);
        EXPECT(snap.previewNpcFormID == 0x00005983);
        EXPECT(vm.PreviewNpcFormID() == snap.previewNpcFormID);
        EXPECT(snap.previewNpcName == "Sarah Morgan");
        EXPECT(snap.previewLookName == "Frontier Sarah");
        EXPECT(snap.attentionBanner.empty());

        // Opening Sarah enters detail drawer with technical details hidden by default
        // and reachable as the last selectable choice for gamepad/keyboard navigation.
        EXPECT(vm.HandleCommand("openRow", "1"));
        snap = vm.BuildSnapshot();
        EXPECT(snap.mode == UI::ViewMode::kDetail);
        EXPECT(snap.backLabel == "People");
        EXPECT(snap.detailTitle == "Sarah Morgan");
        EXPECT(snap.detailSubtitle == "Nearby");
        EXPECT(!snap.showTechnical);
        EXPECT(snap.hasTechnical);
        EXPECT(snap.technicalRows.empty());
        EXPECT(snap.choices.size() == 4); // Frontier Sarah, Lovely Companions, Original look, Technical details
        EXPECT(snap.choices[3].isTechnical);

        // Navigate down with D-pad/arrows onto Technical details and press Accept to toggle it.
        EXPECT(vm.HandleCommand("move", "3"));
        snap = vm.BuildSnapshot();
        EXPECT(snap.choices[3].selected);
        EXPECT(vm.HandleCommand("activate"));
        snap = vm.BuildSnapshot();
        EXPECT(snap.showTechnical && !snap.technicalRows.empty());
        EXPECT(vm.HandleCommand("activate"));
        snap = vm.BuildSnapshot();
        EXPECT(!snap.showTechnical);

        // Shortcut toggleTechnical also continues to work.
        EXPECT(vm.HandleCommand("toggleTechnical"));
        snap = vm.BuildSnapshot();
        EXPECT(snap.showTechnical);
        EXPECT(vm.HandleCommand("toggleTechnical"));
        snap = vm.BuildSnapshot();
        EXPECT(!snap.showTechnical);

        // Pointing at a choice moves the one highlight and ignores rows that don't exist.
        EXPECT(vm.HandleCommand("hoverChoice", "1"));
        snap = vm.BuildSnapshot();
        EXPECT(snap.choices[1].selected && !snap.choices[3].selected);
        EXPECT(snap.pendingLiveChanges == 0);
        EXPECT(!vm.HandleCommand("hoverChoice", "9"));

        // Pick Lovely Companions (choice 1) -> fires preview reload callback + sets active.
        EXPECT(vm.HandleCommand("clickChoice", "1"));
        snap = vm.BuildSnapshot();
        EXPECT(snap.pendingLiveChanges == 1);
        EXPECT(snap.choices[1].active);
        EXPECT(snap.feedbackBanner.empty()); // The check mark is the confirmation
        EXPECT(snap.previewLookName == "Lovely Companions");
        EXPECT(snap.choices.size() == 5); // + Automatic + Technical details

        // Switch Sarah to Original look (choice 2).
        EXPECT(vm.HandleCommand("clickChoice", "2"));
        snap = vm.BuildSnapshot();
        EXPECT(snap.choices[2].active);
        EXPECT(snap.previewLookName == "Original look");

        // Back returns to People list.
        EXPECT(vm.HandleCommand("back"));
        snap = vm.BuildSnapshot();
        EXPECT(snap.mode == UI::ViewMode::kList);

        // Open Sam Coe -> plain-English attention banner appears while technical error stays tucked away.
        EXPECT(vm.HandleCommand("openRow", "0"));
        snap = vm.BuildSnapshot();
        EXPECT(snap.detailTitle == "Sam Coe");
        EXPECT(!snap.attentionBanner.empty());
        EXPECT(snap.attentionBanner.find("slider") != std::string::npos);
        EXPECT(!snap.showTechnical);

        // Switch to Packs tab -> lists friendly pack names with priority #1..#3.
        EXPECT(vm.HandleCommand("tab", "1"));
        snap = vm.BuildSnapshot();
        EXPECT(snap.tab == UI::ManagerTab::kPacks);
        EXPECT(snap.mode == UI::ViewMode::kList);
        EXPECT(snap.selectableCount == 3);
        EXPECT(snap.rows[0].title == "Frontier Sarah");
        EXPECT(snap.rows[0].rightTag == "#1");
        EXPECT(snap.rows[1].title == "Lovely Companions");
        EXPECT(snap.rows[1].rightTag == "#2");

        // Open Lovely Companions, move it higher in priority, then jump to its people.
        EXPECT(vm.PreviewNpcFormID() == snap.previewNpcFormID);
        EXPECT(vm.HandleCommand("openRow", "1"));
        snap = vm.BuildSnapshot();
        EXPECT(vm.PreviewNpcFormID() == snap.previewNpcFormID);
        EXPECT(snap.mode == UI::ViewMode::kDetail);
        EXPECT(snap.detailTitle == "Lovely Companions");
        EXPECT(vm.HandleCommand("clickChoice", "1")); // Move higher in priority
        snap = vm.BuildSnapshot();
        EXPECT(snap.detailSubtitle.find("#1") != std::string::npos);

        EXPECT(vm.HandleCommand("back"));
        snap = vm.BuildSnapshot();
        EXPECT(snap.rows.front().selected && snap.rows.front().title == "Lovely Companions");
        EXPECT(vm.HandleCommand("activate"));
        EXPECT(vm.BuildSnapshot().detailTitle == "Lovely Companions");
        EXPECT(vm.HandleCommand("clickChoice", "4")); // Reset order
        EXPECT(vm.HandleCommand("back"));
        EXPECT(vm.BuildSnapshot().rows[1].selected);
        EXPECT(vm.HandleCommand("activate"));
        EXPECT(vm.HandleCommand("clickChoice", "1"));

        // It can't go higher: say why, then clear that once the player moves on.
        EXPECT(!vm.HandleCommand("clickChoice", "1"));
        snap = vm.BuildSnapshot();
        EXPECT(snap.feedbackIsError && snap.feedbackBanner == "Already at the top.");
        EXPECT(vm.HandleCommand("move", "1"));
        EXPECT(vm.BuildSnapshot().feedbackBanner.empty());

        // "See people in this pack" switches to People filtered to 02_Lovely_Companions (Sarah + Amelia).
        EXPECT(vm.HandleCommand("clickChoice", "3"));
        snap = vm.BuildSnapshot();
        EXPECT(snap.tab == UI::ManagerTab::kPeople);
        EXPECT(snap.mode == UI::ViewMode::kList);
        EXPECT(snap.packFilter == "02_Lovely_Companions");
        EXPECT(snap.packFilterFriendly == "Lovely Companions");
        EXPECT(snap.selectableCount == 2);

        // Clear pack filter restores all 3 people.
        EXPECT(vm.HandleCommand("clearPackFilter"));
        snap = vm.BuildSnapshot();
        EXPECT(snap.packFilter.empty());
        EXPECT(snap.selectableCount == 3);

        // toggleTab switches tabs cleanly from list mode and exits detail mode without activating.
        EXPECT(vm.HandleCommand("toggleTab"));
        snap = vm.BuildSnapshot();
        EXPECT(snap.tab == UI::ManagerTab::kPacks);
        EXPECT(snap.mode == UI::ViewMode::kList);

        EXPECT(vm.HandleCommand("openRow", "0"));
        EXPECT(vm.BuildSnapshot().mode == UI::ViewMode::kDetail);
        EXPECT(vm.HandleCommand("toggleTab"));
        snap = vm.BuildSnapshot();
        EXPECT(snap.tab == UI::ManagerTab::kPeople);
        EXPECT(snap.mode == UI::ViewMode::kList);
    }

    void TestChoiceFeedback()
    {
        Runtime::ServiceSnapshot data;
        data.statusBanner = "Session only.";
        auto& catalog = data.catalog;
        catalog.packs = { { .id = "Alpha" }, { .id = "Beta" } };
        auto& npc = catalog.npcs.emplace_back();
        npc.canonicalKey = "Starfield.esm:00005983";
        npc.targetResolved = true;
        npc.runtimeFormID = 0x5983;
        npc.candidates = { { .packID = "Alpha" }, { .packID = "Beta" } };
        const std::vector<std::string> packs{ "Alpha", "Beta" };
        int attempts = 0;
        UI::ManagerViewModel vm{ {
            .togglePack = [&](std::string_view pack) {
                data.config.SetPackDisabled(pack, !data.config.IsPackDisabled(pack));
                return true;
            },
            .movePack = [&](std::string_view pack, int delta) { return data.config.MovePack(packs, pack, delta); },
            .setNpcOverride = [&](std::string_view key, const Config::NpcOverride& choice) {
                EXPECT(key == npc.canonicalKey);
                ++attempts;
                if (attempts == 1) {
                    EXPECT(choice.pack == "Beta");
                    auto& failed = npc.candidates[1];
                    failed.status = Config::CandidateStatus::kDependencyFailed;
                    failed.issues.push_back({ .code = "bone_slider_not_found" });
                    return false;
                }
                if (attempts == 2) return false;
                data.config.SetNpcOverride(key, choice);
                return true;
            },
            .refreshData = [&] {
                Config::RecomputeCatalogState(catalog, data.config);
                return data;
            }
        } };
        vm.Refresh();
        EXPECT(vm.HandleCommand("activate"));
        EXPECT(!vm.HandleCommand("clickChoice", "1"));
        const auto failed = vm.BuildSnapshot();
        EXPECT(!failed.choices[1].enabled && failed.feedbackBanner.contains("slider"));
        EXPECT(!vm.HandleCommand("clickChoice", "1") && attempts == 1);
        EXPECT(!vm.HandleCommand("clickChoice", "0"));
        EXPECT(vm.BuildSnapshot().feedbackIsError);
        EXPECT(vm.HandleCommand("clickChoice", "0"));
        EXPECT(vm.BuildSnapshot().feedbackBanner == data.statusBanner);
        EXPECT(vm.HandleCommand("clickChoice", "3")); // Automatic
        EXPECT(data.config.npcOverrides.empty());

        EXPECT(vm.HandleCommand("tab", "1"));
        EXPECT(vm.HandleCommand("activate"));
        EXPECT(!vm.HandleCommand("clickChoice", "1"));
        EXPECT(vm.BuildSnapshot().feedbackBanner == "Already at the top.");
        EXPECT(vm.HandleCommand("clickChoice", "2"));
        EXPECT(vm.BuildSnapshot().feedbackBanner == data.statusBanner);
        EXPECT(vm.HandleCommand("clickChoice", "0"));
        EXPECT(data.config.IsPackDisabled("Alpha") && !data.config.IsPackDisabled("Beta"));
        EXPECT(!vm.BuildSnapshot().choices.front().active);
        EXPECT(vm.HandleCommand("back"));
        EXPECT(vm.BuildSnapshot().rows[1].selected);

        // Action-rejection feedback takes precedence over a failing preview NPC banner.
        data.failures.emplace(0x5983u, Runtime::AppearanceError::kIncomplete);
        data.runtimeStages.emplace(0x5983u, Runtime::OverlayPlan::Stage::Disabled);
        vm.SetData(data);
        EXPECT(vm.HandleCommand("tab", "0"));
        EXPECT(vm.HandleCommand("activate"));
        EXPECT(!vm.HandleCommand("clickChoice", "0"));
        const auto actionWins = vm.BuildSnapshot();
        EXPECT(actionWins.feedbackIsError && actionWins.feedbackBanner.contains("slider"));
        EXPECT(!vm.HandleCommand("clickChoice", "1"));
        const auto disabledWins = vm.BuildSnapshot();
        EXPECT(disabledWins.feedbackIsError && disabledWins.feedbackBanner.contains("Turn this pack on"));
    }

    void TestListNavigation()
    {
        Runtime::ServiceSnapshot data;
        for (std::uint32_t id = 1; id <= 26; ++id) {
            auto& npc = data.catalog.npcs.emplace_back();
            npc.canonicalKey = Config::CanonicalTargetKey("Starfield.esm", id);
            npc.displayName = "Person " + std::to_string(id);
            npc.targetResolved = true;
            npc.runtimeFormID = id;
            const auto pack = "Pack " + std::to_string(id);
            npc.candidates.emplace_back().packID = pack;
            data.catalog.packs.push_back({ .id = pack, .totalEntries = 1 });
        }
        data.nearbyBases.insert(1);
        UI::ManagerViewModel vm;
        vm.SetData(data);
        const auto checkRow = [&](std::uint32_t id) {
            const auto snap = vm.BuildSnapshot();
            EXPECT(std::ranges::count(snap.rows, true, &UI::SidebarRow::selected) == 1);
            const auto row = std::ranges::find(snap.rows, true, &UI::SidebarRow::selected);
            EXPECT(row != snap.rows.end() && row->title == (snap.tab == UI::ManagerTab::kPeople ? "Person " : "Pack ") + std::to_string(id));
            EXPECT(vm.PreviewNpcFormID() == id && snap.previewNpcFormID == id);
        };

        // One wheel notch puts the Elsewhere header first. Accept must open the visible person below it.
        EXPECT(vm.HandleCommand("scroll", "2"));
        EXPECT(vm.BuildSnapshot().rows.front().isHeader);
        EXPECT(!vm.HandleCommand("hoverRow", "0"));
        checkRow(2);
        EXPECT(vm.HandleCommand("activate"));
        EXPECT(vm.BuildSnapshot().detailTitle == "Person 2");
        data.runtimeStages[2] = Runtime::OverlayPlan::Stage::Disabled;
        vm.SetData(data);
        EXPECT(vm.HandleCommand("back"));
        checkRow(2);
        data.runtimeStages.clear();
        vm.SetData(data);
        checkRow(2);

        EXPECT(vm.HandleCommand("move", "5"));
        EXPECT(vm.HandleCommand("scroll", "2"));
        checkRow(7);
        EXPECT(vm.HandleCommand("scroll", "99"));
        checkRow(10);
        EXPECT(vm.HandleCommand("move", "99"));
        checkRow(26);
        EXPECT(vm.HandleCommand("scroll", "-99"));
        checkRow(15);

        // The last visible row can itself be a header.
        for (auto id = 1u; id <= 15; ++id) data.nearbyBases.insert(id);
        vm.SetData(data);
        EXPECT(vm.HandleCommand("scroll", "2"));
        EXPECT(vm.HandleCommand("move", "1"));
        checkRow(16);
        EXPECT(vm.HandleCommand("scroll", "-2"));
        EXPECT(vm.BuildSnapshot().rows.back().isHeader);
        checkRow(15);

        EXPECT(vm.HandleCommand("tab", "1"));
        EXPECT(vm.HandleCommand("scroll", "99"));
        checkRow(10);
        EXPECT(vm.HandleCommand("activate"));
        EXPECT(vm.BuildSnapshot().detailTitle == "Pack 10");
        EXPECT(vm.HandleCommand("clickChoice", "3"));
        EXPECT(vm.BuildSnapshot().selectableCount == 1);
        checkRow(10);
        EXPECT(vm.HandleCommand("back"));
        EXPECT(vm.BuildSnapshot().selectableCount == 26);

        for (const auto* command : { "toggleTab", "tab" }) {
            EXPECT(vm.HandleCommand("tab", "1"));
            EXPECT(vm.HandleCommand("openRow", "0"));
            EXPECT(vm.HandleCommand("clickChoice", "3"));
            EXPECT(vm.HandleCommand(command, "1"));
            EXPECT(vm.BuildSnapshot().packFilter.empty());
            EXPECT(!vm.HandleCommand("back"));
            EXPECT(vm.HandleCommand("tab", "0"));
            EXPECT(vm.BuildSnapshot().selectableCount == 26);
        }
        EXPECT(vm.HandleCommand("activate"));
        vm.SetData({});
        EXPECT(vm.BuildSnapshot().mode == UI::ViewMode::kList);
        EXPECT(vm.PreviewNpcFormID() == 0 && !vm.HandleCommand("activate"));
    }

    void TestDetailScrollActivateAndPendingAvm()
    {
        Config::IdentityCatalog catalog{};
        Config::CatalogNpc sarah{};
        sarah.canonicalKey = "Starfield.esm:00005983";
        sarah.target = { "Starfield.esm", 0x5983 };
        sarah.runtimeFormID = 0x00005983;
        sarah.displayName = "Sarah Morgan";
        sarah.isUnique = true;
        sarah.targetResolved = true;

        // 10 packs + Original look + Technical details = 12 choices (> kVisibleDetailChoices=9).
        for (int i = 0; i < 10; ++i) {
            const auto id = "Pack_" + std::string(1, static_cast<char>('A' + i));
            catalog.packs.push_back(Config::CatalogPack{ .id = id });
            sarah.candidates.push_back(Config::CatalogCandidate{
                .packID = id,
                .relativeLabel = id + "/Starfield.esm/00005983.json",
                .fileName = "00005983.json",
                .format = ".json",
                .parsed = true,
                .avmLayerCount = 3,
                .headPartCount = 4
            });
        }
        catalog.npcs.push_back(sarah);

        Config::ManagerConfig cfg{};
        std::unordered_set<std::uint32_t> pendingBases;
        std::string lastPinnedPack;

        const auto buildData = [&]() {
            Config::RecomputeCatalogState(catalog, cfg);
            Runtime::ServiceSnapshot ds{};
            ds.catalog = catalog;
            ds.config = cfg;
            ds.runtimeStages.emplace(0x00005983, Runtime::OverlayPlan::Stage::Ready);
            ds.pendingReconcileBases = pendingBases;
            ds.pendingLiveChanges = pendingBases.size();
            return ds;
        };

        UI::ManagerViewModel vm{ UI::ManagerCallbacks{
            .setNpcOverride = [&](std::string_view key, const Config::NpcOverride& ov) {
                cfg.SetNpcOverride(key, ov);
                lastPinnedPack = ov.pack;
                pendingBases.insert(0x00005983);
                return true;
            },
            .refreshData = buildData
        } };
        vm.SetData(buildData());

        // Ready layered NPC with no pending reconcile shows no pending-makeup banner.
        auto snap = vm.BuildSnapshot();
        EXPECT(!snap.previewHasAvmPending);

        // Open Detail view (12 choices, window size 9 -> choiceOffset=0, selected=0).
        EXPECT(vm.HandleCommand("openRow", "0"));
        snap = vm.BuildSnapshot();
        EXPECT(snap.mode == UI::ViewMode::kDetail);
        EXPECT(snap.choiceTotal == 12);
        EXPECT(snap.choiceOffset == 0);

        // Mouse-wheel scroll down 3 -> choiceOffset=3, highlight clamped into visible window [3..11],
        // so pressing activate (Enter / Gamepad A) activates choice 3 (Pack_D) instead of failing silently.
        EXPECT(vm.HandleCommand("scroll", "3"));
        snap = vm.BuildSnapshot();
        EXPECT(snap.choiceOffset == 3);
        EXPECT(!snap.choices.empty() && snap.choices.front().index == 3 && snap.choices.front().selected);

        EXPECT(vm.HandleCommand("activate"));
        EXPECT(lastPinnedPack == "Pack_D");

        // After live switch to a different layered pack while runtimeStages is still Ready,
        // pendingReconcileBases makes previewHasAvmPending true ("Makeup appears when you close").
        snap = vm.BuildSnapshot();
        EXPECT(snap.previewHasAvmPending);

        // Out-of-range clickChoice must fail without moving selection.
        EXPECT(!vm.HandleCommand("clickChoice", "99"));
        const auto afterBadClick = vm.BuildSnapshot();
        EXPECT(afterBadClick.choices.front().index == snap.choices.front().index);
    }

    void TestStudioStoreAndPackPriority()
    {
        static_assert(std::is_trivially_copyable_v<OSFIdentity::API::NpcStatus>);
        static_assert(std::is_trivially_copyable_v<OSFIdentity::API::StudioOverrideEntry>);
        EXPECT(OSFIdentity::API::Supports(OSFIdentity::API::kVersion, OSFIdentity::API::kBaseVersion));
        EXPECT(OSFIdentity::API::Supports(0x00010002u, 0x00010000u));
        EXPECT(!OSFIdentity::API::Supports(0x00010000u, 0x00010001u));
        EXPECT(!OSFIdentity::API::Supports(0x00020000u, OSFIdentity::API::kBaseVersion));

        const auto studioRoot = MakeTempDir("studio_store") / std::filesystem::path(u8"st\u00FCdio_\u65E5\u672C\u8A9E");
        EXPECT(!Config::StudioPresetPath(studioRoot, "NotAPlugin.txt", 0x5983).has_value());
        EXPECT(!Config::StudioPresetPath(studioRoot, "Starfield.esm", 0).has_value());
        EXPECT(!Config::StudioPresetPath(studioRoot, "Starfield.esm", 0x01000000u).has_value());

        const auto sarahPath = Config::StudioPresetPath(studioRoot, "Starfield.esm", 0x5983u);
        EXPECT(sarahPath.has_value());
        EXPECT(sarahPath->filename() == "00005983.npc");

        // Reject empty, oversized, and out-of-root paths.
        {
            std::atomic<int> errorCalls{ 0 };
            auto writer = std::make_shared<Config::AsyncStudioPresetWriter>(
                studioRoot,
                [&](std::string_view) { ++errorCalls; });
            EXPECT(!writer->ScheduleWrite(*sarahPath, ""));
            EXPECT(!writer->ScheduleWrite(*sarahPath, std::string(Config::kMaxPresetBytes + 1, 'a')));
            const auto outsidePath = studioRoot.parent_path() / "Starfield.esm" / "00005983.npc";
            EXPECT(!writer->ScheduleWrite(outsidePath, R"({"escape":true})"));
            EXPECT(!writer->ScheduleDelete(outsidePath));

            EXPECT(writer->ScheduleWrite(*sarahPath, R"({"first":true})"));
            EXPECT(writer->ScheduleWrite(*sarahPath, R"({"second":true})"));
            writer->Flush();
            EXPECT(writer->LastError().empty() && writer->ErrorRevision() == 0 && errorCalls.load() == 0);
            {
                std::ifstream in{ *sarahPath, std::ios::binary };
                std::string body((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                EXPECT(body == R"({"second":true})");
            }

            EXPECT(writer->ScheduleDelete(*sarahPath));
            writer->Flush();
            EXPECT(writer->LastError().empty());
            EXPECT(!std::filesystem::exists(*sarahPath));
            EXPECT(!std::filesystem::exists(sarahPath->parent_path()));
            EXPECT(std::filesystem::exists(studioRoot));

            // Occupy target path with a directory to force an async write error and verify ManagerViewModel surfaces it.
            const auto blockedPath = Config::StudioPresetPath(studioRoot, "Starfield.esm", 0x59A7u);
            EXPECT(blockedPath.has_value());
            std::error_code dirEc;
            std::filesystem::create_directories(*blockedPath, dirEc);
            UI::ManagerViewModel vm;
            vm.SetData({ .runtimeOperational = true, .studioWriter = writer });
            EXPECT(vm.ConsumeChanged() && !vm.ConsumeChanged());
            EXPECT(writer->ScheduleWrite(*blockedPath, R"({"blocked":true})"));
            writer->Flush();
            EXPECT(errorCalls.load() == 1 && writer->ErrorRevision() == 1 && !writer->LastError().empty());
            EXPECT(vm.ConsumeChanged() && !vm.ConsumeChanged());
            const auto snap = vm.BuildSnapshot();
            EXPECT(snap.feedbackIsError && snap.feedbackBanner.contains("CharUI Studio"));
            std::filesystem::remove_all(*blockedPath, dirEc);
        }

        // Destructor flushes pending Studio writes without explicit Flush().
        {
            Config::AsyncStudioPresetWriter writer{ studioRoot };
            EXPECT(writer.ScheduleWrite(*sarahPath, R"({"flushedOnDtor":true})"));
        }
        EXPECT(std::filesystem::exists(*sarahPath));

        // CharUI Studio defaults ahead of all Nexus packs even with empty packOrder,
        // when packOrder omits Studio, and after ResetPackOrder(), while honoring explicit MovePack.
        Config::ManagerConfig cfg;
        Config::IdentityCatalog cat;
        cat.packs.push_back({ .id = "00_ZeroPack" });
        cat.packs.push_back({ .id = "AlphaPack" });
        cat.packs.push_back({ .id = std::string(Config::kStudioPackID) });
        auto& npc = cat.npcs.emplace_back();
        npc.canonicalKey = "Starfield.esm:00005983";
        npc.target = { "Starfield.esm", 0x5983u };
        npc.runtimeFormID = 0x5983u;
        npc.displayName = "Sarah Morgan";
        npc.targetResolved = true;
        npc.candidates.push_back({ .packID = "00_ZeroPack", .status = Config::CandidateStatus::kShadowed });
        npc.candidates.push_back({ .packID = "AlphaPack", .status = Config::CandidateStatus::kShadowed });
        npc.candidates.push_back({ .packID = std::string(Config::kStudioPackID), .status = Config::CandidateStatus::kShadowed });

        Config::RecomputeCatalogState(cat, cfg);
        EXPECT(cat.packs.front().id == Config::kStudioPackID);
        EXPECT(npc.activeCandidateIndex.has_value() && npc.candidates[*npc.activeCandidateIndex].packID == Config::kStudioPackID);

        // Unlisted Studio still outranks explicitly ordered Nexus packs.
        cfg.packOrder = { "AlphaPack", "00_ZeroPack" };
        Config::RecomputeCatalogState(cat, cfg);
        EXPECT(cat.packs.front().id == Config::kStudioPackID);
        EXPECT(cat.packs[1].id == "AlphaPack" && cat.packs[2].id == "00_ZeroPack");

        // Moving Studio down explicitly overrides its default top priority.
        const std::vector<std::string> allPacks{ "00_ZeroPack", "AlphaPack", std::string(Config::kStudioPackID) };
        EXPECT(cfg.MovePack(allPacks, Config::kStudioPackID, 1));
        Config::RecomputeCatalogState(cat, cfg);
        EXPECT(cat.packs[0].id == "AlphaPack" && cat.packs[1].id == Config::kStudioPackID);
        EXPECT(npc.activeCandidateIndex.has_value() && npc.candidates[*npc.activeCandidateIndex].packID == "AlphaPack");

        // ResetPackOrder puts Studio back at top ahead of 00_ZeroPack.
        cfg.ResetPackOrder();
        Config::RecomputeCatalogState(cat, cfg);
        EXPECT(cat.packs.front().id == Config::kStudioPackID);
        EXPECT(cat.packs[1].id == "00_ZeroPack" && cat.packs[2].id == "AlphaPack");

        // Pack technical details shows Studio storage location and deduplicates pack issues.
        cat.discoveryIssues.push_back({ .code = "invalid_preset", .packID = std::string(Config::kStudioPackID), .fileLabel = "f.npc", .message = "empty" });
        cat.discoveryIssues.push_back({ .code = "invalid_preset", .packID = std::string(Config::kStudioPackID), .fileLabel = "f.npc", .message = "empty" });
        UI::ManagerViewModel studioVm;
        studioVm.SetData({ .catalog = cat, .config = cfg, .runtimeOperational = true });
        EXPECT(studioVm.HandleCommand("tab", "1"));
        EXPECT(studioVm.HandleCommand("openRow", "0"));
        EXPECT(studioVm.HandleCommand("toggleTechnical"));
        const auto techSnap = studioVm.BuildSnapshot();
        EXPECT(!techSnap.technicalRows.empty() && techSnap.technicalRows.front().label == "Storage");
        EXPECT(std::ranges::count_if(techSnap.technicalRows, [](const UI::TechDetailRow& r) { return r.label == "invalid_preset"; }) == 1);

        // Disabled packs are excluded from OSF Settings Mod Issues.
        Config::ManagerConfigLoadResult cfgLoad;
        cfgLoad.config.SetPackDisabled(Config::kStudioPackID, true);
        const auto disabledIssues = Integration::BuildStartupIssues(cat, cfgLoad, {});
        EXPECT(disabledIssues.empty());
        cfgLoad.config.SetPackDisabled(Config::kStudioPackID, false);
        const auto enabledIssues = Integration::BuildStartupIssues(cat, cfgLoad, {});
        EXPECT(enabledIssues.size() == 1 && std::string_view(enabledIssues.front().id) == "scan-issues");

        std::error_code ec;
        std::filesystem::remove_all(studioRoot.parent_path(), ec);
    }
}

int main()
{
    TestCanonicalTargetKey();
    TestNpcOverrideKeys();
    TestManagerConfigParsing();
    TestSettingsIssues();
    TestSettingsHandoff();
    TestSettingsCompletionRace();
    TestManagerSaveLimit();
    TestManagerConfigPersistence();
    TestPriorityAndSelection();
    TestOverlayPlanLiveTransitionsAndMenuSuspend();
    TestFailedAppearanceChanges();
    TestUnavailableLookIsNotVanilla();
    TestFriendlyNamesAndPlainIssues();
    TestManagerDiagnostics();
    TestPackProblems();
    TestManagerViewModelFlow();
    TestListNavigation();
    TestChoiceFeedback();
    TestDetailScrollActivateAndPendingAvm();
    TestStudioStoreAndPackPriority();

    if (g_failures > 0) {
        std::cerr << g_failures << " test check(s) failed.\n";
        return EXIT_FAILURE;
    }
    std::cout << "[identity-manager-tests] all checks passed\n";
    return EXIT_SUCCESS;
}
