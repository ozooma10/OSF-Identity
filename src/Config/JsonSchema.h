#pragma once

#include <glaze/glaze.hpp>

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

// schema for CK .npc and CharGenMenu v2 .json preset files
// member names match JSON keys exactly
namespace Config::Schema
{
    // Glaze writes through operator[]. Keep the producer's order for engine writes,
    // but replace a repeated key's whole value, including any nested groups.
    template <class T>
    class OrderedObject
    {
    public:
        using key_type = std::string;
        using mapped_type = T;
        using value_type = std::pair<std::string, T>;

        T& operator[](const std::string& key)
        {
            // Most exports have only a few keys per object. Index once when the scan would grow.
            constexpr std::size_t kSmallObject = 16;
            if (m_entries.empty()) m_entries.reserve(4);
            if (m_entries.size() < kSmallObject) {
                const auto it = std::ranges::find(m_entries, key, &value_type::first);
                if (it != m_entries.end()) return it->second = T{};
            } else {
                if (!m_index) {
                    m_index.emplace();
                    for (std::size_t i = 0; i < m_entries.size(); ++i) m_index->emplace(m_entries[i].first, i);
                }
                const auto [it, inserted] = m_index->try_emplace(key, m_entries.size());
                if (!inserted) return m_entries[it->second].second = T{};
            }
            return m_entries.emplace_back(key, T{}).second;
        }

        auto begin() noexcept { return m_entries.begin(); }
        auto end() noexcept { return m_entries.end(); }
        auto size() const noexcept { return m_entries.size(); }
        bool empty() const noexcept { return m_entries.empty(); }

    private:
        std::vector<value_type> m_entries;
        std::optional<std::unordered_map<std::string, std::size_t>> m_index;
    };

    struct Weights
    {
        double x{ 0.0 };
        double y{ 0.0 };
        double z{ 0.0 };
    };

    struct NamedMorph
    {
        std::string Name;
        double Value{ 0.0 };
    };

    struct BoneSlider
    {
        std::string GroupName;
        // Read as signed so an out-of-range value is caught by the range check instead of silently wrapping into an unsigned type.
        std::int64_t ID{ 0 };
        double Value{ 0.0 };
    };

    struct BoneRegion
    {
        std::int64_t RegionID{ 0 };
        std::vector<BoneSlider> SlidersA;
    };

    struct ValueWrapper
    {
        std::string Value;
    };

    struct CustomColor
    {
        // Read as signed so invalid negative and overflowing channel values are rejected explicitly before conversion to the engine's byte channels.
        std::int64_t Blue{ 0 };
        std::int64_t Green{ 0 };
        std::int64_t Red{ 0 };
        std::int64_t Rough{ 0 };
    };

    struct Modulation
    {
        std::string Value;
        std::optional<CustomColor> CustomColorValue;
    };

    struct TintLayer
    {
        double Intensity{ 0.0 };
        Modulation ModulationValue;
        std::string Name;
        ValueWrapper Value;
    };

    struct PostBlend
    {
        std::vector<TintLayer> LayersA;
    };

    struct CkPreset
    {
        std::vector<double> BodyMorphRegionValuesA;
        std::string BrowHairColor;
        std::string EyeColor;
        std::vector<BoneRegion> FacialBoneRegionDataA;
        std::string FacialHairColor;
        std::vector<NamedMorph> FacialMorphSliderDataA;
        std::string HairColor;
        std::string JewelryColor;
        std::vector<std::string> MiscHeadPartsA;
        Weights MorphWeights;
        std::string NPCFormEditorID;
        PostBlend PostBlendFaceCustomization;
        std::string RaceFormID;
        std::string Sex;
        std::int64_t SkinTone{ 0 };
        std::string TeethCustomization;
        std::vector<std::string> UniqueHeadPartsA;
    };

    struct CharGenColor
    {
        std::int64_t a{ 0 };
        std::int64_t b{ 0 };
        std::int64_t g{ 0 };
        std::int64_t r{ 0 };
    };

    struct CharGenHeadPartData
    {
        CharGenColor Color;
        std::string Group;
        double Intensity{ 0.0 };
        std::string Name;
        std::string Texture;
        std::int64_t Type{ 0 };
        std::int64_t unk04{ 0 };
    };

    struct CharGenWeight
    {
        double Heavy{ 0.0 };
        double Muscular{ 0.0 };
        double Thin{ 0.0 };
    };

    struct CharGenJsonPreset
    {
        OrderedObject<double> AdditionalSliders;
        std::optional<std::vector<double>> BodyMorphRegionValues;
        std::vector<std::string> Dependencies;
        std::string EyeColor;
        std::string EyebrowColor;
        std::string FacialHairColor;
        std::string Gender;
        std::string HairColor;
        std::vector<CharGenHeadPartData> HeadPartData;
        std::vector<std::string> HeadParts;
        std::string JewelryColor;
        OrderedObject<OrderedObject<double>> Morphs;
        std::string Name;
        std::int64_t Pronoun{ 0 };
        std::string Race;
        OrderedObject<double> ShapeBlendData;
        std::int64_t SkinTone{ 0 };
        std::string Teeth;
        std::int64_t Version{ 0 };
        CharGenWeight Weight;
        std::string unk470;
    };

    // Reject unknown keys (Glaze's default), require every non-optional member, and refuse anything but whitespace after the root value.
    struct ParseOpts : glz::opts
    {
        bool validate_trailing_whitespace = true;
    };

    consteval ParseOpts MakeParseOpts()
    {
        ParseOpts opts{};
        opts.error_on_missing_keys = true;
        // ParseCkPreset and ParseCharGenJsonPreset take a std::string_view, which may not be null-terminated.
        opts.null_terminated = false;
        return opts;
    }

    inline constexpr auto kParseOpts = MakeParseOpts();
}
