#include "Config/Preset.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <ranges>
#include <string>
#include <string_view>

namespace
{
    namespace NA = Config;

    std::size_t g_failed = 0;

    void Check(const bool a_condition, const char* a_name)
    {
        std::cout << (a_condition ? "PASS " : "FAIL ") << a_name << '\n';
        if (!a_condition) {
            ++g_failed;
        }
    }

    [[nodiscard]] std::string Read(const std::filesystem::path& a_path)
    {
        std::ifstream stream{ a_path, std::ios::binary };
        return { std::istreambuf_iterator<char>{ stream }, std::istreambuf_iterator<char>{} };
    }

    void Write(const std::filesystem::path& a_path, const std::string_view a_text)
    {
        std::filesystem::create_directories(a_path.parent_path());
        std::ofstream stream{ a_path, std::ios::binary };
        stream.write(a_text.data(), static_cast<std::streamsize>(a_text.size()));
    }

    [[nodiscard]] bool ReplaceOnce(std::string& a_text, const std::string_view a_from,
                                   const std::string_view a_to)
    {
        const auto pos = a_text.find(a_from);
        if (pos == std::string::npos) {
            return false;
        }
        a_text.replace(pos, a_from.size(), a_to);
        return true;
    }

    [[nodiscard]] NA::AppearancePreset* RequirePreset(NA::PresetResult& a_result, const char* a_name)
    {
        Check(a_result.preset.has_value() && a_result.issues.empty(), a_name);
        return a_result.preset ? std::addressof(*a_result.preset) : nullptr;
    }

    [[nodiscard]] NA::PresetNamedMorph* FindMorph(NA::AppearancePreset& a_preset,
                                                   const std::string_view a_name)
    {
        const auto it = std::ranges::find(a_preset.facialMorphSliders, a_name,
                                          &NA::PresetNamedMorph::name);
        return it == a_preset.facialMorphSliders.end() ? nullptr : std::addressof(*it);
    }

    [[nodiscard]] const NA::PresetTintLayer* FindTint(const NA::AppearancePreset& a_preset,
                                                       const std::string_view a_name)
    {
        const auto it = std::ranges::find(a_preset.postBlendLayers, a_name,
                                          &NA::PresetTintLayer::name);
        return it == a_preset.postBlendLayers.end() ? nullptr : std::addressof(*it);
    }

    [[nodiscard]] std::uint32_t PackedTintIntensity(const NA::PresetTintLayer& a_layer)
    {
        return a_layer.packedIntensity;
    }

    [[nodiscard]] bool Rejects(const std::string& a_json)
    {
        const auto result = NA::ParseCkPreset(a_json, "adversarial.npc");
        return result.HasFatalError() && !result.issues.empty();
    }

    [[nodiscard]] bool Accepts(const std::string& a_json)
    {
        const auto result = NA::ParseCkPreset(a_json, "permissive.npc");
        return result.preset.has_value() && result.issues.empty();
    }

    [[nodiscard]] bool RejectsCharGenJson(const std::string& a_json)
    {
        const auto result = NA::ParseCharGenJsonPreset(a_json, "adversarial.json");
        return result.HasFatalError() && !result.issues.empty();
    }
}

