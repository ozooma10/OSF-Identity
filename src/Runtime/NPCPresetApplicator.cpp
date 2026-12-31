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
        bool ApplyMorphs(RE::TESNPC& target, const Config::AppearancePreset& preset)
        {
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

            target.morphWeight.thin = static_cast<float>(preset.morphWeights.x);
            target.morphWeight.muscular = static_cast<float>(preset.morphWeights.y);
            target.morphWeight.fat = static_cast<float>(preset.morphWeights.z);

            const auto& regions = preset.bodyMorphRegionValues;
            const std::size_t existingCount = target.bodyMorphValues ? target.bodyMorphValues->size() : 0u;
            // Omitted or empty regions mean neutral; when switching live from a longer
            // region vector to a shorter one, zero out trailing indices so previous
            // pack values do not bleed through. Avoid allocating when both are empty.
            const std::size_t count = std::max(existingCount, regions.size());
            for (std::size_t i = 0; i < count; ++i) {
                const float value = i < regions.size() ? static_cast<float>(regions[i]) : 0.0f;
                target.SetBodyMorph(static_cast<std::uint32_t>(i), value);
            }
            for (const auto& morph : preset.facialMorphSliders) {
                const RE::BSFixedStringCS key{ morph.name.c_str() };
                target.SetShapeBlend(key, static_cast<float>(morph.value));
            }
            for (const auto& region : preset.facialBoneRegions) {
                for (const auto& slider : region.sliders) {
                    if (slider.id != 0) {
                        target.SetFacialBone(slider.id, static_cast<float>(slider.value));
                        continue;
                    }
                    const RE::BSFixedStringCS key{ slider.groupName.c_str() };
                    if (!SetBoneGroup(target, region.regionID, key, static_cast<float>(slider.value))) {
                        return false;
                    }
                }
            }
            return true;
        }

        void ApplyVisuals(
            RE::TESNPC& target,
            const Config::AppearancePreset& preset,
            const Config::ResolvedAppearanceDependencies& dependencies,
            RE::TESNPC* faceNPC)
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
            for (auto* part : dependencies.uniqueHeadParts) {
                collectExtras(collectExtras, part, 0);
            }
            for (auto* part : dependencies.miscHeadParts) {
                collectExtras(collectExtras, part, 0);
            }

            std::vector<RE::BGSHeadPart*> originalHeadParts;
            {
                auto headParts = target.headParts.Lock();
                originalHeadParts.assign((*headParts).begin(), (*headParts).end());
            }
            std::size_t keptCount = 0;
            for (auto* part : originalHeadParts) {
                if (!part) continue;
                const auto slot = static_cast<std::size_t>(part->type.get());
                const bool keep = slot >= dependencies.uniqueHeadParts.size() ||
                                  part == dependencies.uniqueHeadParts[slot] ||
                                  std::ranges::find(desiredExtraParts, part) != desiredExtraParts.end() ||
                                  (part->type.get() == RE::BGSHeadPart::HeadPartType::kMisc &&
                                      std::ranges::find(dependencies.miscHeadParts, part) != dependencies.miscHeadParts.end());
                if (keep) {
                    originalHeadParts[keptCount++] = part;
                } else {
                    target.RemoveHeadPart(part, false);
                }
            }
            originalHeadParts.resize(keptCount);

            auto hasAllExtras = [&](auto& self, const RE::BGSHeadPart* parent, const std::size_t depth) -> bool {
                if (!parent || depth >= 8) {
                    return true;
                }
                for (auto* extra : parent->extraParts) {
                    if (!extra) {
                        continue;
                    }
                    if (std::ranges::find(originalHeadParts, extra) == originalHeadParts.end()) {
                        return false;
                    }
                    if (!self(self, extra, depth + 1)) {
                        return false;
                    }
                }
                return true;
            };

            for (auto* part : dependencies.uniqueHeadParts) {
                if (!part) {
                    continue;
                }
                if (std::ranges::find(originalHeadParts, part) == originalHeadParts.end() ||
                    !hasAllExtras(hasAllExtras, part, 0)) {
                    target.ChangeHeadPart(part);
                }
            }
            for (auto* part : dependencies.miscHeadParts) {
                if (!part) {
                    continue;
                }
                if (std::ranges::find(originalHeadParts, part) == originalHeadParts.end() ||
                    !hasAllExtras(hasAllExtras, part, 0)) {
                    target.ChangeHeadPart(part);
                }
            }

            target.skinToneIndex = preset.skinTone;
            target.teeth = preset.teethCustomization;
            target.jewelryColor = preset.jewelryColor;
            target.eyeColor = preset.eyeColor;
            target.hairColor = preset.hairColor;
            target.facialColor = preset.facialHairColor;
            target.eyebrowColor = preset.browHairColor;

            std::vector<RE::BSFixedString> existingCategories;
            existingCategories.reserve(target.tintAVMData.size());
            for (const auto& avm : target.tintAVMData) {
                existingCategories.push_back(avm.category);
            }
            for (const auto& category : existingCategories) {
                const bool desired = std::ranges::any_of(dependencies.avmLayers, [&](const RE::AVMData& expected) {
                    return category == expected.category;
                });
                if (!desired) {
                    target.RemoveAVMData(category);
                }
            }
            for (const auto& avm : dependencies.avmLayers) {
                target.SetAVMData(avm);
            }

            target.faceNPC = faceNPC;
        }
    }

    bool SetBoneGroup(RE::TESNPC& target, std::uint32_t regionID, const RE::BSFixedStringCS& key, float value)
    {
        target.EnsureFacialBoneGroup(regionID, key);
        const auto* regions = target.facialBoneGroupValues;
        if (!regions) return false;
        const auto region = regions->find(regionID);
        if (region == regions->end() || !region->value) return false;
        // The game can intern identical names in different pools. Pointer-based hashing misses those entries.
        const std::string_view name = key;
        for (auto& entry : *region->value) {
            if (std::string_view{ entry.key } == name) {
                entry.value = value;
                return true;
            }
        }
        REX::ERROR("[NPCPresetApplicator] missing bone group '{}' in region={} base=0x{:08X}", name, regionID, target.GetFormID());
        return false;
    }

    void EnableRuntimeGeneratedFace(RE::TESNPC& target)
    {
        SetGeneratedFace(target, GeneratedFaceFlags::Read(target.actorData.actorBaseFlags.underlying()), true);
    }

    std::expected<void, AppearanceError> ApplyPresetToNPC(
        RE::TESNPC& target, const Config::PreparedAssignment& assignment, FaceGeneration generation, RE::TESNPC* faceSource)
    {
        using enum AppearanceError;
        const auto& dependencies = assignment.dependencies;
        const bool enableGeneratedFace = generation == FaceGeneration::kImmediate || dependencies.avmLayers.empty();
        if (!assignment.preset || !dependencies.Complete() || !dependencies.race) {
            REX::ERROR("[NPCPresetApplicator] incomplete resolved dependencies for base=0x{:08X}", target.GetFormID());
            return std::unexpected(kRejected);
        }

#ifdef OSF_IDENTITY_RECOVERY
        static bool injected{};
        if (!injected && faceSource && faceSource->GetFormID() == 0x124AD) {
            injected = true;
            REX::INFO("[Recovery] injected transient clone failure");
            return std::unexpected(kRetryLater);
        }
#endif
        auto* targetRace = target.GetRace();
        auto* inheritedRace = target.faceNPC ? target.faceNPC->GetRace() : nullptr;
        if (targetRace != dependencies.race) {
            const bool missingGeneratedRace = faceSource && !targetRace && (!inheritedRace || inheritedRace == dependencies.race);
            if (!missingGeneratedRace) {
                REX::WARN("[NPCPresetApplicator] base=0x{:08X} race mismatch target=0x{:08X} inherited=0x{:08X} expected=0x{:08X}; preset skipped",
                    target.GetFormID(),
                    targetRace ? targetRace->GetFormID() : 0,
                    inheritedRace ? inheritedRace->GetFormID() : 0,
                    dependencies.race->GetFormID());
                return std::unexpected(kRejected);
            }
        }

        const bool beforeGeneratedFace = GeneratedFaceFlags::Read(target.actorData.actorBaseFlags.underlying());
#ifndef NDEBUG
        const auto beforeFormChangeFlags = target.formChangeFlags;
        const auto beforeChangeFlags = target.changeFlags;
        const auto beforeFaceNPC = target.faceNPC ? target.faceNPC->GetFormID() : RE::TESFormID{ 0 };
#endif

        try {
            if (!targetRace) {
                target.formRace = dependencies.race;
                if (!target.originalRace) target.originalRace = dependencies.race;
            }
            if (!IDENTITY_TIME("apply.morphs", target.GetFormID(), ApplyMorphs(target, *assignment.preset))) {
                return std::unexpected(kIncomplete);
            }
            IDENTITY_TIME("apply.visuals", target.GetFormID(), ApplyVisuals(target, *assignment.preset, dependencies, faceSource));
            SetGeneratedFace(target, beforeGeneratedFace, enableGeneratedFace);

#ifndef NDEBUG
            const auto afterFaceNPC = target.faceNPC ? target.faceNPC->GetFormID() : RE::TESFormID{ 0 };
            IDENTITY_DEBUG("[NPCPresetApplicator] applied preset directly to base=0x{:08X} avmLayers={} runtimeFaceFlag={} faceNPC=0x{:08X}->0x{:08X} formChangeFlags=0x{:02X}->0x{:02X} changeFlags=0x{:08X}->0x{:08X}",
                target.GetFormID(),
                dependencies.avmLayers.size(),
                enableGeneratedFace,
                beforeFaceNPC,
                afterFaceNPC,
                beforeFormChangeFlags,
                target.formChangeFlags,
                static_cast<std::uint32_t>(beforeChangeFlags),
                static_cast<std::uint32_t>(target.changeFlags));
#endif
            return {};
        } catch (const std::exception& error) {
            REX::ERROR("[NPCPresetApplicator] applying preset to base=0x{:08X} threw: {}", target.GetFormID(), error.what());
        }
        return std::unexpected(kIncomplete);
    }
}
