#include "ManagerConfig.h"

#include "ConfigDetail.h"
#include "Util/String.h"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <chrono>
#include <expected>
#include <format>
#include <fstream>
#include <system_error>
#include <thread>
#include <utility>

#ifdef _WIN32
#include <Windows.h>
#endif

namespace Config::ManagerSchema
{
    struct SchemaVersionProbe
    {
        std::int64_t schemaVersion{ kManagerConfigSchemaVersion };
    };

    struct SerializedNpcOverride
    {
        std::string_view mode;
        std::optional<std::string_view> pack;
    };

    struct SerializedManagerConfig
    {
        std::int64_t schemaVersion{ kManagerConfigSchemaVersion };
        std::span<const std::string> packOrder;
        std::span<const std::string> disabledPacks;
        std::map<std::string_view, SerializedNpcOverride> npcOverrides;
    };
}

namespace Config
{
    using ManagerSchema::SchemaVersionProbe;
    using ManagerSchema::SerializedManagerConfig;
    using ManagerSchema::SerializedNpcOverride;

    namespace
    {
        constexpr std::uintmax_t kMaxManagerConfigBytes = 4 * 1024 * 1024; // 4 MiB

        bool AlphabeticalPackLess(std::string_view left, std::string_view right) noexcept
        {
            if (const int cmp = Util::CompareASCIIFolded(left, right); cmp != 0) {
                return cmp < 0;
            }
            return left < right;
        }

        void DeduplicateStrings(std::vector<std::string>& items)
        {
            std::vector<std::string> unique;
            unique.reserve(items.size());
            for (auto& item : items) {
                if (item.empty()) {
                    continue;
                }
                const bool seen = std::ranges::any_of(unique, [&](const std::string& existing) {
                    return Util::EqualsASCIIFolded(existing, item);
                });
                if (!seen) {
                    unique.push_back(std::move(item));
                }
            }
            items = std::move(unique);
        }

        constexpr glz::opts_validate kProbeOpts{ { .null_terminated = false, .error_on_unknown_keys = false } };
        constexpr glz::opts kReadOpts{ .null_terminated = false };
        constexpr glz::opts kWriteOpts{ .prettify = true };

        std::atomic<std::uint64_t> g_tempCounter{ 0 };

        std::filesystem::path MakeTempPath(const std::filesystem::path& target)
        {
            const auto seq = g_tempCounter.fetch_add(1, std::memory_order_relaxed) + 1;
#ifdef _WIN32
            const auto pid = static_cast<std::uint64_t>(::GetCurrentProcessId());
#else
            const auto pid = 0ULL;
#endif
            auto tmp = target;
            tmp += std::format(".tmp.{}.{}", pid, seq);
            return tmp;
        }

        bool ReplaceFileAtomic(const std::filesystem::path& temp, const std::filesystem::path& target, std::string& error)
        {
#ifdef _WIN32
            constexpr int kMaxAttempts = 6;
            DWORD lastErr = 0;
            for (int attempt = 0; attempt < kMaxAttempts; ++attempt) {
                if (::MoveFileExW(
                        temp.c_str(),
                        target.c_str(),
                        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                    return true;
                }
                lastErr = ::GetLastError();
                if (lastErr != ERROR_SHARING_VIOLATION &&
                    lastErr != ERROR_LOCK_VIOLATION &&
                    lastErr != ERROR_ACCESS_DENIED) {
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(15 * (attempt + 1)));
            }
            error = std::format("atomic replace failed (Win32 error {})", lastErr);
            return false;
#else
            std::error_code ec;
            std::filesystem::rename(temp, target, ec);
            if (ec) {
                error = ec.message();
                return false;
            }
            return true;
#endif
        }
    }

    std::string CanonicalTargetKey(const std::string_view plugin, const std::uint32_t localFormID)
    {
        return std::format("{}:{:08X}", plugin, localFormID & 0x00FFFFFFu);
    }

    std::string CanonicalTargetKey(const Target& target)
    {
        return CanonicalTargetKey(target.plugin, target.localFormID);
    }

    bool ParseCanonicalTargetKey(const std::string_view key, Target& out)
    {
        const auto colon = key.rfind(':');
        if (colon == std::string_view::npos || colon == 0 || colon + 1 >= key.size()) {
            return false;
        }
        const auto plugin = key.substr(0, colon);
        const auto formText = key.substr(colon + 1);
        if (!Detail::IsPluginName(plugin)) {
            return false;
        }
        std::uint32_t localID = 0;
        if (!Detail::ParseLocalFormID(formText, localID)) {
            return false;
        }
        out.plugin = std::string(plugin);
        out.localFormID = localID;
        return true;
    }

