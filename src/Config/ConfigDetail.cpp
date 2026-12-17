#include "ConfigDetail.h"

#include "Util/String.h"

#include <algorithm>
#include <charconv>
#include <system_error>
#include <utility>

namespace Config::Detail
{
    namespace
    {
        [[nodiscard]] bool PathComponentEquals(const std::filesystem::path& a_left, const std::filesystem::path& a_right)
        {
#ifdef _WIN32
            return _wcsicmp(a_left.c_str(), a_right.c_str()) == 0;
#else
            return a_left == a_right;
#endif
        }

        [[nodiscard]] bool IsWithin(const std::filesystem::path& a_root, const std::filesystem::path& a_candidate)
        {
            auto rootIt = a_root.begin();
            auto candidateIt = a_candidate.begin();
            for (; rootIt != a_root.end(); ++rootIt, ++candidateIt) {
                if (candidateIt == a_candidate.end() || !PathComponentEquals(*rootIt, *candidateIt)) {
                    return false;
                }
            }
            return true;
        }
    }

    void AddIssue(DiscoveryResult& a_result, const std::filesystem::path& a_path, const std::size_t a_offset, std::string a_code, std::string a_message)
    {
        a_result.issues.push_back({ a_path, a_offset, std::move(a_code), std::move(a_message) });
    }

    bool IsPluginName(const std::string_view a_name)
    {
        if (a_name.size() <= 4 || a_name.size() > 260 || a_name.contains('/') || a_name.contains('\\') ||
            a_name.contains(':') || a_name.contains('|') ||
            !std::ranges::all_of(a_name, [](const unsigned char a_ch) { return a_ch >= 0x20 && a_ch != 0x7F; })) {
            return false;
        }
        return Util::EndsWithASCIIFolded(a_name, ".esm") ||
               Util::EndsWithASCIIFolded(a_name, ".esp") ||
               Util::EndsWithASCIIFolded(a_name, ".esl");
    }

    bool ParseLocalFormID(const std::string_view a_text, std::uint32_t& a_out)
    {
        if (a_text.empty() || a_text.size() > 8) {
            return false;
        }
        std::uint32_t value = 0;
        const auto [ptr, ec] = std::from_chars(a_text.data(), a_text.data() + a_text.size(), value, 16);
        if (ec != std::errc{} || ptr != a_text.data() + a_text.size() || value > 0x00FFFFFF) {
            return false;
        }
        a_out = value;
        return true;
    }

    std::optional<PresetSourceFormat> PresetFormatFromFilename(const std::string_view a_filename) noexcept
    {
        if (Util::EndsWithASCIIFolded(a_filename, ".npc")) {
            return PresetSourceFormat::kCkNpc;
        }
        if (Util::EndsWithASCIIFolded(a_filename, ".json")) {
            return PresetSourceFormat::kCharGenJson;
        }
        return std::nullopt;
    }

    std::optional<PresetSourceFormat> PresetFormatFromExtension(const std::filesystem::path& a_path)
    {
#ifdef _WIN32
        const auto& native = a_path.native();
        const auto dot = native.rfind(L'.');
        if (dot == std::wstring::npos) {
            return std::nullopt;
        }
        const auto* ext = native.c_str() + dot;
        if (::_wcsicmp(ext, L".npc") == 0) {
            return PresetSourceFormat::kCkNpc;
        }
        if (::_wcsicmp(ext, L".json") == 0) {
            return PresetSourceFormat::kCharGenJson;
        }
        return std::nullopt;
#else
        return PresetFormatFromFilename(a_path.filename().string());
#endif
    }

    bool IsReferenceFilename(const std::string_view a_filename) noexcept
    {
        return Util::EndsWithASCIIFolded(a_filename, ".ref");
    }

    bool IsReferenceExtension(const std::filesystem::path& a_path)
    {
#ifdef _WIN32
        const auto& native = a_path.native();
        const auto dot = native.rfind(L'.');
        if (dot == std::wstring::npos) {
            return false;
        }
        return ::_wcsicmp(native.c_str() + dot, L".ref") == 0;
#else
        return IsReferenceFilename(a_path.filename().string());
#endif
    }

