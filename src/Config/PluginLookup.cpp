#include "PluginLookup.h"

#include "Util/String.h"

namespace Config
{
    PluginLookupCache::PluginLookupCache(const RE::TESDataHandler* a_handler)
    {
        if (!a_handler) {
            return;
        }
        const auto& collection = a_handler->compiledFileCollection;
        m_plugins.reserve(collection.files.size() + collection.mediumFiles.size() + collection.smallFiles.size());

        const auto indexTier = [&](const auto& a_files, const PluginTier a_tier) {
            std::uint32_t tierIndex = 0;
            for (const auto* file : a_files) {
                if (file) {
                    const std::string_view name{ Util::SafeText(file->fileName) };
                    if (!name.empty()) {
                        m_plugins.try_emplace(
                            std::string{ name },
                            LoadedPlugin{
                                .tier = a_tier,
                                .index = a_tier == PluginTier::kFull ? file->compileIndex : tierIndex });
                    }
                }
                ++tierIndex;
            }
        };

        indexTier(collection.files, PluginTier::kFull);
        indexTier(collection.mediumFiles, PluginTier::kMedium);
        indexTier(collection.smallFiles, PluginTier::kSmall);
    }

    std::optional<LoadedPlugin> PluginLookupCache::Find(const std::string_view a_pluginName) const noexcept
    {
        const auto it = m_plugins.find(a_pluginName);
        if (it == m_plugins.end()) {
            return std::nullopt;
        }
        return it->second;
    }

    std::optional<LoadedPlugin> FindLoadedPlugin(const RE::TESDataHandler* a_handler, const std::string_view a_pluginName)
    {
        if (!a_handler) {
            return std::nullopt;
        }

        const auto find = [&](const auto& a_files, const PluginTier a_tier) -> std::optional<LoadedPlugin> {
            std::uint32_t tierIndex = 0;
            for (const auto* file : a_files) {
                if (file && Util::EqualsASCIIFolded(Util::SafeText(file->fileName), a_pluginName)) {
                    return LoadedPlugin{
                        .tier = a_tier,
                        .index = a_tier == PluginTier::kFull ? file->compileIndex : tierIndex };
                }
                ++tierIndex;
            }
            return std::nullopt;
        };

        if (auto plugin = find(a_handler->compiledFileCollection.files, PluginTier::kFull)) {
            return plugin;
        }
        if (auto plugin = find(a_handler->compiledFileCollection.mediumFiles, PluginTier::kMedium)) {
            return plugin;
        }
        return find(a_handler->compiledFileCollection.smallFiles, PluginTier::kSmall);
    }
}
