// Private fixture driver. No console or input simulation. A one-shot signal
// from the runner can request only its fixed alternate save at the Main Menu.
#include <Windows.h>
#include "TestBindings.h"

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
    using Queue = RE::BSService::TaskQueue;
    using Manager = RE::BGSSaveLoadManager;
    HANDLE request{};
    std::atomic<bool> queued{};
    std::atomic<ULONGLONG> deadline{};

    void Load() noexcept
    {
        try {
            if (GetTickCount64() >= deadline || !Queue::IsQueueEnabled() ||
                Queue::GetDrainOwnerThreadID() != GetCurrentThreadId()) return;
            auto* ui = RE::UI::GetSingleton();
            auto* manager = Manager::GetSingleton();
            if (!ui || !manager || !ui->IsMenuOpen("MainMenu") || manager->queuedTasks.underlying()) {
                queued = false;
                return;
            }
            // Steam .244, 67179+143 and 99477+21 call this request with a
            // narrow basename. 98699+147 queues bit 14 for the ordinary
            // load pump (98691+707), including begin and refusal events.
            using Request = void (*)(Manager*, const char*, std::uint32_t);
            REL::Relocation<Request> load{ REL::ID(98699) };
            REX::INFO("Requesting alternate Identity fixture");
            load(manager, "identityalternate", 0);
        } catch (...) { REX::ERROR("Fixture load request failed"); }
    }

    void Pump() noexcept
    {
        try {
            if (queued) return;
            if (!deadline) {
                if (WaitForSingleObject(request, 0) != WAIT_OBJECT_0) return;
                deadline = GetTickCount64() + 15000;
            }
            auto* queue = Queue::GetSingleton();
            if (GetTickCount64() >= deadline || !queue || !Queue::IsQueueEnabled() ||
                Queue::GetDrainOwnerThreadID() == GetCurrentThreadId() || queued.exchange(true)) return;
            queue->AddTask([]() noexcept { Load(); });
        } catch (...) { queued = false; }
    }


}

SFSE_PLUGIN_LOAD(const SFSE::LoadInterface* sfse)
{
    try {
        if (sfse->RuntimeVersion() != REL::Version{ 1, 16, 244, 0 }) return false;
        SFSE::Init(sfse, SFSE::InitInfo{ .hook = false });
        if (!SFSE::GetTaskInterface() || !TestBindings::Supported({
                { 98699, 0x1851E00 }, { 98691, 0x18501B0 }, { 883588, 0x5E6D6E8 },
                { 937580, 0x5FD9B80 }, { 130475, 0x2544EC0 } })) return false;
        const auto name = L"Local\\OSFIdentityMenuLoad-" + std::to_wstring(GetCurrentProcessId());
        request = CreateEventW(nullptr, FALSE, FALSE, name.c_str());
        if (!request || GetLastError() == ERROR_ALREADY_EXISTS) return false;
        SFSE::GetTaskInterface()->AddPermanentTask(Pump);
        return true;
    } catch (...) { return false; }
}
