// Private observer. No disk access, allocations or engine calls on the sampling path.
#include <REL/FHookStore.h>
#include <REL/THook.h>
#include <Windows.h>
#include <intrin.h>
#include "TestBindings.h"

SFSE_PLUGIN_VERSION = []() noexcept {
    SFSE::PluginVersionData version{};
    version.PluginName("OSFIdentityFrames");
    version.PluginVersion({ 1, 0, 0 });
    version.AuthorName("OSF");
    version.UsesAddressLibrary(true);
    version.CompatibleVersions({ { 1, 16, 244, 0 } });
    return version;
}();

namespace
{
    struct Frame { LONGLONG tick; LONG status; UINT sync; };
    struct Buffer {
        DWORD pid;
        volatile LONG count, error, installed;
        LONGLONG frequency, processStart;
        Frame frames[131072];
    };
    static_assert(sizeof(Frame) == 16 && offsetof(Buffer, frames) == 32);
    Buffer* data{};
    std::uintptr_t engineReturn{};
    std::atomic<void*> firstChain{};
    std::atomic_flag installing{};

    using Create = std::uintptr_t(void*, void*, void**, void*);
    using Present = HRESULT(void*, UINT, UINT);
    template <class T> auto& Slot()
    {
        (void)REL::FHookStore::GetSingleton();
        static std::optional<T> hook;
        return hook;
    }
    using Factory = REL::THook<Create>;
    using Swap = REL::THookVFT<Present>;

    HRESULT OnPresent(void* chain, UINT sync, UINT flags) noexcept
    {
        // The upscaler can present a second swap chain through this same vtable.
        const bool game = reinterpret_cast<std::uintptr_t>(_ReturnAddress()) == engineReturn && !(flags & 1);
        LARGE_INTEGER time{};
        if (game) QueryPerformanceCounter(&time);
        HRESULT result{};
        try {
            result = (*Slot<Swap>())(chain, sync, flags);
        } catch (...) {
            InterlockedExchange(&data->error, 1);
            return E_FAIL;
        }
        if (game) {
            void* empty = nullptr;
            if (!firstChain.compare_exchange_strong(empty, chain) && empty != chain) {
                InterlockedExchange(&data->error, 2);
                return result;
            }
            // Single renderer producer. Commit only when the Present has returned.
            const LONG i = data->count;
            if (i >= 131072) InterlockedExchange(&data->error, 3);
            else {
                data->frames[i] = { time.QuadPart, result, sync };
                InterlockedIncrement(&data->count);
            }
        }
        return result;
    }

    std::uintptr_t OnCreate(void* device, void* desc, void** wrapper, void* arg) noexcept
    {
        std::uintptr_t result{};
        try {
            result = (*Slot<Factory>())(device, desc, wrapper, arg);
            // Steam .244 143272+AFB stores the wrapper through R8. Its +40
            // member is the DXGI swap chain. Present is COM slot 8.
            if (!wrapper || !*wrapper) return result;
            auto chain = *reinterpret_cast<std::uintptr_t**>(static_cast<char*>(*wrapper) + 0x40);
            if (!chain || !*chain || installing.test_and_set()) return result;
            auto& hook = Slot<Swap>();
            const auto base = REX::FModule::GetExecutingModule().GetBaseAddress();
            hook.emplace("Identity frame samples", REL::Offset{ *chain - base }, 8, &OnPresent);
            if (!hook->Init() || !hook->Enable()) {
                hook.reset();
                InterlockedExchange(&data->error, 4);
            } else InterlockedExchange(&data->installed, 1);
        } catch (...) {
            InterlockedExchange(&data->error, 5);
        }
        return result;
    }
}

SFSE_PLUGIN_LOAD(const SFSE::LoadInterface* sfse)
{
    try {
        if (sfse->RuntimeVersion() != REL::Version{ 1, 16, 244, 0 }) return false;
        SFSE::Init(sfse, SFSE::InitInfo{ .trampoline = true, .trampolineSize = 32 });
        if (!TestBindings::Supported({ { 141996, 0x299A440 }, { 143272, 0x2A307F0 },
                { 142976, 0x2A0EE40 } })) return false;
        engineReturn = REL::ID(142976).address() + 0x106;
        constexpr BYTE site[]{0x48,0x8B,0x4F,0x40,0x44,0x8B,0x47,0x54,0x8B,0x57,0x50,0x48,0x8B,0x01,0xFF,0x50,0x40};
        if (std::memcmp(reinterpret_cast<void*>(engineReturn - sizeof(site)), site, sizeof(site))) return false;
        FILETIME start{}, exit{}, kernel{}, user{};
        LARGE_INTEGER freq{};
        if (!GetProcessTimes(GetCurrentProcess(), &start, &exit, &kernel, &user) || !QueryPerformanceFrequency(&freq)) return false;
        auto name = L"Local\\OSFIdentityFrames-" + std::to_wstring(GetCurrentProcessId());
        const auto file = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Buffer), name.c_str());
        if (!file || GetLastError() == ERROR_ALREADY_EXISTS) return false;
        data = static_cast<Buffer*>(MapViewOfFile(file, FILE_MAP_WRITE, 0, 0, sizeof(Buffer)));
        if (!data) return false;
        data->pid = GetCurrentProcessId();
        data->frequency = freq.QuadPart;
        std::memcpy(&data->processStart, &start, sizeof(start));
        auto& hook = Slot<Factory>();
        hook.emplace("Identity frame observer", REL::ID(141996), 0x130, &OnCreate);
        if (hook->Init() && hook->Enable()) return true;
        hook.reset();
    } catch (...) {}
    return false;
}
