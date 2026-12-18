#pragma once

#include "Config/PreparedAssignment.h"
#include "OverlayPlan.h"

#include <expected>

namespace Runtime
{
    [[nodiscard]] std::expected<void, AppearanceError> ApplyPresetToNPC(
        RE::TESNPC& target, const Config::PreparedAssignment& assignment, RE::TESNPC* faceSource = nullptr);

    [[nodiscard]] bool SetBoneGroup(RE::TESNPC& target, std::uint32_t regionID, const RE::BSFixedStringCS& key, float value);
    void EnableRuntimeGeneratedFace(RE::TESNPC& target);
}
