#include "Config.h"
#include "ConfigDetail.h"
#include "Util/String.h"

#include <algorithm>
#include <cstdint>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Config
{
    namespace
    {
        struct DirEntry
        {
            std::filesystem::path path;
            std::string name;
            bool isSymlink{ false };
        };

        struct FileEntry
        {
            std::filesystem::path path;
            std::string name;
            std::uintmax_t size{ 0 };
            bool isSymlink{ false };
        };

        bool NameLess(const std::string_view a_left, const std::string_view a_right) noexcept
        {
            if (const int cmp = Util::CompareASCIIFolded(a_left, a_right); cmp != 0) {
                return cmp < 0;
            }
            return a_left < a_right;
        }

        std::string_view StemOf(const std::string_view a_filename) noexcept
        {
            const auto dot = a_filename.rfind('.');
            return dot == std::string_view::npos || dot == 0 ? a_filename : a_filename.substr(0, dot);
        }

        bool IsRootPresetCandidate(const std::string_view a_filename) noexcept
        {
            const auto sourceFormat = Detail::PresetFormatFromFilename(a_filename);
            if (sourceFormat == PresetSourceFormat::kCkNpc) {
                return true;
            }
            std::uint32_t ignored = 0;
            return sourceFormat == PresetSourceFormat::kCharGenJson && Detail::ParseLocalFormID(StemOf(a_filename), ignored);
        }

        DiscoveryResult ScanPackDirectory(const DirEntry& a_packEntry, const std::filesystem::path& a_absPackRoot, const bool a_rootHasSymlink)
        {
            DiscoveryResult result;
            Pack pack{
                .id = a_packEntry.name,
                .rootPath = a_packEntry.path,
                .assignments = {}
            };

            std::vector<DirEntry> pluginDirectories;
            std::error_code ec;
            std::filesystem::directory_iterator rootIt{ a_packEntry.path, std::filesystem::directory_options::skip_permission_denied, ec };
            const std::filesystem::directory_iterator end;
            for (; !ec && rootIt != end; rootIt.increment(ec)) {
                const bool isLink = rootIt->is_symlink(ec);
                if (ec) {
                    break;
                }
                if (rootIt->is_directory(ec) && !ec) {
                    auto path = rootIt->path();
                    auto name = path.filename().string();
                    pluginDirectories.push_back({ std::move(path), std::move(name), isLink });
                } else if (!ec && rootIt->is_regular_file(ec) && !ec) {
                    const auto filename = rootIt->path().filename().string();
                    if (IsRootPresetCandidate(filename)) {
                        Detail::AddIssue(result, rootIt->path(), 0, "invalid_convention_layout", "preset files must be inside <OwningPlugin>/");
                    }
                } else if (!ec) {
                    Detail::AddIssue(result, rootIt->path(), 0, "invalid_convention_layout", "unsupported entry at the pack root");
                }
            }
            if (ec) {
                Detail::AddIssue(result, a_packEntry.path, 0, "pack_scan_failed", ec.message());
                return result;
            }
            std::ranges::sort(pluginDirectories, [](const DirEntry& a_left, const DirEntry& a_right) {
                return NameLess(a_left.name, a_right.name);
            });

            struct Candidate
            {
                Assignment assignment;
                std::filesystem::path sourcePath;
                std::uint64_t targetKey{ 0 };
            };
            std::vector<Candidate> candidates;
            std::unordered_map<std::uint64_t, std::size_t> targetCounts;

            std::uint32_t pluginGroupID = 0;
            std::string_view previousPluginName;

            for (const auto& pluginDir : pluginDirectories) {
                if (!Detail::IsPluginName(pluginDir.name)) {
                    Detail::AddIssue(result, pluginDir.path, 0, "invalid_convention_plugin", "preset directory name must be an ESM, ESP, or ESL plugin filename");
                    continue;
                }

                if (previousPluginName.empty() || !Util::EqualsASCIIFolded(previousPluginName, pluginDir.name)) {
                    ++pluginGroupID;
                    previousPluginName = pluginDir.name;
                }

                const bool dirNeedsCanonical = a_rootHasSymlink || a_packEntry.isSymlink || pluginDir.isSymlink;
                const auto absPluginDir = a_absPackRoot / pluginDir.path.filename();

                std::vector<FileEntry> files;
                std::filesystem::directory_iterator pluginIt{ pluginDir.path, std::filesystem::directory_options::skip_permission_denied, ec };
                for (; !ec && pluginIt != end; pluginIt.increment(ec)) {
                    const bool isLink = pluginIt->is_symlink(ec);
                    if (ec) {
                        break;
                    }
                    if (pluginIt->is_regular_file(ec) && !ec) {
                        std::uintmax_t size = 0;
                        if (!dirNeedsCanonical && !isLink) {
                            size = pluginIt->file_size(ec);
                            if (ec) {
                                ec.clear();
                                size = 0;
                            }
                        }
                        auto path = pluginIt->path();
                        auto name = path.filename().string();
                        files.push_back({ std::move(path), std::move(name), size, isLink });
                    } else if (!ec && pluginIt->is_directory(ec) && !ec) {
                        Detail::AddIssue(result, pluginIt->path(), 0, "invalid_convention_layout", "nested preset directories are not supported");
                    } else if (!ec) {
                        Detail::AddIssue(result, pluginIt->path(), 0, "invalid_convention_layout", "unsupported entry inside an owning-plugin directory");
                    }
                }
                if (ec) {
                    Detail::AddIssue(result, pluginDir.path, 0, "preset_scan_failed", ec.message());
                    ec.clear();
                    continue;
                }
                std::ranges::sort(files, [](const FileEntry& a_left, const FileEntry& a_right) {
                    return NameLess(a_left.name, a_right.name);
                });

                for (std::size_t i = 0; i < files.size(); ++i) {
                    const auto& file = files[i];
                    if (!Detail::PresetFormatFromFilename(file.name)) {
                        continue;
                    }
                    const bool duplicateFilename =
                        (i > 0 && Util::EqualsASCIIFolded(files[i - 1].name, file.name)) ||
                        (i + 1 < files.size() && Util::EqualsASCIIFolded(files[i + 1].name, file.name));
                    if (duplicateFilename) {
                        Detail::AddIssue(result, file.path, 0, "duplicate_convention_filename", "case-insensitive duplicate filename is not supported");
                        continue;
                    }

                    std::uint32_t localFormID = 0;
                    if (!Detail::ParseLocalFormID(StemOf(file.name), localFormID)) {
                        Detail::AddIssue(result, file.path, 0, "invalid_convention_form_id", "preset filename must be a 1-8 digit plugin-local hexadecimal FormID no greater than 00FFFFFF and without a 0x prefix");
                        continue;
                    }

                    Assignment assignment;
                    assignment.target = Target{ pluginDir.name, localFormID };

                    if (dirNeedsCanonical || file.isSymlink) {
                        std::string presetError;
                        if (!Detail::ValidatePresetFile(pack.rootPath, file.path, assignment.presetPath, presetError)) {
                            Detail::AddIssue(result, file.path, 0, "invalid_preset", presetError);
                            continue;
                        }
                    } else {
                        if (file.size == 0 || file.size > kMaxPresetBytes) {
                            Detail::AddIssue(result, file.path, 0, "invalid_preset", "preset file size is outside the accepted range");
                            continue;
                        }
                        assignment.presetPath = absPluginDir / file.path.filename();
                    }

                    const auto key = (static_cast<std::uint64_t>(pluginGroupID) << 32) | localFormID;
                    ++targetCounts[key];
                    candidates.push_back({ std::move(assignment), file.path, key });
                }
            }

            pack.assignments.reserve(candidates.size());
            for (auto& candidate : candidates) {
                if (targetCounts[candidate.targetKey] != 1) {
                    Detail::AddIssue(result, candidate.sourcePath, 0, "duplicate_target", "pack contains more than one preset for the same canonical target");
                    continue;
                }
                pack.assignments.push_back(std::move(candidate.assignment));
            }

            result.packs.push_back(std::move(pack));
            return result;
        }
    }

    DiscoveryResult DiscoverPacks(const std::filesystem::path& a_packsRoot)
    {
        DiscoveryResult result;
        std::error_code ec;
        if (!std::filesystem::is_directory(a_packsRoot, ec) || ec) {
            result.issues.push_back({ a_packsRoot, 0, "package_root_missing", "packs root is missing or is not a directory" });
            return result;
        }

        const bool rootIsSymlink = std::filesystem::is_symlink(a_packsRoot, ec);
        ec.clear();
        const auto absPacksRoot = a_packsRoot.is_absolute() ? a_packsRoot : std::filesystem::absolute(a_packsRoot, ec);
        if (ec) {
            result.issues.push_back({ a_packsRoot, 0, "package_scan_failed", ec.message() });
            return result;
        }

        std::vector<DirEntry> packDirectories;
        std::filesystem::directory_iterator it{ a_packsRoot, std::filesystem::directory_options::skip_permission_denied, ec };
        const std::filesystem::directory_iterator end;
        for (; !ec && it != end; it.increment(ec)) {
            const bool isLink = it->is_symlink(ec);
            if (ec) {
                break;
            }
            if (it->is_directory(ec) && !ec) {
                auto path = it->path();
                auto name = path.filename().string();
                packDirectories.push_back({ std::move(path), std::move(name), isLink });
            } else if (!ec) {
                result.issues.push_back({ it->path(), 0, "stray_package_root_file", "files directly under the packs root are ignored; every pack must be its own folder" });
            }
        }
        if (ec) {
            result.issues.push_back({ a_packsRoot, 0, "package_scan_failed", ec.message() });
            return result;
        }

        std::ranges::sort(packDirectories, [](const DirEntry& a_left, const DirEntry& a_right) {
            return NameLess(a_left.name, a_right.name);
        });

        result.packs.reserve(packDirectories.size());
        for (const auto& packDirectory : packDirectories) {
            auto scanned = ScanPackDirectory(packDirectory, absPacksRoot / packDirectory.path.filename(), rootIsSymlink);
            result.issues.insert(result.issues.end(), std::make_move_iterator(scanned.issues.begin()), std::make_move_iterator(scanned.issues.end()));
            result.packs.insert(result.packs.end(), std::make_move_iterator(scanned.packs.begin()), std::make_move_iterator(scanned.packs.end()));
        }

        return result;
    }
}
