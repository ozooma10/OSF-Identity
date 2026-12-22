#include "VanillaAppearanceSnapshot.h"

#include "FaceSaveGuard.h"
#include "NPCPresetApplicator.h"
#include "GeneratedFaceFlags.h"
#include "Util/Log.h"

#include <algorithm>
#include <vector>

namespace Runtime
{
    namespace
    {
        std::string CopyFixed(const RE::BSFixedString& str)
        {
            return str.empty() ? std::string{} : std::string{ str.c_str() };
        }

        std::string CopyFixedCS(const RE::BSFixedStringCS& str)
        {
            return str.empty() ? std::string{} : std::string{ str.c_str() };
        }
    }

    bool CaptureVanillaAppearance(RE::TESNPC& target, VanillaAppearanceSnapshot& out)
    {

        try {
            VanillaAppearanceSnapshot snap{};
            snap.formID = target.GetFormID();
            snap.npcToken = reinterpret_cast<std::uintptr_t>(&target);
            snap.thin = target.morphWeight.thin;
            snap.muscular = target.morphWeight.muscular;
            snap.fat = target.morphWeight.fat;

            if (target.bodyMorphValues) {
                snap.bodyMorphValues.assign(target.bodyMorphValues->begin(), target.bodyMorphValues->end());
            }

            if (target.shapeBlendData) {
                snap.shapeBlendData.reserve(target.shapeBlendData->size());
                for (const auto& entry : *target.shapeBlendData) {
                    snap.shapeBlendData.push_back(VanillaShapeBlendEntry{
                        .name = CopyFixedCS(entry.key),
                        .value = entry.value
                    });
                }
            }

            if (target.facialBoneValues) {
                snap.facialBoneValues.reserve(target.facialBoneValues->size());
                for (const auto& entry : *target.facialBoneValues) {
                    snap.facialBoneValues.push_back(VanillaBoneEntry{
                        .id = entry.key,
                        .value = entry.value
                    });
                }
            }

            if (target.facialBoneGroupValues) {
                for (const auto& region : *target.facialBoneGroupValues) {
                    if (!region.value) {
                        continue;
                    }
                    for (const auto& entry : *region.value) {
                        snap.facialBoneGroupValues.push_back(VanillaBoneGroupEntry{
                            .regionID = region.key,
                            .groupName = CopyFixedCS(entry.key),
                            .value = entry.value
                        });
                    }
                }
            }

            {
                auto headParts = target.headParts.Lock();
                snap.headPartFormIDs.reserve((*headParts).size());
                for (const auto* part : *headParts) {
                    if (part) {
                        snap.headPartFormIDs.push_back(part->GetFormID());
                    }
                }
            }

            snap.skinToneIndex = target.skinToneIndex;
            snap.teeth = CopyFixed(target.teeth);
            snap.jewelryColor = CopyFixed(target.jewelryColor);
            snap.eyeColor = CopyFixed(target.eyeColor);
            snap.hairColor = CopyFixed(target.hairColor);
            snap.facialColor = CopyFixed(target.facialColor);
            snap.eyebrowColor = CopyFixed(target.eyebrowColor);

            snap.tintAVMData.reserve(target.tintAVMData.size());
            for (const auto& avm : target.tintAVMData) {
                snap.tintAVMData.push_back(VanillaAvmEntry{
                    .type = static_cast<std::uint32_t>(avm.type),
                    .category = CopyFixed(avm.category),
                    .name = CopyFixed(avm.unk10.name),
                    .texturePath = CopyFixed(avm.unk10.texturePath),
                    .red = avm.unk10.color.red,
                    .green = avm.unk10.color.green,
                    .blue = avm.unk10.color.blue,
                    .alpha = avm.unk10.color.alpha,
                    .intensity = avm.unk10.intensity
                });
            }

            snap.faceNPCFormID = target.faceNPC ? target.faceNPC->GetFormID() : 0;
            snap.originalGeneratedFace = GeneratedFaceFlags::Read(target.actorData.actorBaseFlags.underlying());

            out = std::move(snap);
            return true;
        } catch (const std::exception& e) {
            REX::ERROR("[VanillaSnapshot] capture threw for base=0x{:08X}: {}", target.GetFormID(), e.what());
        }
        return false;
    }

