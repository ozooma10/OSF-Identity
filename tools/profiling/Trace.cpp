#include "Trace.h"

#include <Windows.h>
#include <atomic>
#include <cstring>
#include <string>

// One writable mapping in the private process, read by its owning runner.
// Records are append-only. Readers accept only a fully published prefix.
namespace IdentityPerf
{
    namespace
    {
        constexpr ID capacity = 131072;
        struct Record
        {
            volatile LONG committed;
            DWORD thread;
            Tick start, inclusive, self;
            ID subject, generation;
            char name[32];
            std::uint64_t ticket;
        };
        struct Mapping
        {
            char magic[8];
            ID pid, limit;
            Tick frequency, origin;
            volatile LONG claimed, overflow;
            Record entries[capacity];
        };
        static_assert(sizeof(Record) == 80 && offsetof(Mapping, entries) == 40);
        Mapping* log{};
        thread_local Scope* current{};
        std::atomic<ID> world{};

        void Emit(const char* name, ID subject, ID epoch, std::uint64_t ticket,
                  Tick begin, Tick elapsed, Tick children) noexcept
        {
            if (!log) return;
            const auto index = static_cast<ID>(InterlockedIncrement(&log->claimed) - 1);
            if (index >= capacity) {
                InterlockedExchange(&log->overflow, 1);
                return;
            }
            auto& row = log->entries[index];
            row.thread = GetCurrentThreadId();
            row.start = begin;
            row.inclusive = elapsed;
            row.self = elapsed - children;
            row.subject = subject;
            row.generation = epoch;
            row.ticket = ticket;
            strncpy_s(row.name, name, _TRUNCATE);
            InterlockedExchange(&row.committed, static_cast<LONG>(index + 1));
        }
    }

    Tick Now() noexcept
    {
        LARGE_INTEGER value{};
        QueryPerformanceCounter(&value);
        return value.QuadPart;
    }

    bool Start() noexcept
    {
        try {
            const auto name = L"Local\\OSFIdentityPerf-" + std::to_wstring(GetCurrentProcessId());
            // Keep the kernel object named until this disposable process exits.
            const auto file = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                                 sizeof(Mapping), name.c_str());
            if (!file) return false;
            if (GetLastError() == ERROR_ALREADY_EXISTS) {
                CloseHandle(file);
                return false;
            }
            log = static_cast<Mapping*>(MapViewOfFile(file, FILE_MAP_WRITE, 0, 0, sizeof(Mapping)));
            if (!log) return false;
            LARGE_INTEGER frequency{};
            if (!QueryPerformanceFrequency(&frequency)) return false;
            log->pid = GetCurrentProcessId();
            log->limit = capacity;
            log->frequency = frequency.QuadPart;
            log->origin = Now();
            std::memcpy(log->magic, "OSFIDP01", 8);
            return true;
        } catch (...) { return false; }
    }

    void SetGeneration(ID value) noexcept { world.store(value, std::memory_order_relaxed); }
    void QueueWait(Tick start, ID subject, std::uint64_t serial) noexcept
    {
        const auto delta = Now() - start;
        Emit("queue.wait", subject, world.load(std::memory_order_relaxed), serial, start, delta, delta);
    }

    Scope::Scope(const char* label, ID subject, std::uint64_t serial) noexcept :
        parent(current), name(label), base(subject), generation(world.load(std::memory_order_relaxed)),
        ticket(serial), begin(Now())
    {
        current = this;
    }

    Scope::~Scope() noexcept
    {
        const auto elapsed = Now() - begin;
        current = parent;
        if (parent) parent->children += elapsed;
        Emit(name, base, generation, ticket, begin, elapsed, children);
    }
}

#ifdef OSF_IDENTITY_PROFILE
SFSE_PLUGIN_VERSION = []() noexcept {
    SFSE::PluginVersionData version{};
    version.PluginName("OSF Identity");
    version.PluginVersion({1, 0, 0});
    version.AuthorName("ozooma10");
    version.UsesSigScanning(false);
    version.HasNoStructUse(false);
    version.IsLayoutDependent(false);
    version.UsesAddressLibrary(true);
    version.CompatibleVersions({ SFSE::RUNTIME_LATEST });
    return version;
}();
#endif
