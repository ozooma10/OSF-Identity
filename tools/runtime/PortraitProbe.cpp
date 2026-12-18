#include <RE/Starfield.h>
#include <SFSE/SFSE.h>
#include <Windows.h>
#include <array>
#include <thread>

SFSE_PLUGIN_VERSION = []() noexcept {
    SFSE::PluginVersionData version{};
    version.PluginName("OSFPortraitProbe");
    version.PluginVersion({ 1, 0, 0 });
    version.AuthorName("OSF");
    version.UsesAddressLibrary(true);
    version.CompatibleVersions({ { 1, 16, 244, 0 } });
    return version;
}();

// Test-only observer and command driver. The harness addresses the owned game by PID.
namespace
{
    using Value = RE::Scaleform::GFx::Value;
    using Queue = RE::BSService::TaskQueue;
    enum class Request : DWORD { kOpen, kRead, kOther, kClose, kClosed, kOrbit, kZoom, kDetails, kOriginal, kPack, kPacks, kEnd };
    constexpr std::array kSignals{ L"Open", L"Read", L"Other", L"Close", L"Closed", L"Orbit", L"Zoom", L"Details", L"Original", L"Pack", L"Packs", L"End" };

    void Process(Request request)
    {
        using enum Request;
        auto* ui = RE::UI::GetSingleton();
        auto* messages = RE::UIMessageQueue::GetSingleton();
        const RE::BSFixedString name{ "OSFIdentityManagerMenu" };
        if (!ui || !messages || !ui->IsMenuRegistered(name)) {
            REX::ERROR("Identity menu unavailable");
            return;
        }
        const bool open = ui->IsMenuOpen(name);
        if (request == kClosed) {
            REX::INFO("Portrait probe closed={}", !open);
            return;
        }
        if (request == kOpen || request == kClose) {
            if (open == (request == kOpen)) {
                REX::ERROR("Unexpected menu state");
                return;
            }
            messages->AddMessage(name, open ? RE::UI_MESSAGE_TYPE::kHide : RE::UI_MESSAGE_TYPE::kShow);
            return;
        }

        if (!open) {
            REX::WARN("Portrait probe menu not open");
            return;
        }
        auto menu = ui->GetMenu(name);
        Value code, result;
        if (!menu || !menu->menuObj.IsObject() || !menu->menuObj.GetMember("BGSCodeObj", &code) || !code.IsObject()) {
            REX::WARN("Portrait probe waiting for movie");
            return;
        }
        if (request == kOrbit || request == kZoom) {
            const bool zoom = request == kZoom;
            const Value args[]{ Value(zoom ? 0.0 : 1.08), Value(0.0), Value(zoom ? 0.16 : 0.0) };
            for (int i = 0; i < (zoom ? 13 : 1); ++i) {
                if (!code.Invoke("orbit", &result, args, 3) || !result.IsBoolean() || !result.GetBoolean()) {
                    REX::ERROR("Portrait probe orbit rejected");
                    return;
                }
            }
            REX::INFO("Portrait probe {} accepted", zoom ? "zoom" : "rotation");
            return;
        }
        if (request >= kDetails && request <= kPacks) {
            const auto* command = request == kDetails ? "activate" : request == kPacks ? "tab" : "clickChoice";
            const auto* argument = request == kDetails ? "" : request == kPack ? "0" : "1";
            const Value args[]{ Value(command), Value(argument) };
            const bool accepted = code.Invoke("command", &result, args, 2) && result.IsBoolean() && result.GetBoolean();
            REX::INFO("Portrait command {} {} accepted={}", args[0].GetString(), args[1].GetString(), accepted);
            return;
        }
        const Value force(true);
        Value state, npc, count, valid, look, pending, feedback, attention;
        if (!code.Invoke("pollState", &result, &force, 1) || !result.IsObject() ||
            !result.GetMember("previewState", &state) || !state.IsNumber() ||
            !result.GetMember("previewNpcName", &npc) || !npc.IsString() ||
            !result.GetMember("previewHasNpc", &valid) || !valid.IsBoolean() ||
            !result.GetMember("peopleCount", &count) || !count.IsNumber() ||
            !result.GetMember("pendingChanges", &pending) || !pending.IsNumber() ||
            !result.GetMember("attentionBanner", &attention) || !attention.IsString() ||
            !result.GetMember("feedbackBanner", &feedback) || !feedback.IsString() ||
            !result.GetMember("previewLookName", &look) || !look.IsString()) {
            REX::WARN("Portrait probe has no snapshot");
            return;
        }
        if (request == kOther) {
            Value selected;
            if (count.GetNumber() != 2 || !result.GetMember("selectedItem", &selected) || !selected.IsNumber()) {
                REX::WARN("Expected two selectable portrait fixtures");
                return;
            }
            const Value args[]{ Value("move"), Value(selected.GetNumber() == 0 ? "1" : "-1") };
            const bool moved = code.Invoke("command", &result, args, 2) && result.IsBoolean() && result.GetBoolean();
            REX::INFO("Portrait probe moved={}", moved);
            return;
        }
        REX::INFO("Portrait probe state={} count={} target={} name=[{}] look=[{}] pending={} feedback=[{}] attention=[{}]",
            state.GetNumber(), count.GetNumber(), valid.GetBoolean(), npc.GetString(), look.GetString(), pending.GetNumber(),
            feedback.GetString(), attention.GetString());
        for (auto id : { 0x5983u, 0x59A7u }) {
            if (auto* base = RE::TESForm::LookupByID<RE::TESNPC>(id)) {
                REX::INFO("Base {:08X} morph={},{},{} layers={} hair=[{}] skin={}", id,
                    base->morphWeight.thin, base->morphWeight.muscular, base->morphWeight.fat,
                    base->tintAVMData.size(), base->hairColor.c_str(), base->skinToneIndex);
            }
        }
    }

    void Listen()
    {
        std::array<HANDLE, kSignals.size()> events{};
        const REX::TScopeExit release{ [&] { for (auto event : events) if (event) CloseHandle(event); } };
        for (std::size_t i = 0; i < events.size(); ++i) {
            const auto signal = std::format(L"Local\\OSFPortraitProbe-{}-{}", GetCurrentProcessId(), kSignals[i]);
            events[i] = CreateEventW(nullptr, FALSE, FALSE, signal.c_str());
            if (!events[i] || GetLastError() == ERROR_ALREADY_EXISTS) {
                REX::ERROR("Cannot create private portrait signal");
                return;
            }
        }
        for (;;) {
            const auto index = WaitForMultipleObjects(static_cast<DWORD>(events.size()), events.data(), FALSE, 300000);
            if (index >= static_cast<DWORD>(Request::kEnd)) return;
            if (!GetModuleHandleW(L"OSFTestHarness.dll")) return;
            auto* queue = Queue::GetSingleton();
            if (!queue || !Queue::IsQueueEnabled() || Queue::GetDrainOwnerThreadID() == GetCurrentThreadId()) {
                REX::WARN("Portrait probe queue unavailable");
                continue;
            }
            queue->AddTask([request = static_cast<Request>(index), deadline = GetTickCount64() + 2000] {
                if (Queue::GetDrainOwnerThreadID() != GetCurrentThreadId() || GetTickCount64() > deadline) return;
                try {
                    Process(request);
                } catch (const std::exception& error) {
                    REX::ERROR("Portrait probe failed ({})", error.what());
                }
            });
        }
    }
}

SFSE_PLUGIN_LOAD(const SFSE::LoadInterface* sfse)
{
    SFSE::Init(sfse, { .hook = false });
    std::thread(Listen).detach();
    return true;
}