    std::expected<void, AppearanceError> RestoreVanillaAppearance(
        RE::TESNPC& target, const VanillaAppearanceSnapshot& snapshot)
    {
        using enum AppearanceError;
        if (target.GetFormID() != snapshot.formID || reinterpret_cast<std::uintptr_t>(&target) != snapshot.npcToken) {
            return std::unexpected(kMissingOriginal);
        }

        auto* faceSource = snapshot.faceNPCFormID ? RE::TESForm::LookupByID<RE::TESNPC>(snapshot.faceNPCFormID) : nullptr;
        if (snapshot.faceNPCFormID && !faceSource) return std::unexpected(kMissingOriginal);

        std::vector<RE::BGSHeadPart*> desiredParts;
        desiredParts.reserve(snapshot.headPartFormIDs.size());
        for (const auto id : snapshot.headPartFormIDs) {
            auto* part = RE::TESForm::LookupByID<RE::BGSHeadPart>(id);
            if (!part) return std::unexpected(kMissingOriginal);
            desiredParts.push_back(part);
        }

        try {
            if (target.shapeBlendData) {
                target.shapeBlendData->clear();
            }
            if (target.facialBoneValues) {
                target.facialBoneValues->clear();
            }
            if (target.facialBoneGroupValues) {
                for (auto& region : *target.facialBoneGroupValues) {
                    if (region.value) {
                        region.value->clear();
                    }
                }
            }

            target.morphWeight.thin = snapshot.thin;
            target.morphWeight.muscular = snapshot.muscular;
            target.morphWeight.fat = snapshot.fat;

            const auto existingCount = target.bodyMorphValues ? target.bodyMorphValues->size() : 0u;
            const auto count = std::max<std::size_t>(existingCount, snapshot.bodyMorphValues.size());
            for (std::size_t i = 0; i < count; ++i) {
                const float value = i < snapshot.bodyMorphValues.size() ? snapshot.bodyMorphValues[i] : 0.0f;
                target.SetBodyMorph(static_cast<std::uint32_t>(i), value);
            }

            for (const auto& entry : snapshot.shapeBlendData) {
                const RE::BSFixedStringCS key{ entry.name.c_str() };
                target.SetShapeBlend(key, entry.value);
            }

            for (const auto& entry : snapshot.facialBoneValues) {
                target.SetFacialBone(entry.id, entry.value);
            }

            for (const auto& entry : snapshot.facialBoneGroupValues) {
                const RE::BSFixedStringCS key{ entry.groupName.c_str() };
                if (!SetBoneGroup(target, entry.regionID, key, entry.value)) {
                    return std::unexpected(kIncomplete);
                }
            }

            // Mirror NPCPresetApplicator's extraParts-aware strategy so linked anatomy
            // (e.g. Tongue, Eye Tears, paired hair parts) is applied through its parent
            // rather than directly overwriting a sibling slot.
            std::vector<RE::BGSHeadPart*> desiredExtraParts;
            desiredExtraParts.reserve(8);
            auto collectExtras = [&](auto& self, RE::BGSHeadPart* parent, const std::size_t depth) -> void {
                if (!parent || depth >= 8) {
                    return;
                }
                for (auto* extra : parent->extraParts) {
                    if (!extra) {
                        continue;
                    }
                    if (std::ranges::find(desiredExtraParts, extra) == desiredExtraParts.end()) {
                        desiredExtraParts.push_back(extra);
                        self(self, extra, depth + 1);
                    }
                }
            };
            for (auto* part : desiredParts) {
                collectExtras(collectExtras, part, 0);
            }

            std::vector<RE::BGSHeadPart*> currentParts;
            {
                auto headParts = target.headParts.Lock();
                currentParts.assign((*headParts).begin(), (*headParts).end());
            }
            std::size_t keptCount = 0;
            for (auto* part : currentParts) {
                if (!part) {
                    continue;
                }
                if (std::ranges::find(desiredParts, part) != desiredParts.end() ||
                    std::ranges::find(desiredExtraParts, part) != desiredExtraParts.end()) {
                    currentParts[keptCount++] = part;
                } else {
                    target.RemoveHeadPart(part, false);
                }
            }
            currentParts.resize(keptCount);

            auto hasAllExtras = [&](auto& self, const RE::BGSHeadPart* parent, const std::size_t depth) -> bool {
                if (!parent || depth >= 8) {
                    return true;
                }
                for (auto* extra : parent->extraParts) {
                    if (!extra) {
                        continue;
                    }
                    if (std::ranges::find(currentParts, extra) == currentParts.end()) {
                        return false;
                    }
                    if (!self(self, extra, depth + 1)) {
                        return false;
                    }
                }
                return true;
            };

            for (auto* part : desiredParts) {
                if (std::ranges::find(desiredExtraParts, part) != desiredExtraParts.end()) {
                    continue;
                }
                if (std::ranges::find(currentParts, part) == currentParts.end() ||
                    !hasAllExtras(hasAllExtras, part, 0)) {
                    target.ChangeHeadPart(part);
                }
            }
            {
                auto headParts = target.headParts.Lock();
                currentParts.assign((*headParts).begin(), (*headParts).end());
            }
            for (auto* part : desiredParts) {
                if (std::ranges::find(currentParts, part) == currentParts.end()) {
                    target.ChangeHeadPart(part);
                }
            }

            target.skinToneIndex = snapshot.skinToneIndex;
            target.teeth = snapshot.teeth;
            target.jewelryColor = snapshot.jewelryColor;
            target.eyeColor = snapshot.eyeColor;
            target.hairColor = snapshot.hairColor;
            target.facialColor = snapshot.facialColor;
            target.eyebrowColor = snapshot.eyebrowColor;

            std::vector<RE::BSFixedString> existingCategories;
            existingCategories.reserve(target.tintAVMData.size());
            for (const auto& avm : target.tintAVMData) {
                existingCategories.push_back(avm.category);
            }
            for (const auto& category : existingCategories) {
                target.RemoveAVMData(category);
            }
            for (const auto& saved : snapshot.tintAVMData) {
                RE::AVMData data{};
                data.type = static_cast<RE::AVMData::Type>(saved.type);
                data.category = RE::BSFixedString{ saved.category.c_str() };
                data.unk10.name = RE::BSFixedString{ saved.name.c_str() };
                data.unk10.texturePath = RE::BSFixedString{ saved.texturePath.c_str() };
                data.unk10.color = RE::Color{ saved.red, saved.green, saved.blue, saved.alpha };
                data.unk10.intensity = saved.intensity;
                target.SetAVMData(data);
            }

            target.faceNPC = faceSource;

            // Restore the original generated-face bit and retire the FaceSaveGuard override.
            SetGeneratedFace(target, snapshot.originalGeneratedFace, snapshot.originalGeneratedFace);
            return {};
        } catch (const std::exception& e) {
            REX::ERROR("[VanillaSnapshot] restore threw for base=0x{:08X}: {}", target.GetFormID(), e.what());
        }
        return std::unexpected(kIncomplete);
    }
}
