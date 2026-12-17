#include "NPCPresetApplicator.h"
#include "Util/Log.h"
#include "Util/Performance.h"
#include "FaceSaveGuard.h"
#include "GeneratedFaceFlags.h"

#include <algorithm>
#include <vector>

namespace Runtime
{
    namespace
    {
        void ApplyMorphs(RE::TESNPC* a_target, const Config::AppearancePreset& a_preset)
        {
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

            a_target->morphWeight.thin = static_cast<float>(a_preset.morphWeights.x);
            a_target->morphWeight.muscular = static_cast<float>(a_preset.morphWeights.y);
            a_target->morphWeight.fat = static_cast<float>(a_preset.morphWeights.z);

            const auto& regions = a_preset.bodyMorphRegionValues;
            const std::size_t existingCount = a_target->bodyMorphValues ? a_target->bodyMorphValues->size() : 0u;
            // Omitted or empty regions mean neutral; when switching live from a longer
            // region vector to a shorter one, zero out trailing indices so previous
            // pack values do not bleed through. Avoid allocating when both are empty.
            const std::size_t count = std::max(existingCount, regions.size());
            for (std::size_t i = 0; i < count; ++i) {
                const float value = i < regions.size() ? static_cast<float>(regions[i]) : 0.0f;
                a_target->SetBodyMorph(static_cast<std::uint32_t>(i), value);
            }
            for (const auto& morph : a_preset.facialMorphSliders) {
                const RE::BSFixedStringCS key{ morph.name.c_str() };
                a_target->SetShapeBlend(key, static_cast<float>(morph.value));
            }
            for (const auto& region : a_preset.facialBoneRegions) {
                for (const auto& slider : region.sliders) {
                    if (slider.id != 0) {
                        a_target->SetFacialBone(slider.id, static_cast<float>(slider.value));
                        continue;
                    }
                    const RE::BSFixedStringCS key{ slider.groupName.c_str() };
                    a_target->EnsureFacialBoneGroup(region.regionID, key);
                    if (!a_target->facialBoneGroupValues) {
                        continue;
                    }
                    const auto outer = a_target->facialBoneGroupValues->find(region.regionID);
                    if (outer == a_target->facialBoneGroupValues->end() || !outer->value) {
                        continue;
                    }
                    for (auto& entry : *outer->value) {
                        if (entry.key == key) {
                            entry.value = static_cast<float>(slider.value);
                            break;
                        }
                    }
                }
            }
        }

