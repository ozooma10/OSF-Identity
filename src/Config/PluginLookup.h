#pragma once

#include "RuntimeFormID.h"
#include "Util/String.h"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace Config
{
    struct LoadedPlugin
    {
        PluginTier tier;
        std::uint32_t index;
    };

    struct FoldedASCIIHash
    {
        using is_transparent = void;

        [[nodiscard]] std::size_t operator()(const std::string_view a_text) const noexcept
        {
            std::size_t hash = 14695981039346656037ull;
            for (const char ch : a_text) {
                hash ^= static_cast<unsigned char>(Util::ToLowerASCII(ch));
                hash *= 1099511628211ull;
            }
            return hash;
        }
    };

    struct FoldedASCIIEqual
    {
        using is_transparent = void;

        [[nodiscard]] bool operator()(const std::string_view a_left, const std::string_view a_right) const noexcept
        {
            return Util::EqualsASCIIFolded(a_left, a_right);
        }
    };

    class PluginLookupCache
    {
    public:
        explicit PluginLookupCache(const RE::TESDataHandler* a_handler);

        [[nodiscard]] std::optional<LoadedPlugin> Find(std::string_view a_pluginName) const noexcept;
        [[nodiscard]] std::string_view CanonicalName(std::string_view a_pluginName) const noexcept
        {
            const auto it = m_plugins.find(a_pluginName);
            return it != m_plugins.end() ? std::string_view{ it->first } : a_pluginName;
        }

    private:
        std::unordered_map<std::string, LoadedPlugin, FoldedASCIIHash, FoldedASCIIEqual> m_plugins;
    };

    [[nodiscard]] std::optional<LoadedPlugin> FindLoadedPlugin(const RE::TESDataHandler* a_handler, std::string_view a_pluginName);
}
