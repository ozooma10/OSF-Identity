#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

// Filesystem pack contract: discover <Pack>/<OwningPlugin>/<LocalFormID>.npc, .json, or .ref assignments.
namespace Config
{
    struct Target
    {
        std::string plugin;
        std::uint32_t localFormID;
    };

    struct Assignment
    {
        Target target;
        std::filesystem::path presetPath;
        std::filesystem::path sourcePath{};
        std::string referencedPreset{};
    };

    struct Pack
    {
        std::string id;
        std::filesystem::path rootPath;
        std::vector<Assignment> assignments;
    };

    struct ConfigIssue
    {
        std::filesystem::path path;
        std::size_t offset{ 0 };
        std::string code;
        std::string message;
    };

    struct DiscoveryResult
    {
        std::vector<Pack> packs;
        std::vector<ConfigIssue> issues;
    };

    [[nodiscard]] DiscoveryResult DiscoverPacks(
        const std::filesystem::path& a_packsRoot,
        const std::filesystem::path& a_chargenPresetsRoot = {});
}