        void ApplyVisuals(
            RE::TESNPC* a_target,
            const Config::AppearancePreset& a_preset,
            const Config::ResolvedAppearanceDependencies& a_dependencies,
            RE::TESNPC* a_faceNPC)
        {
            static_assert(offsetof(RE::BGSHeadPart, extraParts) == 0x110);
            static_assert(offsetof(RE::BGSHeadPart, type) == 0x148);

            // Collect transitive extraParts linked to the preset's desired head parts
            // (e.g. Tongue under Teeth, Eye Tears under Head, Bottom Lashes under Top
            // Lashes, Even Buzz Front under Back). CK .npc exports omit linked extras
            // from MiscHeadPartsA because BGSHeadPart::extraParts owns them; keeping
            // them prevents stripping linked anatomy on kept parents (especially on
            // leveled clones and zero-AVM NPCs).
            std::vector<RE::BGSHeadPart*> desiredExtraParts;
            desiredExtraParts.reserve(8);
            auto collectExtras = [&](auto& a_self, RE::BGSHeadPart* a_parent, const std::size_t a_depth) -> void {
                if (!a_parent || a_depth >= 8) {
                    return;
                }
                for (auto* extra : a_parent->extraParts) {
                    if (!extra) {
                        continue;
                    }
                    if (std::ranges::find(desiredExtraParts, extra) == desiredExtraParts.end()) {
                        desiredExtraParts.push_back(extra);
                        a_self(a_self, extra, a_depth + 1);
                    }
                }
            };
            for (auto* part : a_dependencies.uniqueHeadParts) {
                collectExtras(collectExtras, part, 0);
            }
            for (auto* part : a_dependencies.miscHeadParts) {
                collectExtras(collectExtras, part, 0);
            }

            std::vector<RE::BGSHeadPart*> originalHeadParts;
            {
                auto headParts = a_target->headParts.Lock();
                originalHeadParts.assign((*headParts).begin(), (*headParts).end());
            }
            std::size_t keptCount = 0;
            for (auto* part : originalHeadParts) {
                if (!part) continue;
                const auto slot = static_cast<std::size_t>(part->type.get());
                const bool keep = slot >= a_dependencies.uniqueHeadParts.size() ||
                                  part == a_dependencies.uniqueHeadParts[slot] ||
                                  std::ranges::find(desiredExtraParts, part) != desiredExtraParts.end() ||
                                  (part->type.get() == RE::BGSHeadPart::HeadPartType::kMisc &&
                                      std::ranges::find(a_dependencies.miscHeadParts, part) != a_dependencies.miscHeadParts.end());
                if (keep) {
                    originalHeadParts[keptCount++] = part;
                } else {
                    a_target->RemoveHeadPart(part, false);
                }
            }
            originalHeadParts.resize(keptCount);

            auto hasAllExtras = [&](auto& a_self, const RE::BGSHeadPart* a_parent, const std::size_t a_depth) -> bool {
                if (!a_parent || a_depth >= 8) {
                    return true;
                }
                for (auto* extra : a_parent->extraParts) {
                    if (!extra) {
                        continue;
                    }
                    if (std::ranges::find(originalHeadParts, extra) == originalHeadParts.end()) {
                        return false;
                    }
                    if (!a_self(a_self, extra, a_depth + 1)) {
                        return false;
                    }
                }
                return true;
            };

            for (auto* part : a_dependencies.uniqueHeadParts) {
                if (!part) {
                    continue;
                }
                if (std::ranges::find(originalHeadParts, part) == originalHeadParts.end() ||
                    !hasAllExtras(hasAllExtras, part, 0)) {
                    a_target->ChangeHeadPart(part);
                }
            }
            for (auto* part : a_dependencies.miscHeadParts) {
                if (!part) {
                    continue;
                }
                if (std::ranges::find(originalHeadParts, part) == originalHeadParts.end() ||
                    !hasAllExtras(hasAllExtras, part, 0)) {
                    a_target->ChangeHeadPart(part);
                }
            }

            a_target->skinToneIndex = a_preset.skinTone;
            a_target->teeth = a_preset.teethCustomization;
            a_target->jewelryColor = a_preset.jewelryColor;
            a_target->eyeColor = a_preset.eyeColor;
            a_target->hairColor = a_preset.hairColor;
            a_target->facialColor = a_preset.facialHairColor;
            a_target->eyebrowColor = a_preset.browHairColor;

            std::vector<RE::BSFixedString> existingCategories;
            existingCategories.reserve(a_target->tintAVMData.size());
            for (const auto& avm : a_target->tintAVMData) {
                existingCategories.push_back(avm.category);
            }
            for (const auto& category : existingCategories) {
                const bool desired = std::ranges::any_of(a_dependencies.avmLayers, [&](const RE::AVMData& a_expected) {
                    return category == a_expected.category;
                });
                if (!desired) {
                    a_target->RemoveAVMData(category);
                }
            }
            for (const auto& avm : a_dependencies.avmLayers) {
                a_target->SetAVMData(avm);
            }

            a_target->faceNPC = a_faceNPC;
        }
    }

    void EnableRuntimeGeneratedFace(RE::TESNPC* a_target)
    {
        if (!a_target) {
            return;
        }
        SetGeneratedFace(*a_target, GeneratedFaceFlags::Read(a_target->actorData.actorBaseFlags.underlying()), true);
    }

