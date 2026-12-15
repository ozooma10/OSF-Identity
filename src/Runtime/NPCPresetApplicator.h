#pragma once

#include "Config/Preset.h"
#include "Config/Resolver.h"
#include "OverlayPlan.h"

namespace Runtime
{
    [[nodiscard]] Application ApplyPresetToNPC(
        RE::TESNPC* a_target,
        const Config::AppearancePreset& a_preset,
        const Config::ResolvedAppearanceDependencies& a_dependencies,
        bool a_allowMissingRace,
        bool a_enableRuntimeGeneratedFace,
        RE::TESNPC* a_faceNPC = nullptr);

    void EnableRuntimeGeneratedFace(RE::TESNPC* a_target);
}
