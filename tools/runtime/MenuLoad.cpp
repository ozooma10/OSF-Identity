// Private fixture driver. No console or input simulation. A one-shot signal
// from the runner can request only its fixed alternate save at the Main Menu.
#include <REL/FHookStore.h>
#include <REL/THook.h>
#include <optional>
#include <Windows.h>

SFSE_PLUGIN_VERSION = []() noexcept {
    SFSE::PluginVersionData version{};
    version.PluginName("OSFIdentityMenuLoad");
    version.PluginVersion({ 1, 0, 0 });
    version.AuthorName("OSF");
    version.UsesAddressLibrary(true);
    version.CompatibleVersions({ { 1, 16, 244, 0 } });
    return version;
}();

namespace
{
    using Manager = RE::BGSSaveLoadManager;
    HANDLE request{};

    std::optional<REL::THook<void()>>& PumpHook()
    {
        (void)REL::FHookStore::GetSingleton();
        static std::optional<REL::THook<void()>> hook;
        return hook;
    }

    // The gameplay task queue can stop draining at the title screen. The
    // engine's request pump still runs here. Post once for its next pass.
    void Pump() noexcept
    {
        try {
            (*PumpHook())();
            static bool finished{};
            static ULONGLONG deadline{};
            if (finished) return;
            if (!deadline) {
                if (WaitForSingleObject(request, 0) != WAIT_OBJECT_0) return;
                deadline = GetTickCount64() + 15000;
                REX::INFO("Alternate fixture signal received in Main update");
            }
            if (GetTickCount64() >= deadline) {
                finished = true;
                REX::ERROR("No idle Main Menu load window");
                return;
            }
            auto* ui = RE::UI::GetSingleton();
            auto* manager = Manager::GetSingleton();
            if (!ui || !manager || !ui->IsMenuOpen("MainMenu") || manager->queuedTasks.underlying()) return;
            finished = true;
            // Steam .244, 67179+143 and 99477+21 call this request with a
            // narrow basename. 98699+147 queues bit 14 for the ordinary
            // load pump (98691+707), including begin and refusal events.
            using Request = void (*)(Manager*, const char*, std::uint32_t);
            REL::Relocation<Request> load{ REL::ID(98699) };
            REX::INFO("Requesting alternate Identity fixture");
            load(manager, "identityalternate", 0);
        } catch (...) { REX::ERROR("Fixture load request failed"); }
    }

}

SFSE_PLUGIN_LOAD(const SFSE::LoadInterface* sfse)
{
    try {
        SFSE::Init(sfse, SFSE::InitInfo{ .trampoline = true, .trampolineSize = 32 });
        const auto name = L"Local\\OSFIdentityMenuLoad-" + std::to_wstring(GetCurrentProcessId());
        request = CreateEventW(nullptr, FALSE, FALSE, name.c_str());
        if (!request) return false;
        if (GetLastError() == ERROR_ALREADY_EXISTS) {
            CloseHandle(request);
            request = nullptr;
            return false;
        }
        auto& hook = PumpHook();
        hook.emplace("Identity test load pump", REL::ID(99392), 0x205, &Pump);
        if (hook->Init() && hook->Enable()) return true;
        hook.reset();
    } catch (...) { PumpHook().reset(); }
    if (request) CloseHandle(request);
    return false;
}