    Application ApplyPresetToNPC(
        RE::TESNPC* a_target,
        const Config::AppearancePreset& a_preset,
        const Config::ResolvedAppearanceDependencies& a_dependencies,
        const bool a_allowMissingRace,
        const bool a_enableRuntimeGeneratedFace,
        RE::TESNPC* a_faceNPC)
    {
        if (!a_target) {
            REX::WARN("[NPCPresetApplicator] direct preset application received a null target");
            return Application::Rejected;
        }
        if (!a_dependencies.Complete() || !a_dependencies.race) {
            REX::ERROR("[NPCPresetApplicator] incomplete resolved dependencies for base=0x{:08X}", a_target->GetFormID());
            return Application::Rejected;
        }

#ifdef OSF_IDENTITY_RECOVERY
        static bool injected{};
        if (!injected && a_faceNPC && a_faceNPC->GetFormID() == 0x124AD) {
            injected = true;
            REX::INFO("[Recovery] injected transient clone failure");
            return Application::Retry;
        }
#endif
        auto* targetRace = a_target->GetRace();
        auto* inheritedRace = a_target->faceNPC ? a_target->faceNPC->GetRace() : nullptr;
        if (targetRace != a_dependencies.race) {
            const bool missingGeneratedRace = a_allowMissingRace && !targetRace && (!inheritedRace || inheritedRace == a_dependencies.race);
            if (!missingGeneratedRace) {
                REX::WARN("[NPCPresetApplicator] base=0x{:08X} race mismatch target=0x{:08X} inherited=0x{:08X} expected=0x{:08X}; preset skipped",
                    a_target->GetFormID(),
                    targetRace ? targetRace->GetFormID() : 0,
                    inheritedRace ? inheritedRace->GetFormID() : 0,
                    a_dependencies.race->GetFormID());
                return Application::Rejected;
            }
            a_target->formRace = a_dependencies.race;
            if (!a_target->originalRace) {
                a_target->originalRace = a_dependencies.race;
            }
        }

        const bool beforeGeneratedFace = GeneratedFaceFlags::Read(a_target->actorData.actorBaseFlags.underlying());
#ifndef NDEBUG
        const auto beforeFormChangeFlags = a_target->formChangeFlags;
        const auto beforeChangeFlags = a_target->changeFlags;
        const auto beforeFaceNPC = a_target->faceNPC ? a_target->faceNPC->GetFormID() : RE::TESFormID{ 0 };
#endif

        try {
            IDENTITY_TIME("apply.morphs", a_target->GetFormID(), ApplyMorphs(a_target, a_preset));
            IDENTITY_TIME("apply.visuals", a_target->GetFormID(), ApplyVisuals(a_target, a_preset, a_dependencies, a_faceNPC));

            SetGeneratedFace(*a_target, beforeGeneratedFace, a_enableRuntimeGeneratedFace);

#ifndef NDEBUG
            const auto afterFaceNPC = a_target->faceNPC ? a_target->faceNPC->GetFormID() : RE::TESFormID{ 0 };
            IDENTITY_DEBUG("[NPCPresetApplicator] applied preset directly to base=0x{:08X} avmLayers={} runtimeFaceFlag={} faceNPC=0x{:08X}->0x{:08X} formChangeFlags=0x{:02X}->0x{:02X} changeFlags=0x{:08X}->0x{:08X}",
                a_target->GetFormID(),
                a_dependencies.avmLayers.size(),
                a_enableRuntimeGeneratedFace,
                beforeFaceNPC,
                afterFaceNPC,
                beforeFormChangeFlags,
                a_target->formChangeFlags,
                static_cast<std::uint32_t>(beforeChangeFlags),
                static_cast<std::uint32_t>(a_target->changeFlags));
#endif
            return Application::Applied;
        } catch (const std::exception& error) {
            REX::ERROR("[NPCPresetApplicator] applying preset to base=0x{:08X} threw: {}", a_target->GetFormID(), error.what());
        }
        return Application::Retry;
    }
}
