#include "VanillaAppearanceSnapshot.h"

#include "FaceSaveGuard.h"
#include "GeneratedFaceFlags.h"
#include "Util/Log.h"

#include <algorithm>
#include <vector>

namespace Runtime
{
    namespace
    {
        std::string CopyFixed(const RE::BSFixedString& a_str)
        {
            return a_str.empty() ? std::string{} : std::string{ a_str.c_str() };
        }

        std::string CopyFixedCS(const RE::BSFixedStringCS& a_str)
        {
            return a_str.empty() ? std::string{} : std::string{ a_str.c_str() };
        }
    }

    bool CaptureVanillaAppearance(const RE::TESNPC* a_target, VanillaAppearanceSnapshot& a_out)
    {
        if (!a_target) {
            return false;
        }

        try {
            VanillaAppearanceSnapshot snap{};
            snap.formID = a_target->GetFormID();
            snap.npcToken = reinterpret_cast<std::uintptr_t>(a_target);
            snap.thin = a_target->morphWeight.thin;
            snap.muscular = a_target->morphWeight.muscular;
            snap.fat = a_target->morphWeight.fat;

            if (a_target->bodyMorphValues) {
                snap.bodyMorphValues.assign(a_target->bodyMorphValues->begin(), a_target->bodyMorphValues->end());
            }

            if (a_target->shapeBlendData) {
                snap.shapeBlendData.reserve(a_target->shapeBlendData->size());
                for (const auto& entry : *a_target->shapeBlendData) {
                    snap.shapeBlendData.push_back(VanillaShapeBlendEntry{
                        .name = CopyFixedCS(entry.key),
                        .value = entry.value
                    });
                }
            }

            if (a_target->facialBoneValues) {
                snap.facialBoneValues.reserve(a_target->facialBoneValues->size());
                for (const auto& entry : *a_target->facialBoneValues) {
                    snap.facialBoneValues.push_back(VanillaBoneEntry{
                        .id = entry.key,
                        .value = entry.value
                    });
                }
            }

            if (a_target->facialBoneGroupValues) {
                for (const auto& region : *a_target->facialBoneGroupValues) {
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
                auto* mutableNpc = const_cast<RE::TESNPC*>(a_target);
                auto headParts = mutableNpc->headParts.Lock();
                snap.headPartFormIDs.reserve((*headParts).size());
                for (const auto* part : *headParts) {
                    if (part) {
                        snap.headPartFormIDs.push_back(part->GetFormID());
                    }
                }
            }

            snap.skinToneIndex = a_target->skinToneIndex;
            snap.teeth = CopyFixed(a_target->teeth);
            snap.jewelryColor = CopyFixed(a_target->jewelryColor);
            snap.eyeColor = CopyFixed(a_target->eyeColor);
            snap.hairColor = CopyFixed(a_target->hairColor);
            snap.facialColor = CopyFixed(a_target->facialColor);
            snap.eyebrowColor = CopyFixed(a_target->eyebrowColor);

            snap.tintAVMData.reserve(a_target->tintAVMData.size());
            for (const auto& avm : a_target->tintAVMData) {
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

            snap.faceNPCFormID = a_target->faceNPC ? a_target->faceNPC->GetFormID() : 0;
            snap.originalGeneratedFace = GeneratedFaceFlags::Read(a_target->actorData.actorBaseFlags.underlying());

            a_out = std::move(snap);
            return true;
        } catch (const std::exception& e) {
            REX::ERROR("[VanillaSnapshot] capture threw for base=0x{:08X}: {}", a_target->GetFormID(), e.what());
        } catch (...) {
            REX::ERROR("[VanillaSnapshot] capture threw for base=0x{:08X}", a_target->GetFormID());
        }
        return false;
    }

    bool RestoreVanillaAppearance(RE::TESNPC* a_target, const VanillaAppearanceSnapshot& a_snapshot)
    {
        if (!a_target) {
            return false;
        }
        if (a_target->GetFormID() != a_snapshot.formID ||
            reinterpret_cast<std::uintptr_t>(a_target) != a_snapshot.npcToken) {
            REX::WARN("[VanillaSnapshot] token mismatch on restore for base=0x{:08X}", a_target->GetFormID());
            return false;
        }

        try {
            if (a_target->shapeBlendData) {
                a_target->shapeBlendData->clear();
            }
            if (a_target->facialBoneValues) {
                a_target->facialBoneValues->clear();
            }
            if (a_target->facialBoneGroupValues) {
                for (auto& region : *a_target->facialBoneGroupValues) {
                    if (region.value) {
                        region.value->clear();
                    }
                }
            }

            a_target->morphWeight.thin = a_snapshot.thin;
            a_target->morphWeight.muscular = a_snapshot.muscular;
            a_target->morphWeight.fat = a_snapshot.fat;

            const auto existingCount = a_target->bodyMorphValues ? a_target->bodyMorphValues->size() : 0u;
            const auto count = std::max<std::size_t>(existingCount, a_snapshot.bodyMorphValues.size());
            for (std::size_t i = 0; i < count; ++i) {
                const float value = i < a_snapshot.bodyMorphValues.size() ? a_snapshot.bodyMorphValues[i] : 0.0f;
                a_target->SetBodyMorph(static_cast<std::uint32_t>(i), value);
            }

            for (const auto& entry : a_snapshot.shapeBlendData) {
                const RE::BSFixedStringCS key{ entry.name.c_str() };
                a_target->SetShapeBlend(key, entry.value);
            }

            for (const auto& entry : a_snapshot.facialBoneValues) {
                a_target->SetFacialBone(entry.id, entry.value);
            }

            for (const auto& entry : a_snapshot.facialBoneGroupValues) {
                const RE::BSFixedStringCS key{ entry.groupName.c_str() };
                a_target->EnsureFacialBoneGroup(entry.regionID, key);
                if (!a_target->facialBoneGroupValues) {
                    continue;
                }
                const auto outer = a_target->facialBoneGroupValues->find(entry.regionID);
                if (outer == a_target->facialBoneGroupValues->end() || !outer->value) {
                    continue;
                }
                for (auto& slot : *outer->value) {
                    if (slot.key == key) {
                        slot.value = entry.value;
                        break;
                    }
                }
            }

            std::vector<RE::BGSHeadPart*> desiredParts;
            desiredParts.reserve(a_snapshot.headPartFormIDs.size());
            for (const auto id : a_snapshot.headPartFormIDs) {
                if (auto* part = RE::TESForm::LookupByID<RE::BGSHeadPart>(id)) {
                    desiredParts.push_back(part);
                }
            }

            std::vector<RE::BGSHeadPart*> currentParts;
            {
                auto headParts = a_target->headParts.Lock();
                currentParts.assign((*headParts).begin(), (*headParts).end());
            }
            for (auto* part : currentParts) {
                if (!part) {
                    continue;
                }
                if (std::ranges::find(desiredParts, part) == desiredParts.end()) {
                    a_target->RemoveHeadPart(part, false);
                }
            }
            for (auto* part : desiredParts) {
                if (std::ranges::find(currentParts, part) == currentParts.end()) {
                    a_target->ChangeHeadPart(part);
                }
            }

            a_target->skinToneIndex = a_snapshot.skinToneIndex;
            a_target->teeth = RE::BSFixedString{ a_snapshot.teeth.c_str() };
            a_target->jewelryColor = RE::BSFixedString{ a_snapshot.jewelryColor.c_str() };
            a_target->eyeColor = RE::BSFixedString{ a_snapshot.eyeColor.c_str() };
            a_target->hairColor = RE::BSFixedString{ a_snapshot.hairColor.c_str() };
            a_target->facialColor = RE::BSFixedString{ a_snapshot.facialColor.c_str() };
            a_target->eyebrowColor = RE::BSFixedString{ a_snapshot.eyebrowColor.c_str() };

            std::vector<RE::BSFixedString> existingCategories;
            existingCategories.reserve(a_target->tintAVMData.size());
            for (const auto& avm : a_target->tintAVMData) {
                existingCategories.push_back(avm.category);
            }
            for (const auto& category : existingCategories) {
                a_target->RemoveAVMData(category);
            }
            for (const auto& saved : a_snapshot.tintAVMData) {
                RE::AVMData data{};
                data.type = static_cast<RE::AVMData::Type>(saved.type);
                data.category = RE::BSFixedString{ saved.category.c_str() };
                data.unk10.name = RE::BSFixedString{ saved.name.c_str() };
                data.unk10.texturePath = RE::BSFixedString{ saved.texturePath.c_str() };
                data.unk10.color = RE::Color{ saved.red, saved.green, saved.blue, saved.alpha };
                data.unk10.intensity = saved.intensity;
                a_target->SetAVMData(data);
            }

            a_target->faceNPC = a_snapshot.faceNPCFormID
                ? RE::TESForm::LookupByID<RE::TESNPC>(a_snapshot.faceNPCFormID)
                : nullptr;

            // Restore the original generated-face bit and retire the FaceSaveGuard override.
            SetGeneratedFace(*a_target, a_snapshot.originalGeneratedFace, a_snapshot.originalGeneratedFace);
            return true;
        } catch (const std::exception& e) {
            REX::ERROR("[VanillaSnapshot] restore threw for base=0x{:08X}: {}", a_target->GetFormID(), e.what());
        } catch (...) {
            REX::ERROR("[VanillaSnapshot] restore threw for base=0x{:08X}", a_target->GetFormID());
        }
        return false;
    }
}
