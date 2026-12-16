#pragma once

#include "./Preset.h"

#include <functional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace Config
{
    class PluginLookupCache;

    struct DependencyIssue
    {
        std::string field;
        std::string value;
        std::string code;
        std::string message;
    };

    struct ResolvedAppearanceDependencies
    {
        RE::TESRace* race{ nullptr };
        std::vector<RE::BGSHeadPart*> miscHeadParts;
        std::vector<RE::BGSHeadPart*> uniqueHeadParts;
        std::vector<RE::AVMData> avmLayers;
        bool formReferencesComplete{ false };
        bool boneReferencesComplete{ false };
        bool shapeReferencesComplete{ false };
        bool avmReferencesComplete{ false };
        bool colorReferencesComplete{ false };
        std::vector<DependencyIssue> issues;

        bool Complete() const noexcept
        {
            return formReferencesComplete && boneReferencesComplete && shapeReferencesComplete && colorReferencesComplete && avmReferencesComplete && issues.empty();
        }
    };

    struct TransparentStringHash
    {
        using is_transparent = void;

        [[nodiscard]] std::size_t operator()(const std::string_view a_text) const noexcept
        {
            return std::hash<std::string_view>{}(a_text);
        }
    };

    using BoneGroupSet = std::unordered_set<std::string, TransparentStringHash, std::equal_to<>>;

    struct ResolverContext
    {
        struct BoneGroupCatalog
        {
            const RE::TESRace* race{ nullptr };
            RE::SEX sex{ RE::SEX::kNone };
            BoneGroupSet groups;
        };

        const PluginLookupCache* plugins{ nullptr };
        std::vector<BoneGroupCatalog> boneCatalogs;
    };

    ResolvedAppearanceDependencies ResolveAppearanceDependencies(const AppearancePreset& a_preset, RE::TESNPC* a_target, ResolverContext* a_context = nullptr);
}
