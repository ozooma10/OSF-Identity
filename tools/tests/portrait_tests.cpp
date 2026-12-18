#include "Runtime/Portrait.h"

#include <cstdlib>
#include <iostream>
#include <limits>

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

    void TestBodyFraming()
    {
        Portrait portrait;
        const RE::NiPoint3 tall{ 0.4f, -0.1f, 2.3f };
        Check(portrait.SampleBody({}, &tall, {}), "head sample rejected");
        const auto first = portrait.anchor.value();
        Check(first.center == RE::NiPoint3{ 0.4f, -0.1f, 1.2f } && first.radius > 1.29f && first.headZ > 2.25f,
            "tall NPC framing");
        Check(!portrait.SampleBody({}, nullptr, {}) && portrait.anchor->center == first.center,
            "transient miss discarded the same NPC's anchor");

        portrait = {};
        Check(!portrait.SampleBody({}, nullptr, {}) && !portrait.anchor, "previous NPC leaked into new portrait");
        const auto fallback = portrait.anchor.value_or(Runtime::BodyAnchor{});
        Check(fallback.center == RE::NiPoint3{ 0, 0, 0.95f } && fallback.radius == 1.0f && fallback.headZ == 1.56f,
            "unmeasured portrait defaults");
        const RE::NiPoint3 invalid{ 0, 0, std::numeric_limits<float>::quiet_NaN() };
        const RE::NiBound bounds{ { 0.2f, 0.3f, 1.1f }, 0.5f };
        Check(portrait.SampleBody({}, &invalid, bounds) && portrait.anchor->center == bounds.center &&
                portrait.anchor->radius == 0.65f && std::abs(portrait.anchor->headZ - 1.375f) < 1e-5f,
            "late bounds must replace defaults when the head transform is invalid");
    }

    void TestCameraBasis()
    {
        Portrait portrait;
        for (const float x : { 0.0f, 0.00005f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity() }) {
            portrait.CaptureBasis({ x, 0, 1, 0 }, {});
            portrait.SetPitch(0);
            Check(portrait.forward == RE::NiPoint3{ 0, -1, 0 } && portrait.right == RE::NiPoint3{ -1, 0, 0 },
                "degenerate horizontal vector lost the fallback basis");
        }

        portrait.CaptureBasis({ 0.0002f, 0, 1, 0 }, { 0, 1, 0, 0 });
        portrait.SetPitch(0.4f);
        Check(portrait.right == RE::NiPoint3{ 0, 1, 0 }, "camera handedness flipped");
        Check(std::abs(portrait.forward.x - std::cos(0.4f)) < 1e-5f &&
                std::abs(portrait.forward.z - std::sin(0.4f)) < 1e-5f &&
                std::abs(portrait.forward.Dot(portrait.up)) < 1e-5f &&
                std::abs(portrait.up.SqrLength() - 1.0f) < 1e-5f, "pitched camera basis");
    }

    void TestHairRecovery()
    {
        const Portrait::Clock::time_point start{};
        Portrait portrait;
        Check(!portrait.BeginHairCheck(start + 1s), "unattached portrait consumed recovery");
        portrait.attachedAt = start + 2s;
        Check(!portrait.BeginHairCheck(start + 2299ms), "hair check fired too early");
        Check(portrait.BeginHairCheck(start + 2300ms), "missing delayed hair check");
        Check(!portrait.BeginHairCheck(start + 4s), "repeated hair check on same doll");
        portrait = {};
        portrait.attachedAt = start + 5s;
        Check(portrait.BeginHairCheck(start + 6s), "new doll inherited old hair check");

        const std::string editorIDs[]{ "Cap", "CustomBraid" };
        Check(Portrait::IsHairGeometry("Head_CustomBRAID:01", editorIDs), "missing custom editor ID");
        Check(Portrait::IsHairGeometry("LongHAIR_03", {}), "unnamed hair model");
        Check(!Portrait::IsHairGeometry("FacialHair_02", editorIDs), "beard hid missing hair");
        Check(!Portrait::IsHairGeometry("Brows", editorIDs), "unrelated node hid missing hair");
    }
}

int main()
{
    TestStalledPortrait();
    TestApparelWait();
    TestBodyFraming();
    TestCameraBasis();
    TestHairRecovery();
    std::cout << "[identity-portrait-tests] all checks passed\n";
}