    bool ManagerConfig::IsPackDisabled(const std::string_view packID) const noexcept
    {
        return std::ranges::any_of(disabledPacks, [&](const std::string& entry) {
            return Util::EqualsASCIIFolded(entry, packID);
        });
    }

    void ManagerConfig::SetPackDisabled(const std::string_view packID, const bool disabled)
    {
        if (packID.empty()) {
            return;
        }
        std::erase_if(disabledPacks, [&](const std::string& entry) {
            return Util::EqualsASCIIFolded(entry, packID);
        });
        if (disabled) {
            disabledPacks.emplace_back(packID);
        }
    }

    std::optional<std::size_t> ManagerConfig::PackPriorityRank(const std::string_view packID) const noexcept
    {
        for (std::size_t i = 0; i < packOrder.size(); ++i) {
            if (Util::EqualsASCIIFolded(packOrder[i], packID)) {
                return i;
            }
        }
        return std::nullopt;
    }

    bool ManagerConfig::ComparePacks(const std::string_view left, const std::string_view right) const noexcept
    {
        const auto leftRank = PackPriorityRank(left);
        const auto rightRank = PackPriorityRank(right);
        const auto tierOf = [](const std::string_view packID, const std::optional<std::size_t> rank) noexcept -> int {
            if (!rank.has_value() && Util::EqualsASCIIFolded(packID, kStudioPackID)) {
                return 0; // Built-in CharUI Studio defaults above Nexus packs unless explicitly reordered.
            }
            return rank.has_value() ? 1 : 2;
        };
        const int leftTier = tierOf(left, leftRank);
        const int rightTier = tierOf(right, rightRank);
        if (leftTier != rightTier) {
            return leftTier < rightTier;
        }
        if (leftTier == 1 && *leftRank != *rightRank) {
            return *leftRank < *rightRank;
        }
        return AlphabeticalPackLess(left, right);
    }

    bool TargetKeyLess::operator()(const std::string_view left, const std::string_view right) const noexcept
    {
        return Util::CompareASCIIFolded(left, right) < 0;
    }

    NpcOverride ManagerConfig::GetNpcOverride(std::string_view key) const
    {
        if (npcOverrides.empty()) return {};

        // Catalog keys already end in a colon and eight hex digits.
        std::string normalized;
        if (key.size() < 9 || key[key.size() - 9] != ':') {
            Target target;
            if (!ParseCanonicalTargetKey(key, target)) return {};
            normalized = CanonicalTargetKey(target);
            key = normalized;
        }
        const auto it = npcOverrides.find(key);
        return it == npcOverrides.end() ? NpcOverride{} : it->second;
    }

    void ManagerConfig::SetNpcOverride(const std::string_view key, const NpcOverride& choice)
    {
        Target target;
        if (!ParseCanonicalTargetKey(key, target)) return;

        using enum NpcOverrideMode;
        if (choice.mode == kAuto || (choice.mode == kPack && choice.pack.empty())) {
            npcOverrides.erase(CanonicalTargetKey(target));
        } else {
            npcOverrides.insert_or_assign(CanonicalTargetKey(target), choice);
        }
    }

    bool ManagerConfig::MovePack(const std::span<const std::string> installedPacks, const std::string_view packID, const int delta)
    {
        if (delta == 0 || installedPacks.size() < 2) {
            return false;
        }

        std::vector<std::string> effective{ installedPacks.begin(), installedPacks.end() };
        DeduplicateStrings(effective);
        std::ranges::sort(effective, [&](const std::string& left, const std::string& right) {
            return ComparePacks(left, right);
        });

        const auto it = std::ranges::find_if(effective, [&](const std::string& item) {
            return Util::EqualsASCIIFolded(item, packID);
        });
        if (it == effective.end()) {
            return false;
        }

        const auto index = static_cast<std::ptrdiff_t>(std::distance(effective.begin(), it));
        const auto targetIndex = std::clamp<std::ptrdiff_t>(
            index + delta,
            0,
            static_cast<std::ptrdiff_t>(effective.size()) - 1);
        if (targetIndex == index) {
            return false;
        }

        std::string moved = std::move(effective[static_cast<std::size_t>(index)]);
        effective.erase(effective.begin() + index);
        effective.insert(effective.begin() + targetIndex, std::move(moved));

        // Preserve any previously known but currently uninstalled pack IDs at the end
        // so temporarily removing a mod does not erase its remembered preference.
        for (const auto& existing : packOrder) {
            const bool present = std::ranges::any_of(effective, [&](const std::string& item) {
                return Util::EqualsASCIIFolded(item, existing);
            });
            if (!present) {
                effective.push_back(existing);
            }
        }

        packOrder = std::move(effective);
        return true;
    }