    bool ParsePresetReferencePath(const std::string_view a_raw, std::filesystem::path& a_outRelativePath, std::string& a_outNormalized, std::string& a_error)
    {
        std::string_view text = a_raw;
        if (text.size() >= 3 &&
            static_cast<unsigned char>(text[0]) == 0xEF &&
            static_cast<unsigned char>(text[1]) == 0xBB &&
            static_cast<unsigned char>(text[2]) == 0xBF) {
            text.remove_prefix(3);
        }

        const auto isTrimSpace = [](const char a_ch) noexcept {
            return a_ch == ' ' || a_ch == '\t' || a_ch == '\r' || a_ch == '\n';
        };
        while (!text.empty() && isTrimSpace(text.front())) {
            text.remove_prefix(1);
        }
        while (!text.empty() && isTrimSpace(text.back())) {
            text.remove_suffix(1);
        }

        if (text.empty()) {
            a_error = "preset reference file is empty";
            return false;
        }
        if (text.front() == '/' || text.front() == '\\') {
            a_error = "preset reference must be a relative path under SFSE/Plugins/Chargen/Presets/";
            return false;
        }
        for (const unsigned char ch : text) {
            if (ch < 0x20 || ch == 0x7F) {
                a_error = "preset reference must be a single line without control characters";
                return false;
            }
            if (ch == ':' || ch == '<' || ch == '>' || ch == '"' || ch == '|' || ch == '?' || ch == '*') {
                a_error = "preset reference contains an invalid path character";
                return false;
            }
        }

        std::filesystem::path relPath;
        std::string normalized;
        normalized.reserve(text.size());
        std::string_view lastSegment;

        std::size_t pos = 0;
        while (pos <= text.size()) {
            const auto sep = text.find_first_of("/\\", pos);
            const auto seg = sep == std::string_view::npos ? text.substr(pos) : text.substr(pos, sep - pos);
            if (seg.empty()) {
                a_error = "preset reference contains an empty path segment";
                return false;
            }
            if (seg == "." || seg == "..") {
                a_error = "preset reference cannot contain '.' or '..' segments";
                return false;
            }
            if (seg.back() == ' ' || seg.back() == '.') {
                a_error = "preset reference path segment cannot end with a space or dot";
                return false;
            }

            if (!normalized.empty()) {
                normalized.push_back('/');
            }
            normalized.append(seg);
            relPath /= std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t*>(seg.data()), seg.size()));
            lastSegment = seg;

