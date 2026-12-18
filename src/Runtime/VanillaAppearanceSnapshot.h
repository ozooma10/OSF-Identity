#pragma once

#include "OverlayPlan.h"

#include <cstdint>
#include <expected>
#include <string>
#include <vector>

namespace Runtime
{
    struct VanillaBoneEntry
    {
        std::uint32_t id{ 0 };
        float value{ 0.0f };
    };

    struct VanillaBoneGroupEntry
    {
        std::uint32_t regionID{ 0 };
        std::string groupName;
        float value{ 0.0f };
    };

    struct VanillaShapeBlendEntry
    {
        std::string name;
        float value{ 0.0f };
    };

    struct VanillaAvmEntry
    {
        std::uint32_t type{ 0 };
        std::string category;
        std::string name;
        std::string texturePath;
        std::uint8_t red{ 0 };
        std::uint8_t green{ 0 };
        std::uint8_t blue{ 0 };
        std::uint8_t alpha{ 0 };
        std::uint32_t intensity{ 0 };
    };

    // Owned value snapshot of every appearance field mutated by ApplyPresetToNPC.
    // Holds no raw engine pointers; safe across frames and re-validated on restore.
    struct VanillaAppearanceSnapshot
    {
        std::uint32_t formID{ 0 };
        std::uintptr_t npcToken{ 0 };
        float thin{ 0.0f };
        float muscular{ 0.0f };
        float fat{ 0.0f };
        std::vector<float> bodyMorphValues;
        std::vector<VanillaShapeBlendEntry> shapeBlendData;
        std::vector<VanillaBoneEntry> facialBoneValues;
        std::vector<VanillaBoneGroupEntry> facialBoneGroupValues;
        std::vector<std::uint32_t> headPartFormIDs;
        std::uint8_t skinToneIndex{ 0 };
        std::string teeth;
        std::string jewelryColor;
        std::string eyeColor;
        std::string hairColor;
        std::string facialColor;
        std::string eyebrowColor;
        std::vector<VanillaAvmEntry> tintAVMData;
        std::uint32_t faceNPCFormID{ 0 };
        bool originalGeneratedFace{ false };
    };

    [[nodiscard]] bool CaptureVanillaAppearance(RE::TESNPC& target, VanillaAppearanceSnapshot& snapshot);
    [[nodiscard]] std::expected<void, AppearanceError> RestoreVanillaAppearance(
        RE::TESNPC& target, const VanillaAppearanceSnapshot& snapshot);
}
