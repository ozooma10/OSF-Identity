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

    inline constexpr std::string_view kStudioPackID = "CharUI Studio";

    [[nodiscard]] DiscoveryResult DiscoverPacks(
        const std::filesystem::path& a_packsRoot,
        const std::filesystem::path& a_chargenPresetsRoot = {});

    // Scans the optional user-writable CharUI Studio directory as a single built-in pack
    // (kStudioPackID). A missing or empty directory is normal and produces no issues.
    [[nodiscard]] DiscoveryResult DiscoverStudioPack(
        const std::filesystem::path& studioRoot,
        const std::filesystem::path& chargenPresetsRoot = {});
}
