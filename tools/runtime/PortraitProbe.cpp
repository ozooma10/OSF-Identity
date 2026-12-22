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
    enum class Request : DWORD
    {
        kOpen, kRead, kOther, kClose, kClosed, kOrbit, kZoom, kRight, kDetails, kOriginal, kPack, kPacks,
        kScroll, kBack, kShowPeople, kToggleTab, kMoveUp, kMoveDown, kResetOrder, kTechnical, kNext, kPrevious, kEnd
    };
    constexpr std::array kSignals{
        L"Open", L"Read", L"Other", L"Close", L"Closed", L"Orbit", L"Zoom", L"Right", L"Details", L"Original", L"Pack", L"Packs",
        L"Scroll", L"Back", L"ShowPeople", L"ToggleTab", L"MoveUp", L"MoveDown", L"ResetOrder", L"Technical", L"Next", L"Previous", L"End"
    };
    static_assert(kSignals.size() == static_cast<std::size_t>(Request::kEnd) + 1);

    struct VisibleSelection final : Value::ArrayVisitor
    {
        void Visit(std::uint32_t, const Value& row) override
        {
            Value selected, label;
            if (row.GetMember("selected", &selected) && selected.IsBoolean() && selected.GetBoolean() &&
                row.GetMember("title", &label) && label.IsString()) {
                ++count;
                title = label.GetString();
            }
        }

        std::uint32_t count{};
        std::string title;
    };

    // Read the displayed page, including wrapping and pagination performed by AS3.
    void ReadVisibleText(Value& node, std::string& out)
    {
        Value visible, text, count;
        if (node.GetMember("visible", &visible) && visible.IsBoolean() && !visible.GetBoolean()) return;
        if (node.GetMember("text", &text) && text.IsString()) {
            out += text.GetString();
            out += '|';
        }
        if (!node.GetMember("numChildren", &count)) return;
        const int children = count.IsInt() ? count.GetInt() : count.IsUInt() ? static_cast<int>(count.GetUInt()) :
            count.IsNumber() ? static_cast<int>(count.GetNumber()) : 0;
        for (int i = 0; i < children; ++i) {
            Value child;
            const Value index(i);
            if (node.Invoke("getChildAt", &child, &index, 1) && child.IsObject()) ReadVisibleText(child, out);
        }
    }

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
        if (request == kRight) {
            const Value args[]{ Value("Right"), Value(true) };
            const bool accepted = menu->menuObj.Invoke("ProcessUserEvent", &result, args, 2) &&
                result.IsBoolean() && result.GetBoolean();
            REX::INFO("Portrait command Right accepted={}", accepted);
            return;
        }
        if (request >= kDetails && request < kEnd) {
            struct Command { const char* name; const char* arg; };
            static constexpr Command commands[]{
                { "activate", "" }, { "clickChoice", "1" }, { "clickChoice", "0" }, { "tab", "1" },
                { "scroll", "2" }, { "back", "" }, { "clickChoice", "3" }, { "toggleTab", "" },
                { "clickChoice", "1" }, { "clickChoice", "2" }, { "clickChoice", "4" },
                { "toggleTechnical", "" }, { "move", "1" }, { "move", "-1" }
            };
            static_assert(std::size(commands) == static_cast<DWORD>(kEnd) - static_cast<DWORD>(kDetails));
            const auto& command = commands[static_cast<DWORD>(request) - static_cast<DWORD>(kDetails)];
            const Value args[]{ Value(command.name), Value(command.arg) };
            if (!code.Invoke("command", &result, args, 2) || !result.IsBoolean()) {
                REX::ERROR("Manager command invocation failed");
                return;
            }
            REX::INFO("Portrait command {} {} accepted={}", command.name, command.arg, result.GetBoolean());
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
        Value technical;
        if (result.GetMember("showTechnical", &technical) && technical.IsBoolean() && technical.GetBoolean()) {
            std::string page;
            ReadVisibleText(menu->menuObj, page);
            REX::INFO("Visible details [{}]", page);
        }
        Value tab, offset, item, total, filter, title, subtitle, rows, problems;
        if (result.GetMember("attentionCount", &problems) && problems.IsNumber() &&
            result.GetMember("tab", &tab) && tab.IsNumber() &&
            result.GetMember("flatOffset", &offset) && offset.IsNumber() &&
            result.GetMember("selectedItem", &item) && item.IsNumber() &&
            result.GetMember("selectableCount", &total) && total.IsNumber() &&
            result.GetMember("packFilter", &filter) && filter.IsString() &&
            result.GetMember("detailTitle", &title) && title.IsString() &&
            result.GetMember("detailSubtitle", &subtitle) && subtitle.IsString() &&
            result.GetMember("rows", &rows) && rows.IsArray()) {
            VisibleSelection selection;
            rows.VisitElements(&selection);
            REX::INFO("Navigation tab={} offset={} item={} total={} highlights={} row=[{}] filter=[{}] detail=[{}] subtitle=[{}] problems={}",
                tab.GetNumber(), offset.GetNumber(), item.GetNumber(), total.GetNumber(), selection.count,
                selection.title, filter.GetString(), title.GetString(), subtitle.GetString(), problems.GetNumber());
        }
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
            if (index == WAIT_TIMEOUT) continue;
            if (index == WAIT_FAILED || index >= static_cast<DWORD>(Request::kEnd)) return;
            if (!GetModuleHandleW(L"OSFTestHarness.dll")) return;
            auto* queue = Queue::GetSingleton();
            if (!queue || !Queue::IsQueueEnabled() || Queue::GetDrainOwnerThreadID() == GetCurrentThreadId()) {
                REX::WARN("Portrait probe queue unavailable");
                continue;
            }
            queue->AddTask([request = static_cast<Request>(index), deadline = GetTickCount64() + 2000] {
                if (Queue::GetDrainOwnerThreadID() != GetCurrentThreadId()) return;
                if (GetTickCount64() > deadline) {
                    REX::WARN("Portrait probe request {} expired before drain", static_cast<unsigned>(request));
                    return;
                }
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
