#pragma once

#include "Config/PreparedAssignment.h"
#include "OverlayPlan.h"

#include <expected>

namespace Runtime
{
    enum class FaceGeneration { kAfterComposition, kImmediate };

    [[nodiscard]] std::expected<void, AppearanceError> ApplyPresetToNPC(
        RE::TESNPC& target, const Config::PreparedAssignment& assignment,
        FaceGeneration generation, RE::TESNPC* faceSource = nullptr);

    [[nodiscard]] bool SetBoneGroup(RE::TESNPC& target, std::uint32_t regionID, const RE::BSFixedStringCS& key, float value);
    void EnableRuntimeGeneratedFace(RE::TESNPC& target);
}
