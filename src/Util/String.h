#pragma once

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>

namespace Util
{
    [[nodiscard]] constexpr char ToLowerASCII(const char a_ch) noexcept
    {
        return (a_ch >= 'A' && a_ch <= 'Z') ? static_cast<char>(a_ch - 'A' + 'a') : a_ch;
    }

    [[nodiscard]] inline int CompareASCIIFolded(const std::string_view a_left, const std::string_view a_right) noexcept
    {
        const auto count = std::min(a_left.size(), a_right.size());
        for (std::size_t i = 0; i < count; ++i) {
            const auto left = static_cast<unsigned char>(ToLowerASCII(a_left[i]));
            const auto right = static_cast<unsigned char>(ToLowerASCII(a_right[i]));
            if (left != right) {
                return left < right ? -1 : 1;
            }
        }
        if (a_left.size() != a_right.size()) {
            return a_left.size() < a_right.size() ? -1 : 1;
        }
        return 0;
    }

    [[nodiscard]] inline bool EqualsASCIIFolded(const std::string_view a_left, const std::string_view a_right) noexcept
    {
        if (a_left.size() != a_right.size()) {
            return false;
        }
        for (std::size_t i = 0; i < a_left.size(); ++i) {
            if (ToLowerASCII(a_left[i]) != ToLowerASCII(a_right[i])) {
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] inline bool EndsWithASCIIFolded(const std::string_view a_text, const std::string_view a_suffix) noexcept
    {
        return a_text.size() >= a_suffix.size() &&
               EqualsASCIIFolded(a_text.substr(a_text.size() - a_suffix.size()), a_suffix);
    }

    inline std::string FoldASCII(const std::string_view a_text)
    {
        std::string folded{ a_text };
        for (char& ch : folded) {
            ch = ToLowerASCII(ch);
        }
        return folded;
    }

    inline const char* SafeText(const char* a_text)
    {
        return a_text ? a_text : "";
    }
}
