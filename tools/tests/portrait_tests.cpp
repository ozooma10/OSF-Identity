#include "Runtime/Portrait.h"

#include <cstdlib>
#include <iostream>

namespace
{
    using namespace std::chrono_literals;
    using Runtime::Portrait;
    using enum Runtime::PreviewStageState;

    void Check(bool passed, const char* message)
    {
        if (!passed) {
            std::cerr << "[FAIL] " << message << '\n';
            std::exit(EXIT_FAILURE);
        }
    }

    void TestStalledPortrait()
    {
        const Portrait::Clock::time_point start{};
        for (std::uint8_t phase = 0; phase <= 3; ++phase) {
            Portrait portrait;
            Check(portrait.CheckReadiness(phase, false, false, start) == kLoading, "missing actor must not attach");
            Check(portrait.CheckReadiness(phase, false, false, start + 5999ms) == kLoading, "failed too soon");
            Check(portrait.CheckReadiness(phase, false, false, start + 6s) == kFailed, "stalled phase never timed out");
        }

        Portrait portrait;
        Check(portrait.CheckReadiness(1, false, false, start) == kLoading, "waiting for actor");
        Check(portrait.CheckReadiness(2, true, true, start + 5s) == kLoading, "3D alone is not framing");
        Check(portrait.CheckReadiness(1, false, false, start + 7s) == kLoading, "progress buys another six seconds");
        Check(portrait.CheckReadiness(2, false, false, start + 11s) == kFailed, "phase oscillation hid timeout");

        portrait = {};
        Check(portrait.CheckReadiness(3, false, true, start + 12s) == kLoading, "incomplete scene reported ready");
        Check(portrait.CheckReadiness(3, true, true, start + 17999ms) == kReady, "late 3D on fresh selection");
        portrait.attachedAt = start + 18s;
        Check(portrait.CheckReadiness(3, true, false, start + 30s) == kReady, "attached portrait waited for apparel");
        Check(portrait.CheckReadiness(3, false, true, start + 31s) == kLoading, "lost 3D must get a fresh wait");
        Check(portrait.CheckReadiness(3, true, true, start + 32s) == kReady, "transient loss did not recover");
    }

    void TestApparelWait()
    {
        const Portrait::Clock::time_point start{};
        Portrait portrait;
        Check(portrait.CheckReadiness(3, false, false, start) == kLoading, "waiting for camera");
        Check(portrait.CheckReadiness(3, true, false, start + 5900ms) == kLoading, "apparel wait started too early");
        Check(portrait.CheckReadiness(3, true, false, start + 6399ms) == kLoading, "apparel wait cut short");
        Check(portrait.CheckReadiness(3, true, false, start + 6400ms) == kReady, "apparel wait must be bounded");
    }
}

int main()
{
    TestStalledPortrait();
    TestApparelWait();
    std::cout << "[identity-portrait-tests] all checks passed\n";
}