int main(const int argc, char* argv[])
{
    namespace NA = Config;
    if (argc == 4 && std::string_view{ argv[1] } == "--weight-edit") {
        auto original = NA::LoadPreset(argv[2]);
        const auto edited = NA::LoadPreset(argv[3]);
        if (!original.preset || !edited.preset) {
            std::cerr << "Could not decode both sides of the weight edit\n";
            return 1;
        }
        Check(original.preset->morphWeights.x != edited.preset->morphWeights.x, "Thin weight changed");
        original.preset->morphWeights.x = edited.preset->morphWeights.x;
        Check(original.preset == edited.preset, "all other decoded appearance data survived the edit");
        return g_failed == 0 ? 0 : 1;
    }
    if (argc > 1) {
        for (int i = 1; i < argc; ++i) {
            const auto result = NA::LoadPreset(argv[i]);
            if (result.preset && result.issues.empty()) {
                std::cout << "PASS " << argv[i] << '\n';
                continue;
            }
            ++g_failed;
            std::cout << "FAIL " << argv[i] << '\n';
            for (const auto& issue : result.issues) {
                std::cout << "  " << issue.code << ": " << issue.message << '\n';
            }
        }
        std::cout << "RESULT failed=" << g_failed << '\n';
        return g_failed == 0 ? 0 : 1;
    }

    const auto fixtures = std::filesystem::path{ "fixtures/osf-identity/Presets/CK" };
    auto baselineResult = NA::LoadPreset(fixtures / "Baseline.npc");
    auto headpartResult = NA::LoadPreset(fixtures / "HeadpartOnly.npc");
    auto facialResult = NA::LoadPreset(fixtures / "FacialMorphOnly.npc");
    auto tintResult = NA::LoadPreset(fixtures / "TintOnly.npc");
    auto bodyResult = NA::LoadPreset(fixtures / "BodyMorphOnly.npc");
    auto compositeResult = NA::LoadPreset(fixtures / "Sarah.npc");

    const auto charGenFixtures =
        std::filesystem::path{ "fixtures/osf-identity/Presets/CharGenMenu" };
    auto charGenBaselineResult = NA::LoadPreset(charGenFixtures / "Baseline.npc");
    auto charGenHeadpartResult = NA::LoadPreset(charGenFixtures / "HeadpartOnly.npc");
    auto charGenFacialResult = NA::LoadPreset(charGenFixtures / "FacialMorphOnly.npc");
    auto charGenTintResult = NA::LoadPreset(charGenFixtures / "TintOnly.npc");
    auto charGenBodyResult = NA::LoadPreset(charGenFixtures / "BodyMorphOnly.npc");
    auto charGenCompositeResult = NA::LoadPreset(charGenFixtures / "Sarah.npc");

    const auto charGenJsonFixture = std::filesystem::path{
        "fixtures/osf-identity/Packs/osf.identity-chargen-smoke/Starfield.esm/00005983.json" };
    auto charGenJsonResult = NA::LoadPreset(charGenJsonFixture);

    auto* baseline = RequirePreset(baselineResult, "CK Baseline.npc decodes");
    auto* headpart = RequirePreset(headpartResult, "CK HeadpartOnly.npc decodes");
    auto* facial = RequirePreset(facialResult, "CK FacialMorphOnly.npc decodes");
    auto* tint = RequirePreset(tintResult, "CK TintOnly.npc decodes");
    auto* body = RequirePreset(bodyResult, "CK BodyMorphOnly.npc decodes");
    auto* composite = RequirePreset(compositeResult, "CK Sarah.npc decodes");
    auto* charGenBaseline = RequirePreset(charGenBaselineResult, "CharGenMenu Baseline.npc decodes");
    auto* charGenHeadpart = RequirePreset(charGenHeadpartResult, "CharGenMenu HeadpartOnly.npc decodes");
    auto* charGenFacial = RequirePreset(charGenFacialResult, "CharGenMenu FacialMorphOnly.npc decodes");
    auto* charGenTint = RequirePreset(charGenTintResult, "CharGenMenu TintOnly.npc decodes");
    auto* charGenBody = RequirePreset(charGenBodyResult, "CharGenMenu BodyMorphOnly.npc decodes");
    auto* charGenComposite = RequirePreset(charGenCompositeResult, "CharGenMenu Sarah.npc decodes");
    auto* charGenJson = RequirePreset(charGenJsonResult, "CharGenMenu Version 2 JSON decodes through .json dispatch");
    if (!baseline || !headpart || !facial || !tint || !body || !composite ||
        !charGenBaseline || !charGenHeadpart || !charGenFacial || !charGenTint ||
        !charGenBody || !charGenComposite || !charGenJson) {
        std::cout << "RESULT failed=" << ++g_failed << '\n';
        return 1;
    }

    std::size_t charGenJsonBoneSliders = 0;
    for (const auto& region : charGenJson->facialBoneRegions) {
        charGenJsonBoneSliders += region.sliders.size();
    }
    Check(charGenJson->sourceFormat == NA::PresetSourceFormat::kCharGenJson &&
              charGenJson->raceForm == NA::PresetFormReference{ "Starfield.esm", 0x347Du } &&
              charGenJson->requiredPlugins.size() == 2 &&
              charGenJson->sex == NA::PresetSex::kFemale && charGenJson->skinTone == 2,
          "CharGen JSON identity dependency and plugin-local race fields decode");
    Check(charGenJson->bodyMorphRegionValues.size() == 5 &&
              charGenJson->headPartForms.size() == 12 &&
              charGenJson->facialMorphSliders.size() == 2 &&
              charGenJson->facialBoneRegions.size() == 3 && charGenJsonBoneSliders == 8 &&
              charGenJson->postBlendLayers.size() == 10,
          "CharGen JSON complete appearance sections normalize into the runtime model");
    Check(charGenJson->morphWeights.x == 0.3 &&
              charGenJson->morphWeights.y == 0.1 &&
              charGenJson->morphWeights.z == 0.2,
          "CharGen Thin Muscular Heavy weights map to runtime thin muscular fat axes");
    const auto* charGenJsonComplexion = FindTint(*charGenJson, "ComplexionMask1");
    const auto* charGenJsonEyeliner = FindTint(*charGenJson, "Eyeliner1");
    const auto* charGenJsonDermaesthetic = FindTint(*charGenJson, "Dermaesthetic");
    Check(charGenJsonComplexion && charGenJsonComplexion->materialType == 1 &&
              charGenJsonComplexion->texturePath == "textures/actors/human/faces/chargen/postblenddetails/complexion/freckles_midface_mask.dds" &&
              charGenJsonComplexion->customColor &&
              charGenJsonComplexion->customColor->red == 166 &&
              charGenJsonComplexion->customColor->green == 70 &&
              charGenJsonComplexion->customColor->blue == 40 &&
              charGenJsonComplexion->customColor->rough == 130 &&
              charGenJsonComplexion->packedIntensity == 9,
          "CharGen JSON AVM type texture RGBA and packed intensity decode directly");
    Check(charGenJsonComplexion && charGenJsonComplexion->customColor &&
              NA::PackAvmColorBytes(*charGenJsonComplexion->customColor) == std::array<std::uint8_t, 4>{ 130, 40, 70, 166 } &&
              charGenJsonEyeliner && charGenJsonEyeliner->customColor &&
              NA::PackAvmColorBytes(*charGenJsonEyeliner->customColor) == std::array<std::uint8_t, 4>{ 255, 11, 11, 11 } &&
              charGenJsonDermaesthetic && charGenJsonDermaesthetic->customColor &&
              NA::PackAvmColorBytes(*charGenJsonDermaesthetic->customColor) == std::array<std::uint8_t, 4>{ 0, 0, 0, 0 },
          "CharGen JSON AVM colors pack in engine [rough, blue, green, red] byte order");

    Check(baseline->npcFormEditorID == "Companion_SarahMorgan" &&
              baseline->raceFormID == "HumanRace" && baseline->sex == NA::PresetSex::kFemale &&
              baseline->skinTone == 2,
          "CK 1.16.244 identity fields decode");
    Check(baseline->bodyMorphRegionValues.size() == 5 &&
              baseline->facialMorphSliders.size() == 37 &&
              baseline->facialBoneRegions.size() == 20 &&
              baseline->postBlendLayers.size() == 9 &&
              baseline->uniqueHeadParts.size() == 14,
          "CK golden structural counts decode");

    auto expected = *baseline;
    const auto oldHair = std::ranges::find(expected.uniqueHeadParts, "Human_Female_Hair_Choppy_Bob");
    Check(oldHair != expected.uniqueHeadParts.end(), "baseline hair headpart found");
    if (oldHair != expected.uniqueHeadParts.end()) {
        *oldHair = "Human_Female_Hair_Faded_Afro";
    }
    Check(expected == *headpart, "HeadpartOnly changes exactly the decoded hair headpart");

    expected = *baseline;
    auto* expectedEyeMorph = FindMorph(expected, "female_eu_md2_Eyes");
    Check(expectedEyeMorph != nullptr, "baseline controlled facial morph found");
    if (expectedEyeMorph) {
        expectedEyeMorph->value = 0.31000000238418579;
    }
    Check(expected == *facial, "FacialMorphOnly changes exactly the decoded eye morph");

    expected = *baseline;
    expected.eyeColor = "Blue";
    Check(expected == *tint, "TintOnly changes exactly decoded EyeColor");

    expected = *baseline;
    expected.bodyMorphRegionValues[1] = 0.31000000238418579;
    Check(expected == *body, "BodyMorphOnly changes exactly decoded body region 1");

    expected = *baseline;
    expected.eyeColor = "Blue";
    expected.bodyMorphRegionValues[1] = 0.31000000238418579;
    auto expectedCompositeHair = std::ranges::find(expected.uniqueHeadParts,
                                                    "Human_Female_Hair_Choppy_Bob");
    if (expectedCompositeHair != expected.uniqueHeadParts.end()) {
        *expectedCompositeHair = "Human_Female_Hair_Faded_Afro";
    }
    auto* expectedCompositeMorph = FindMorph(expected, "female_eu_md2_Eyes");
    if (expectedCompositeMorph) {
        expectedCompositeMorph->value = 0.31000000238418579;
    }
    Check(expected == *composite, "Sarah composite is exactly the four decoded controlled edits");

    Check(charGenBaseline->npcFormEditorID.empty() &&
              charGenBaseline->raceFormID == "HumanRace" &&
              charGenBaseline->sex == NA::PresetSex::kFemale && charGenBaseline->skinTone == 2,
          "CharGenMenu producer contract and identity fields decode");
    Check(charGenBaseline->bodyMorphRegionValues.size() == 5 &&
              charGenBaseline->facialMorphSliders.size() == 37 &&
              charGenBaseline->facialBoneRegions.size() == 20 &&
              charGenBaseline->postBlendLayers.size() == 9 &&
              charGenBaseline->uniqueHeadParts.size() == 14,
          "CharGenMenu golden structural counts decode");

    expected = *charGenBaseline;
    const auto charGenOldHair =
        std::ranges::find(expected.uniqueHeadParts, "Human_Female_Hair_Choppy_Bob");
    Check(charGenOldHair != expected.uniqueHeadParts.end(), "CharGenMenu baseline hair headpart found");
    if (charGenOldHair != expected.uniqueHeadParts.end()) {
        *charGenOldHair = "Human_Female_Hair_Faded_Afro";
    }
    Check(expected == *charGenHeadpart,
          "CharGenMenu HeadpartOnly changes exactly the decoded hair headpart");

    expected = *charGenBaseline;
    auto* charGenExpectedEyeMorph = FindMorph(expected, "female_eu_md2_Eyes");
    Check(charGenExpectedEyeMorph != nullptr, "CharGenMenu baseline controlled facial morph found");
    if (charGenExpectedEyeMorph) {
        charGenExpectedEyeMorph->value = 0.31000000238418579;
    }
    Check(expected == *charGenFacial,
          "CharGenMenu FacialMorphOnly changes exactly the decoded eye morph");

    expected = *charGenBaseline;
    expected.eyeColor = "Blue";
    Check(expected == *charGenTint, "CharGenMenu TintOnly changes exactly decoded EyeColor");

    expected = *charGenBaseline;
    expected.bodyMorphRegionValues[1] = 0.31000000238418579;
    Check(expected == *charGenBody,
          "CharGenMenu BodyMorphOnly changes exactly decoded body region 1");

    expected = *charGenBaseline;
    expected.eyeColor = "Blue";
    expected.bodyMorphRegionValues[1] = 0.31000000238418579;
    const auto charGenCompositeHair =
        std::ranges::find(expected.uniqueHeadParts, "Human_Female_Hair_Choppy_Bob");
    if (charGenCompositeHair != expected.uniqueHeadParts.end()) {
        *charGenCompositeHair = "Human_Female_Hair_Faded_Afro";
    }
    auto* charGenCompositeMorph = FindMorph(expected, "female_eu_md2_Eyes");
    if (charGenCompositeMorph) {
        charGenCompositeMorph->value = 0.31000000238418579;
    }
    Check(expected == *charGenComposite,
          "CharGenMenu Sarah composite is exactly the four decoded controlled edits");

    bool tintPackingMatches = baseline->postBlendLayers.size() == charGenBaseline->postBlendLayers.size();
    for (const auto& ckLayer : baseline->postBlendLayers) {
        const auto* charGenLayer = FindTint(*charGenBaseline, ckLayer.name);
        tintPackingMatches = tintPackingMatches && charGenLayer &&
                             PackedTintIntensity(ckLayer) == PackedTintIntensity(*charGenLayer);
    }
    Check(tintPackingMatches,
          "CharGenMenu 1/128 tint encoding normalizes to the CK runtime packed intensities");

    const auto baselineJson = Read(fixtures / "Baseline.npc");
    const auto charGenBaselineJson = Read(charGenFixtures / "Baseline.npc");
    const auto charGenJsonText = Read(charGenJsonFixture);
    Check(!baselineJson.empty(), "baseline JSON read for adversarial corpus");
    Check(!charGenBaselineJson.empty(), "CharGenMenu baseline JSON read for adversarial corpus");
    Check(!charGenJsonText.empty(), "CharGenMenu Version 2 JSON read for adversarial corpus");

    Check(Rejects(baselineJson.substr(0, baselineJson.size() / 2)), "truncated JSON rejected");
    Check(Rejects(baselineJson + " trailing"), "trailing data rejected");
    Check(RejectsCharGenJson(charGenJsonText.substr(0, charGenJsonText.size() / 2)) &&
              RejectsCharGenJson(charGenJsonText + " trailing"),
          "truncated and trailing CharGen JSON data rejected");

    auto missingBodyJson = charGenJsonText;
    const auto missingBodyStart = missingBodyJson.find(R"(    "BodyMorphRegionValues": [)");
    const auto missingBodyEnd = missingBodyJson.find(R"(    "Dependencies": [)", missingBodyStart);
    if (missingBodyStart != std::string::npos && missingBodyEnd != std::string::npos) {
        missingBodyJson.erase(missingBodyStart, missingBodyEnd - missingBodyStart);
    }
    const auto missingBodyResult = NA::ParseCharGenJsonPreset(missingBodyJson, "missing-body.json");
    Check(missingBodyStart != std::string::npos && missingBodyEnd != std::string::npos &&
              missingBodyResult.preset && missingBodyResult.issues.empty() &&
              missingBodyResult.preset->bodyMorphRegionValues.empty(),
          "omitted CharGen JSON body morph data normalizes to empty array");

    auto signedBodyJson = charGenJsonText;
    const auto signedBodyStart = signedBodyJson.find(R"(    "BodyMorphRegionValues": [)");
    const auto signedBodyEnd = signedBodyJson.find(R"(    "Dependencies": [)", signedBodyStart);
    if (signedBodyStart != std::string::npos && signedBodyEnd != std::string::npos) {
        signedBodyJson.replace(
            signedBodyStart,
            signedBodyEnd - signedBodyStart,
            "    \"BodyMorphRegionValues\": [-1.0, -0.45, 0.0, 0.25, 1.0],\n");
    }
    const auto signedBodyRes = NA::ParseCharGenJsonPreset(signedBodyJson, "signed-body.json");
    Check(signedBodyRes.preset && signedBodyRes.issues.empty() &&
              signedBodyRes.preset->bodyMorphRegionValues.size() == 5 &&
              signedBodyRes.preset->bodyMorphRegionValues[0] == -1.0 &&
              signedBodyRes.preset->bodyMorphRegionValues[1] == -0.45 &&
              signedBodyRes.preset->bodyMorphRegionValues[4] == 1.0,
          "signed CharGen JSON body morph values in [-1, 1] accepted");
    auto badSignedBodyJson = signedBodyJson;
    Check(ReplaceOnce(badSignedBodyJson, "-1.0,", "-1.01,") && RejectsCharGenJson(badSignedBodyJson),
          "below-range signed CharGen JSON body morph value rejected");
    badSignedBodyJson = signedBodyJson;
    Check(ReplaceOnce(badSignedBodyJson, "1.0]", "1.01]") && RejectsCharGenJson(badSignedBodyJson),
          "above-range CharGen JSON body morph value rejected");

    auto jsonModified = charGenJsonText;
    Check(ReplaceOnce(jsonModified, "{", R"({"Surprise":1,)") && RejectsCharGenJson(jsonModified),
          "unknown CharGen JSON root property rejected");

    jsonModified = charGenJsonText;
    Check(ReplaceOnce(jsonModified, R"("Version": 2)", R"("Version": 1)") && RejectsCharGenJson(jsonModified),
          "unsupported CharGen JSON producer version rejected");

    jsonModified = charGenJsonText;
    Check(ReplaceOnce(jsonModified, R"("Race": "Starfield.esm|347D")", R"("Race": "Missing.esm|347D")") && RejectsCharGenJson(jsonModified),
          "CharGen JSON form reference plugin must be declared as a dependency");

    jsonModified = charGenJsonText;
    Check(ReplaceOnce(jsonModified, R"("Race": "Starfield.esm|347D")", R"("Race": "Starfield.esm|GG")") && RejectsCharGenJson(jsonModified),
          "malformed CharGen JSON plugin-local form reference rejected");

    jsonModified = charGenJsonText;
    Check(ReplaceOnce(jsonModified, R"("128": 0.125)", R"("0": 0.125)") && RejectsCharGenJson(jsonModified),
          "zero CharGen additional-slider ID rejected before runtime normalization");

    const auto rejectsAlias = [&](std::string_view key, std::string_view replacement) {
        auto text = charGenJsonText;
        if (!ReplaceOnce(text, key, replacement)) return false;
        const auto result = NA::ParseCharGenJsonPreset(text);
        return !result.preset && result.issues.size() == 1 && result.issues.front().code == "duplicate_numeric_id";
    };
    Check(rejectsAlias(R"("108":)", R"("0108": -0.5, "108":)"), "different keys cannot address the same direct slider");
    Check(rejectsAlias(R"("1": {)", R"("1": {}, "01": {)"), "different keys cannot address the same region");

    jsonModified = charGenJsonText;
    Check(ReplaceOnce(jsonModified, R"("1": {)", R"("1": {"Nose": 0.5}, "1": {)") &&
              ReplaceOnce(jsonModified, R"("128":)", R"("128": -0.5, "128":)") &&
              ReplaceOnce(jsonModified, R"("108":)", R"("0108":)") &&
              ReplaceOnce(jsonModified, R"("3": {)", R"("03": {)") &&
              NA::ParseCharGenJsonPreset(jsonModified).preset == charGenJsonResult.preset,
          "repeated keys replace the whole value and unambiguous padded IDs preserve the ordered face data");

    // Exercise growth and late replacements without a wall-clock assertion.
    std::string manySliders;
    for (int id = 8000; id > 0; --id) {
        manySliders += '"' + std::to_string(id) + "\":0.25,";
    }
    manySliders += R"("8000":-0.5)";
    jsonModified = charGenJsonText;
    const auto firstSlider = jsonModified.find(R"("108":)");
    const auto endSliders = jsonModified.find('}', firstSlider);
    if (endSliders != std::string::npos) jsonModified.replace(firstSlider, endSliders - firstSlider, manySliders);
    const auto large = NA::ParseCharGenJsonPreset(jsonModified);
    Check(large.preset && !large.preset->facialBoneRegions.empty() &&
              large.preset->facialBoneRegions.back().sliders.size() == 8000 &&
              large.preset->facialBoneRegions.back().sliders.front() == NA::PresetBoneSlider{ {}, 8000, -0.5 } &&
              large.preset->facialBoneRegions.back().sliders.back().id == 1,
          "large slider objects retain source order and replace earlier values");

    jsonModified = charGenJsonText;
    Check(ReplaceOnce(jsonModified, R"("Intensity": 0.0703125)", R"("Intensity": 0.24)") && RejectsCharGenJson(jsonModified),
          "non-quantized CharGen JSON tint intensity rejected");

    jsonModified = charGenJsonText;
    Check(ReplaceOnce(jsonModified, "textures/actors/", "textures/../") && RejectsCharGenJson(jsonModified),
          "CharGen JSON texture traversal rejected before resource lookup");

    jsonModified = charGenJsonText;
    Check(ReplaceOnce(jsonModified, R"("Type": 1)", R"("Type": 3)") && RejectsCharGenJson(jsonModified),
          "unsupported CharGen JSON AVM type rejected");

    jsonModified = charGenJsonText;
    Check(ReplaceOnce(jsonModified, R"("a": 0)", R"("a": 256)") && RejectsCharGenJson(jsonModified),
          "CharGen JSON AVM color channel overflow rejected");

    // A repeated key is not rejected: Glaze takes the last occurrence, matching
    // every mainstream JSON reader. The pack author sees the value they wrote
    // last rather than an error.
    auto modified = baselineJson;
    Check(ReplaceOnce(modified, "{", R"({"Surprise":1,)") && Rejects(modified),
          "unknown root property rejected");

    modified = baselineJson;
    Check(ReplaceOnce(modified, R"("EyeColor" : "Green",)", "") && Rejects(modified),
          "missing required property rejected");

    modified = baselineJson;
    Check(ReplaceOnce(modified, R"("SkinTone" : 2)", R"("SkinTone" : "2")") && Rejects(modified),
          "wrong primitive type rejected");

    modified = baselineJson;
    Check(ReplaceOnce(modified, R"("SkinTone" : 2)", R"("SkinTone" : 4281943808)") && Rejects(modified),
          "CK SkinTone rejects upper-byte data");

    modified = charGenBaselineJson;
    auto paddedSkinToneReplaced = ReplaceOnce(modified, R"("SkinTone": 2)", R"("SkinTone": 4281943808)");
    auto paddedSkinToneResult = NA::ParseCkPreset(modified, "char-gen-padded-skin-tone.npc");
    Check(paddedSkinToneReplaced && paddedSkinToneResult.preset && paddedSkinToneResult.issues.empty() &&
              paddedSkinToneResult.preset->skinTone == 0,
          "CharGenMenu SkinTone ignores producer padding and preserves the low byte");

    modified = charGenBaselineJson;
    auto maxSkinToneReplaced = ReplaceOnce(modified, R"("SkinTone": 2)", R"("SkinTone": 4294967295)");
    auto maxSkinToneResult = NA::ParseCkPreset(modified, "char-gen-max-skin-tone.npc");
    Check(maxSkinToneReplaced && maxSkinToneResult.preset && maxSkinToneResult.issues.empty() &&
              maxSkinToneResult.preset->skinTone == 255,
          "CharGenMenu SkinTone accepts the full producer uint32 range");

    modified = charGenBaselineJson;
    Check(ReplaceOnce(modified, R"("SkinTone": 2)", R"("SkinTone": 4294967296)") && Rejects(modified),
          "CharGenMenu SkinTone uint32 overflow rejected");

    modified = charGenBaselineJson;
    Check(ReplaceOnce(modified, R"("SkinTone": 2)", R"("SkinTone": -1)") && Rejects(modified),
          "negative CharGenMenu SkinTone rejected");

    modified = baselineJson;
    Check(ReplaceOnce(modified, R"("Sex" : "Female")", R"("Sex" : "Unknown")") && Rejects(modified),
          "unsupported Sex value rejected");

    modified = baselineJson;
    Check(ReplaceOnce(modified, R"("z" : 0)", R"("z" : 0, "w" : 0)") && Rejects(modified),
          "unknown nested property rejected");

    modified = baselineJson;
    Check(ReplaceOnce(modified, "[ 0, 0.20999999344348907, 0, 0, 0 ]",
                      "[ 0, 0.20999999344348907, 0, 0 ]") && Rejects(modified),
          "wrong body region count rejected");

    modified = baselineJson;
    auto emptyBodyReplaced = ReplaceOnce(modified, "[ 0, 0.20999999344348907, 0, 0, 0 ]", "[]");
    auto emptyBodyResult = NA::ParseCkPreset(modified, "empty-body-regions.npc");
    Check(emptyBodyReplaced && emptyBodyResult.preset && emptyBodyResult.issues.empty() &&
              emptyBodyResult.preset->bodyMorphRegionValues.empty(),
          "producer-empty body morph region array normalizes to empty array");

    modified = baselineJson;
    Check(ReplaceOnce(modified, "[ 0, 0.20999999344348907, 0, 0, 0 ]",
                      "[ -0.45, 0.20999999344348907, 0, -1, 1 ]") && Accepts(modified),
          "signed body morph region values in [-1, 1] accepted");

    modified = baselineJson;
    Check(ReplaceOnce(modified, "[ 0, 0.20999999344348907, 0, 0, 0 ]",
                      "[ 0, -1.25, 0, 0, 0 ]") && Rejects(modified),
          "below-range signed body value rejected");

    modified = baselineJson;
    Check(ReplaceOnce(modified, "[ 0, 0.20999999344348907, 0, 0, 0 ]",
                      "[ 0, 1.25, 0, 0, 0 ]") && Rejects(modified),
          "out-of-range body value rejected");

    modified = baselineJson;
    Check(ReplaceOnce(modified, R"("x" : 0.20999999344348907)", R"("x" : -0.1)") && Rejects(modified),
          "out-of-range morph weight rejected");

    modified = baselineJson;
    Check(ReplaceOnce(modified, R"("Value" : -0.86000001430511475)", R"("Value" : -1.1)") &&
              Rejects(modified),
          "out-of-range bone slider rejected");

    modified = baselineJson;
    Check(ReplaceOnce(modified, R"("GroupName" : "Chin")", R"("GroupName" : "")") && Rejects(modified),
          "a CK slider with no group and no direct ID is rejected");
    Check(ReplaceOnce(modified, R"("ID" : 0)", R"("ID" : -7)") && Accepts(modified),
          "a CK direct slider needs no group name");
    Check(ReplaceOnce(modified, R"("GroupName" : "")", R"("GroupName" : "Chin")") && Accepts(modified),
          "a CK direct slider may retain its group name");

    modified = baselineJson;
    Check(ReplaceOnce(modified, R"("Name" : "female_af_md1_Forehead")",
                      R"("Name" : "female_af_md1_Ears")") && Accepts(modified),
          "duplicate facial morph name accepted");

    modified = baselineJson;
    Check(ReplaceOnce(modified, R"("RegionID" : 3)", R"("RegionID" : 1)") && Accepts(modified),
          "duplicate facial bone region accepted");

    modified = baselineJson;
    Check(ReplaceOnce(modified, R"("GroupName" : "Eyes")", R"("GroupName" : "Chin")") &&
              Accepts(modified),
          "duplicate facial bone slider group and ID accepted");

    modified = baselineJson;
    Check(ReplaceOnce(modified, R"("Name" : "Cheeks2")", R"("Name" : "Cheeks1")") && Accepts(modified),
          "duplicate tint layer name accepted");

    modified = baselineJson;
    Check(ReplaceOnce(modified, R"("RegionID" : 1)", R"("RegionID" : 4294967295)") && Accepts(modified),
          "full 32-bit facial bone region ID range accepted");

    modified = baselineJson;
    auto signedRegionReplaced = ReplaceOnce(modified, R"("RegionID" : 1)", R"("RegionID" : -1)");
    auto signedRegionResult = NA::ParseCkPreset(modified, "signed-region-id.npc");
    Check(signedRegionReplaced && signedRegionResult.preset && signedRegionResult.issues.empty() &&
              !signedRegionResult.preset->facialBoneRegions.empty() &&
              signedRegionResult.preset->facialBoneRegions.front().regionID == 0xFFFFFFFFu,
          "producer-signed facial bone region ID preserves its 32-bit bit pattern");

    modified = baselineJson;
    Check(ReplaceOnce(modified, R"("RegionID" : 1)", R"("RegionID" : -2147483649)") && Rejects(modified),
          "facial bone region ID signed underflow rejected before conversion");

    modified = baselineJson;
    auto signedSliderReplaced = ReplaceOnce(modified, R"("ID" : 0)", R"("ID" : -1)");
    auto signedSliderResult = NA::ParseCkPreset(modified, "signed-slider-id.npc");
    Check(signedSliderReplaced && signedSliderResult.preset && signedSliderResult.issues.empty() &&
              !signedSliderResult.preset->facialBoneRegions.empty() &&
              !signedSliderResult.preset->facialBoneRegions.front().sliders.empty() &&
              signedSliderResult.preset->facialBoneRegions.front().sliders.front().id == 0xFFFFFFFFu,
          "producer-signed facial bone slider ID preserves its 32-bit bit pattern");

    modified = baselineJson;
    Check(ReplaceOnce(modified, R"("RegionID" : 1)", R"("RegionID" : 4294967296)") && Rejects(modified),
          "facial bone region ID overflow rejected before conversion");

    modified = baselineJson;
    Check(ReplaceOnce(modified, R"("Intensity" : 1,)", R"("Intensity" : 1.01,)") && Rejects(modified),
          "out-of-range tint intensity rejected");

    modified = charGenBaselineJson;
    Check(ReplaceOnce(modified, R"("Intensity": 0.2890625,)", R"("Intensity": 0.29,)") &&
              Rejects(modified),
          "non-quantized CharGenMenu tint intensity rejected");

    modified = charGenBaselineJson;
    auto extendedTintReplaced = ReplaceOnce(modified, R"("Intensity": 0.2890625,)", R"("Intensity": 0.5078125,)");
    auto extendedTintResult = NA::ParseCkPreset(modified, "char-gen-extended-tint.npc");
    const auto* extendedTint = extendedTintResult.preset ? FindTint(*extendedTintResult.preset, "Dermaesthetic") : nullptr;
    Check(extendedTintReplaced && extendedTintResult.preset && extendedTintResult.issues.empty() &&
              extendedTint && extendedTint->packedIntensity == 65,
          "CharGenMenu tint intensity preserves packed values above 64");

    modified = charGenBaselineJson;
    auto maxTintReplaced = ReplaceOnce(modified, R"("Intensity": 0.2890625,)", R"("Intensity": 1,)");
    auto maxTintResult = NA::ParseCkPreset(modified, "char-gen-max-tint.npc");
    const auto* maxTint = maxTintResult.preset ? FindTint(*maxTintResult.preset, "Dermaesthetic") : nullptr;
    Check(maxTintReplaced && maxTintResult.preset && maxTintResult.issues.empty() &&
              maxTint && maxTint->packedIntensity == 128,
          "CharGenMenu tint intensity accepts the producer packed maximum");

    modified = charGenBaselineJson;
    Check(ReplaceOnce(modified, R"("Intensity": 0.2890625,)", R"("Intensity": 1.0078125,)") &&
              Rejects(modified),
          "out-of-range CharGenMenu tint intensity rejected");

    auto customColorJson = charGenBaselineJson;
    auto customColorInserted = ReplaceOnce(
        customColorJson,
        R"("ModulationValue": {)",
        R"("ModulationValue": {"CustomColorValue":{"Blue":87,"Green":132,"Red":119,"Rough":229},)");
    auto customColorResult = NA::ParseCkPreset(customColorJson, "char-gen-custom-color.npc");
    const auto* customTint = customColorResult.preset ? FindTint(*customColorResult.preset, "Dermaesthetic") : nullptr;
    Check(customColorInserted && customColorResult.preset && customColorResult.issues.empty() &&
              customTint && customTint->customColor &&
              customTint->customColor->red == 119 && customTint->customColor->green == 132 &&
              customTint->customColor->blue == 87 && customTint->customColor->rough == 229 &&
              NA::PackAvmColorBytes(*customTint->customColor) == std::array<std::uint8_t, 4>{ 229, 87, 132, 119 },
          "CharGenMenu custom modulation color decodes and packs in engine [rough, blue, green, red] byte order");

    modified = customColorJson;
    Check(ReplaceOnce(modified, R"("Blue":87)", R"("Blue":256)") && Rejects(modified),
          "custom modulation color channel overflow rejected");

    modified = customColorJson;
    Check(ReplaceOnce(modified, R"("Rough":229)", R"("Rough":-1)") && Rejects(modified),
          "negative custom modulation roughness rejected");

    modified = baselineJson;
    Check(ReplaceOnce(modified, R"("NPCFormEditorID" : "Companion_SarahMorgan")",
                      R"("NPCFormEditorID" : "")") && Rejects(modified),
          "empty editor ID requires the complete CharGenMenu intensity contract");

    modified = baselineJson;
    Check(ReplaceOnce(modified, "[ 0, 0.20999999344348907, 0, 0, 0 ]",
                      "[ 01, 0.20999999344348907, 0, 0, 0 ]") && Rejects(modified),
          "invalid numeric leading zero rejected");

    modified = baselineJson;
    Check(ReplaceOnce(modified, "[ 0, 0.20999999344348907, 0, 0, 0 ]",
                      "[ 1e999, 0.20999999344348907, 0, 0, 0 ]") && Rejects(modified),
          "non-finite numeric result rejected");

    modified = baselineJson;
    Check(ReplaceOnce(modified, R"("EyeColor" : "Green")",
                      std::string{ R"("EyeColor" : ")" } + std::string(257, 'A') + R"(")") &&
              Accepts(modified),
          "long semantic string accepted");

    modified = baselineJson;
    Check(ReplaceOnce(modified, "[ 0, 0.20999999344348907, 0, 0, 0 ]",
                      "[ 1e-1, 0.20999999344348907, 0, 0, 0 ]") &&
              !NA::ParseCkPreset(modified, "exponent.npc").HasFatalError(),
          "finite exponent JSON number accepted");

    std::string oversized(NA::kMaxPresetBytes + 1, ' ');
    Check(Rejects(oversized), "preset byte bound enforced before parse");

    const auto tempRoot = std::filesystem::absolute("tmp/npc-appearance-preset-tests");
    std::filesystem::remove_all(tempRoot);
    Write(tempRoot / "wrong.txt", baselineJson);
    Write(tempRoot / "wrong-format.npc", charGenJsonText);
    Write(tempRoot / "empty.npc", "");
    Write(tempRoot / "empty.json", "");
    Check(NA::LoadPreset(tempRoot / "wrong.txt").HasFatalError(), "unsupported preset extension rejected");
    Check(NA::LoadPreset(tempRoot / "wrong-format.npc").HasFatalError(),
          "renamed CharGen JSON remains rejected by the strict NPC decoder");
    Check(NA::LoadPreset(tempRoot / "empty.npc").HasFatalError() &&
              NA::LoadPreset(tempRoot / "empty.json").HasFatalError(),
          "empty NPC and JSON presets rejected");
    std::filesystem::remove_all(tempRoot);

    std::cout << "RESULT failed=" << g_failed << '\n';
    return g_failed == 0 ? 0 : 1;
}