    void ManagerConfig::ResetPackOrder()
    {
        packOrder.clear();
    }

    bool ManagerConfig::Empty() const noexcept
    {
        return packOrder.empty() && disabledPacks.empty() && npcOverrides.empty();
    }

    namespace
    {
        // Reading objects into maps or structs would lose repeated fields before we can reject them.
        using JsonField = std::pair<std::string, glz::raw_json_view>;
        using JsonFields = std::vector<JsonField>;

        std::optional<NpcOverride> ParseOverride(const std::string_view json)
        {
            using Field = std::pair<std::string, std::string>;
            std::vector<Field> fields;
            if (glz::read<kReadOpts>(fields, json)) return std::nullopt;

            const auto mode = std::ranges::find(fields, "mode", &Field::first);
            if (mode == fields.end()) return std::nullopt;
            if (fields.size() == 1 && Util::EqualsASCIIFolded(mode->second, "vanilla")) {
                return NpcOverride{ NpcOverrideMode::kVanilla };
            }
            const auto pack = std::ranges::find(fields, "pack", &Field::first);
            if (fields.size() == 2 && Util::EqualsASCIIFolded(mode->second, "pack") &&
                pack != fields.end() && !pack->second.empty()) {
                return NpcOverride{ NpcOverrideMode::kPack, std::move(pack->second) };
            }
            return std::nullopt;
        }

        void ReadOverrides(const std::string_view json, ManagerConfigLoadResult& result)
        {
            JsonFields overrides;
            if (glz::read<kReadOpts>(overrides, json)) {
                result.error = "Invalid npcOverrides in manager.json.";
                return;
            }
            auto& config = result.config;
            for (const auto& [key, value] : overrides) {
                Target target;
                if (!ParseCanonicalTargetKey(key, target)) {
                    result.error = "Invalid target key in npcOverrides.";
                    continue;
                }
                // Keep rejected keys until the end so a third alias cannot restore a conflict.
                const auto [it, inserted] = config.npcOverrides.try_emplace(CanonicalTargetKey(target));
                if (!inserted) {
                    it->second = {};
                    result.error = std::format("Duplicate override for {}.", it->first);
                    continue;
                }

                if (auto choice = ParseOverride(value.str)) {
                    it->second = std::move(*choice);
                } else {
                    result.error = std::format("Invalid mode or pack for {}.", it->first);
                }
            }
            if (!result.CanSave()) {
                std::erase_if(config.npcOverrides, [](const auto& item) { return item.second.mode == NpcOverrideMode::kAuto; });
            }
        }

        ManagerConfigLoadResult ParseManagerConfig(const std::string_view json)
        {
            // Validate the entire document before interpreting version-specific fields.
            SchemaVersionProbe probe{};
            if (const auto ec = glz::read<kProbeOpts>(probe, json)) {
                return { .error = std::format("Invalid manager.json at byte {}.", ec.count) };
            }
            if (probe.schemaVersion != kManagerConfigSchemaVersion) {
                return { .unsupportedVersion = true, .error = std::format("Unsupported manager.json schemaVersion {}.", probe.schemaVersion) };
            }

            JsonFields fields;
            if (const auto ec = glz::read<kReadOpts>(fields, json)) {
                return { .error = std::format("Invalid manager.json field at byte {}.", ec.count) };
            }

            ManagerConfigLoadResult result;
            std::size_t recognized = 0;
            for (const std::string_view key : { "schemaVersion", "packOrder", "disabledPacks", "npcOverrides" }) {
                const auto count = std::ranges::count(fields, key, &JsonField::first);
                if (count == 0) continue;
                recognized += count;
                if (count > 1) {
                    result.error = std::format("Duplicate {} in manager.json.", key);
                    if (key == "schemaVersion") return result;
                    continue;
                }
                if (key == "schemaVersion") continue;

                const auto value = std::ranges::find(fields, key, &JsonField::first)->second.str;
                if (key == "npcOverrides") {
                    ReadOverrides(value, result);
                    continue;
                }
                auto& packs = key == "packOrder" ? result.config.packOrder : result.config.disabledPacks;
                if (glz::read<kReadOpts>(packs, value) || std::ranges::contains(packs, "")) {
                    packs.clear();
                    result.error = std::format("Invalid {} in manager.json.", key);
                    continue;
                }
                DeduplicateStrings(packs);
            }
            if (recognized != fields.size() && result.CanSave()) {
                result.error = "Unknown field in manager.json.";
            }
            return result;
        }

