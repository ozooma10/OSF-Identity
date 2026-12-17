#pragma once

#include "./Config.h"
#include "./Preset.h"

#include <optional>
#include <string_view>

namespace Config::Detail
{
    inline constexpr std::uintmax_t kMaxReferenceBytes = 4096;

    void AddIssue(DiscoveryResult& a_result, const std::filesystem::path& a_path, std::size_t a_offset, std::string a_code, std::string a_message);

    [[nodiscard]] bool IsPluginName(std::string_view a_name);

    [[nodiscard]] bool ParseLocalFormID(std::string_view a_text, std::uint32_t& a_out);

    [[nodiscard]] std::optional<PresetSourceFormat> PresetFormatFromExtension(const std::filesystem::path& a_path);

    [[nodiscard]] std::optional<PresetSourceFormat> PresetFormatFromFilename(std::string_view a_filename) noexcept;

    [[nodiscard]] bool IsReferenceFilename(std::string_view a_filename) noexcept;

    [[nodiscard]] bool IsReferenceExtension(const std::filesystem::path& a_path);

    [[nodiscard]] bool ParsePresetReferencePath(std::string_view a_raw, std::filesystem::path& a_outRelativePath, std::string& a_outNormalized, std::string& a_error);

    [[nodiscard]] bool ValidatePresetFile(const std::filesystem::path& a_packPath, const std::filesystem::path& a_candidatePath, std::filesystem::path& a_out, std::string& a_error);

    [[nodiscard]] bool ValidateReferenceFile(const std::filesystem::path& a_packPath, const std::filesystem::path& a_candidatePath, std::filesystem::path& a_out, std::string& a_error);

    [[nodiscard]] bool ValidateReferencedPresetFile(const std::filesystem::path& a_presetsCanonicalRoot, const std::filesystem::path& a_relativePresetPath, std::filesystem::path& a_out, std::string& a_code, std::string& a_error);
}
