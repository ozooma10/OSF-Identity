// Engine-free check of the private writer. Use an independent read-only view.
#include "Trace.h"
#include <Windows.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <iostream>
#include <string>
#include <thread>

namespace
{
    template <typename T>
    T Read(const char* address)
    {
        T value{};
        std::memcpy(&value, address, sizeof(T));
        return value;
    }
}

int main()
{
    using namespace IdentityPerf;
    if (!Start() || Start()) return 1;
    const auto pid = GetCurrentProcessId();
    const auto name = L"Local\\OSFIdentityPerf-" + std::to_wstring(pid);
    const auto file = OpenFileMappingW(FILE_MAP_READ, false, name.c_str());
    if (!file) return 2;
    auto view = static_cast<const char*>(MapViewOfFile(file, FILE_MAP_READ, 0, 0, 0));
    if (!view || std::memcmp(view, "OSFIDP01", 8) || Read<ID>(view+8) != pid) return 3;
    SetGeneration(17);
    {
        Scope parent{"outer", 42};
        { Scope child{"inner", 42}; }
        std::thread([](Tick posted) {
            QueueWait(posted, 23, 7);
            Scope task{"queue.run", 23, 7};
        }, Now()).join();
    }
    // This reader intentionally uses the runner's fixed wire offsets.
    const auto record = [view](int index) { return view + 40 + index * 80; };
    const char* expected[]{"inner", "queue.wait", "queue.run", "outer"};
    for (int i = 0; i < 4; ++i) {
        const auto row = record(i);
        if (Read<ID>(row) != i+1U || Read<ID>(row+36) != 17 ||
            std::strcmp(row+40, expected[i]) || Read<Tick>(row+16) < Read<Tick>(row+24)) return 4;
    }
    if (Read<Tick>(record(3)+24) != Read<Tick>(record(3)+16) - Read<Tick>(record(0)+16) ||
        Read<Tick>(record(1)+24) != 0 || Read<Tick>(record(2)+72) != 7 ||
        Read<ID>(record(2)+4) == Read<ID>(record(3)+4)) return 5;

    constexpr int batch = 2048;
    std::array<Tick, 31> samples{};
    for (auto& ticks : samples) {
        const auto begin = Now();
        for (int i = 0; i < batch; ++i) { Scope probe{"empty", 0}; }
        ticks = Now() - begin;
    }
    std::sort(samples.begin(), samples.end());
    const auto frequency = Read<Tick>(view+16);
    if (frequency <= 0 || Read<ID>(view+32) != 4 + batch * samples.size() || Read<ID>(view+36)) return 6;
    const auto median = samples[samples.size()/2] * 1e9 / (frequency * batch);
    std::cout << "{\"empty_scope_ns\":" << median << ",\"batches\":" << samples.size()
              << ",\"batch\":" << batch << "}\n";
    UnmapViewOfFile(view);
    CloseHandle(file);
}