        std::expected<std::string, std::string> SerializeManagerConfig(const ManagerConfig& config)
        {
            SerializedManagerConfig raw{ .packOrder = config.packOrder, .disabledPacks = config.disabledPacks };
            for (const auto& [key, entry] : config.npcOverrides) {
                if (entry.mode == NpcOverrideMode::kVanilla) {
                    raw.npcOverrides.emplace(key, SerializedNpcOverride{ "vanilla", std::nullopt });
                } else if (entry.mode == NpcOverrideMode::kPack && !entry.pack.empty()) {
                    raw.npcOverrides.emplace(key, SerializedNpcOverride{ "pack", entry.pack });
                }
            }

            std::string json;
            if (glz::write<kWriteOpts>(raw, json)) {
                return std::unexpected("Could not serialize manager.json.");
            }
            json.push_back('\n');
            if (json.size() > kMaxManagerConfigBytes) {
                return std::unexpected("Settings exceed 4 MiB. Reduce the number of saved choices.");
            }
            return json;
        }
    }

    ManagerConfigLoadResult LoadManagerConfig(const std::filesystem::path& path)
    {
        if (path.empty()) {
            return { .error = "Manager config path is unavailable." };
        }

        std::error_code ec;
        const auto status = std::filesystem::symlink_status(path, ec);
        if (status.type() == std::filesystem::file_type::not_found) {
            return {};
        }
        if (ec || !std::filesystem::is_regular_file(status)) {
            return { .error = ec ? "Cannot inspect manager.json. " + ec.message() : "Expected a regular manager.json file." };
        }

        std::ifstream stream{ path, std::ios::binary | std::ios::ate };
        if (!stream) {
            return { .error = "Cannot open manager.json." };
        }
        const std::streamoff size = stream.tellg();
        if (size < 0 || !stream.seekg(0)) {
            return { .error = "Cannot read manager.json." };
        }
        if (static_cast<std::uintmax_t>(size) > kMaxManagerConfigBytes) {
            return { .error = "manager.json exceeds 4 MiB." };
        }

        std::string text(static_cast<std::size_t>(size), '\0');
        if (!stream.read(text.data(), size) || stream.peek() != std::char_traits<char>::eof() || stream.bad()) {
            return { .error = "Incomplete read of manager.json." };
        }

        std::string_view json = text;
        if (json.starts_with("\xEF\xBB\xBF")) json.remove_prefix(3);
        return ParseManagerConfig(json);
    }

    bool SaveManagerConfigAtomic(
        const std::filesystem::path& path,
        const ManagerConfig& config,
        std::string& error)
    {
        error.clear();
        if (path.empty()) {
            error = "manager config path is empty";
            return false;
        }

        std::error_code ec;
        const auto json = SerializeManagerConfig(config);
        if (!json) {
            error = json.error();
            return false;
        }
        if (path.has_parent_path()) {
            std::filesystem::create_directories(path.parent_path(), ec);
            if (ec) {
                error = ec.message();
                return false;
            }
        }

        const auto tempPath = MakeTempPath(path);
        {
            std::ofstream stream{ tempPath, std::ios::binary | std::ios::trunc };
            if (!stream.is_open()) {
                error = "could not open temporary manager config file";
                return false;
            }
            stream.write(json->data(), static_cast<std::streamsize>(json->size()));
            stream.close();
            if (!stream) {
                std::filesystem::remove(tempPath, ec);
                error = "could not write temporary manager config file";
                return false;
            }
        }

        if (!ReplaceFileAtomic(tempPath, path, error)) {
            std::filesystem::remove(tempPath, ec);
            return false;
        }
        return true;
    }

    void AsyncManagerConfigWriter::Flush()
    {
        std::unique_lock lock{ m_mutex };
        m_cv.wait(lock, [this] { return !m_pending.has_value() && !m_writing; });
    }

    std::string AsyncManagerConfigWriter::LastError() const
    {
        const std::scoped_lock lock{ m_mutex };
        return m_lastError;
    }