            if (sep == std::string_view::npos) {
                break;
            }
            pos = sep + 1;
        }

        if (!PresetFormatFromFilename(lastSegment)) {
            a_error = "referenced preset path must end with .json or .npc";
            return false;
        }

        a_outRelativePath = std::move(relPath);
        a_outNormalized = std::move(normalized);
        return true;
    }

    bool ValidatePresetFile(const std::filesystem::path& a_packPath, const std::filesystem::path& a_candidatePath, std::filesystem::path& a_out, std::string& a_error)
    {
        if (!PresetFormatFromExtension(a_candidatePath)) {
            a_error = "preset path must use the .npc or .json extension";
            return false;
        }

        std::error_code ec;
        const auto absoluteRoot = std::filesystem::absolute(a_packPath, ec);
        if (ec) {
            a_error = "could not resolve pack directory: " + ec.message();
            return false;
        }
        const auto canonicalRoot = std::filesystem::weakly_canonical(absoluteRoot, ec);
        if (ec) {
            a_error = "could not canonicalize pack directory: " + ec.message();
            return false;
        }
        const auto absoluteCandidate = std::filesystem::absolute(a_candidatePath, ec);
        if (ec) {
            a_error = "could not resolve preset path: " + ec.message();
            return false;
        }
        const auto canonicalCandidate = std::filesystem::weakly_canonical(absoluteCandidate, ec);
        if (ec || !IsWithin(canonicalRoot, canonicalCandidate)) {
            a_error = "preset path resolves outside the pack directory";
            return false;
        }
        const auto size = std::filesystem::file_size(canonicalCandidate, ec);
        if (ec) {
            a_error = "could not determine preset size: " + ec.message();
            return false;
        }
        if (size == 0 || size > kMaxPresetBytes) {
            a_error = "preset file size is outside the accepted range";
            return false;
        }
        a_out = canonicalCandidate;
        return true;
    }

    bool ValidateReferenceFile(const std::filesystem::path& a_packPath, const std::filesystem::path& a_candidatePath, std::filesystem::path& a_out, std::string& a_error)
    {
        if (!IsReferenceExtension(a_candidatePath)) {
            a_error = "reference path must use the .ref extension";
            return false;
        }

        std::error_code ec;
        const auto absoluteRoot = std::filesystem::absolute(a_packPath, ec);
        if (ec) {
            a_error = "could not resolve pack directory: " + ec.message();
            return false;
        }
        const auto canonicalRoot = std::filesystem::weakly_canonical(absoluteRoot, ec);
        if (ec) {
            a_error = "could not canonicalize pack directory: " + ec.message();
            return false;
        }
        const auto absoluteCandidate = std::filesystem::absolute(a_candidatePath, ec);
        if (ec) {
            a_error = "could not resolve reference path: " + ec.message();
            return false;
        }
        const auto canonicalCandidate = std::filesystem::weakly_canonical(absoluteCandidate, ec);
        if (ec || !IsWithin(canonicalRoot, canonicalCandidate)) {
            a_error = "reference path resolves outside the pack directory";
            return false;
        }
        const auto size = std::filesystem::file_size(canonicalCandidate, ec);
        if (ec) {
            a_error = "could not determine reference size: " + ec.message();
            return false;
        }
        if (size == 0 || size > kMaxReferenceBytes) {
            a_error = "reference file size is outside the accepted range";
            return false;
        }
        a_out = canonicalCandidate;
        return true;
    }

    bool ValidateReferencedPresetFile(const std::filesystem::path& a_presetsCanonicalRoot, const std::filesystem::path& a_relativePresetPath, std::filesystem::path& a_out, std::string& a_code, std::string& a_error)
    {
        std::error_code ec;
        const auto absoluteCandidate = std::filesystem::absolute(a_presetsCanonicalRoot / a_relativePresetPath, ec);
        if (ec) {
            a_code = "invalid_reference";
            a_error = "could not resolve referenced preset path: " + ec.message();
            return false;
        }
        const auto canonicalCandidate = std::filesystem::weakly_canonical(absoluteCandidate, ec);
        if (ec || !IsWithin(a_presetsCanonicalRoot, canonicalCandidate)) {
            a_code = "invalid_reference";
            a_error = "referenced preset resolves outside SFSE/Plugins/Chargen/Presets/";
            return false;
        }
        const auto status = std::filesystem::status(canonicalCandidate, ec);
        if (ec || !std::filesystem::exists(status)) {
            a_code = "referenced_preset_missing";
            a_error = "referenced preset was not found under SFSE/Plugins/Chargen/Presets/";
            return false;
        }
        if (!std::filesystem::is_regular_file(status)) {
            a_code = "invalid_reference";
            a_error = "referenced preset is not a regular file";
            return false;
        }
        if (!PresetFormatFromExtension(canonicalCandidate)) {
            a_code = "invalid_reference";
            a_error = "referenced preset target must use the .npc or .json extension";
            return false;
        }
        const auto size = std::filesystem::file_size(canonicalCandidate, ec);
        if (ec) {
            a_code = "invalid_preset";
            a_error = "could not determine referenced preset size: " + ec.message();
            return false;
        }
        if (size == 0 || size > kMaxPresetBytes) {
            a_code = "invalid_preset";
            a_error = "referenced preset file size is outside the accepted range";
            return false;
        }
        a_out = canonicalCandidate;
        return true;
    }
}