    void AsyncManagerConfigWriter::SetErrorLocked(std::string error)
    {
        if (error == m_lastError) return;
        m_lastError = std::move(error);
        ++m_errorRevision;
    }

#ifdef _WIN32
    AsyncManagerConfigWriter::AsyncManagerConfigWriter(std::filesystem::path path)
        : m_path(std::move(path))
    {
        if (!m_path.empty()) {
            m_work = ::CreateThreadpoolWork(
                [](PTP_CALLBACK_INSTANCE, PVOID context, PTP_WORK) noexcept {
                    static_cast<AsyncManagerConfigWriter*>(context)->DrainWork();
                },
                this,
                nullptr);
            if (!m_work) {
                SetErrorLocked(std::format("could not create threadpool work item (Win32 error {})", ::GetLastError()));
            }
        }
    }

    AsyncManagerConfigWriter::~AsyncManagerConfigWriter()
    {
        PTP_WORK work = nullptr;
        {
            const std::scoped_lock lock{ m_mutex };
            m_stopping = true;
            work = static_cast<PTP_WORK>(m_work);
            m_work = nullptr;
        }
        if (work) {
            // Allow any already-submitted pending write to finish before closing the work item.
            ::WaitForThreadpoolWorkCallbacks(work, FALSE);
            ::CloseThreadpoolWork(work);
        }
    }

    void AsyncManagerConfigWriter::ScheduleSave(ManagerConfig config)
    {
        if (m_path.empty()) {
            return;
        }
        const std::scoped_lock lock{ m_mutex };
        if (m_stopping || !m_work) {
            return;
        }
        m_pending = std::move(config);
        if (!m_writing) {
            m_writing = true;
            // Submit while holding m_mutex so ~AsyncManagerConfigWriter cannot
            // close m_work concurrently before submission completes.
            ::SubmitThreadpoolWork(static_cast<PTP_WORK>(m_work));
        }
    }

    void AsyncManagerConfigWriter::DrainWork() noexcept
    {
        for (;;) {
            std::optional<ManagerConfig> next;
            {
                const std::scoped_lock lock{ m_mutex };
                if (!m_pending.has_value()) {
                    m_writing = false;
                    m_cv.notify_all();
                    return;
                }
                next = std::move(m_pending);
                m_pending.reset();
            }

            std::string error;
            bool saved = false;
            try {
                saved = SaveManagerConfigAtomic(m_path, *next, error);
            } catch (const std::exception& e) {
                error = e.what();
            } catch (...) {
                error = "unknown error";
            }

            {
                const std::scoped_lock lock{ m_mutex };
                SetErrorLocked(saved ? std::string{} : std::move(error));
            }
        }
    }
#else
    AsyncManagerConfigWriter::AsyncManagerConfigWriter(std::filesystem::path path)
        : m_path(std::move(path))
    {
        if (!m_path.empty()) {
            m_worker = std::thread([this] { Run(); });
        }
    }

    AsyncManagerConfigWriter::~AsyncManagerConfigWriter()
    {
        {
            const std::scoped_lock lock{ m_mutex };
            m_stopping = true;
        }
        m_cv.notify_all();
        if (m_worker.joinable()) {
            m_worker.join();
        }
    }

    void AsyncManagerConfigWriter::ScheduleSave(ManagerConfig config)
    {
        if (m_path.empty()) {
            return;
        }
        {
            const std::scoped_lock lock{ m_mutex };
            if (m_stopping) {
                return;
            }
            m_pending = std::move(config);
        }
        m_cv.notify_one();
    }

    void AsyncManagerConfigWriter::Run()
    {
        for (;;) {
            std::optional<ManagerConfig> next;
            {
                std::unique_lock lock{ m_mutex };
                m_cv.wait(lock, [this] { return m_stopping || m_pending.has_value(); });
                if (!m_pending.has_value()) {
                    if (m_stopping) {
                        return;
                    }
                    continue;
                }
                next = std::move(m_pending);
                m_pending.reset();
                m_writing = true;
            }

            std::string error;
            bool saved = false;
            try {
                saved = SaveManagerConfigAtomic(m_path, *next, error);
            } catch (const std::exception& e) {
                error = e.what();
            } catch (...) {
                error = "unknown error";
            }

            {
                const std::scoped_lock lock{ m_mutex };
                m_writing = false;
                SetErrorLocked(saved ? std::string{} : std::move(error));
            }
            m_cv.notify_all();
        }
    }
#endif
}
