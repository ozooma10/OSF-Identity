#include "ManagerConfig.h"

#include "AssignmentSelection.h"
#include "ConfigDetail.h"
#include "Util/String.h"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <chrono>
#include <format>
#include <fstream>
#include <limits>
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
        std::optional<std::int64_t> schemaVersion;
    };

    struct SerializedNpcOverride
    {
        std::string mode;
        std::optional<std::string> pack;
    };

    struct SerializedManagerConfig
    {
        std::int64_t schemaVersion{ kManagerConfigSchemaVersion };
        std::vector<std::string> packOrder;
        std::vector<std::string> disabledPacks;
        std::map<std::string, SerializedNpcOverride> npcOverrides;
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

        bool AlphabeticalPackLess(std::string_view a_left, std::string_view a_right) noexcept
        {
            if (const int cmp = Util::CompareASCIIFolded(a_left, a_right); cmp != 0) {
                return cmp < 0;
            }
            return a_left < a_right;
        }

        void DeduplicateStrings(std::vector<std::string>& a_items)
        {
            std::vector<std::string> unique;
            unique.reserve(a_items.size());
            for (auto& item : a_items) {
                if (item.empty()) {
                    continue;
                }
                const bool seen = std::ranges::any_of(unique, [&](const std::string& a_existing) {
                    return Util::EqualsASCIIFolded(a_existing, item);
                });
                if (!seen) {
                    unique.push_back(std::move(item));
                }
            }
            a_items = std::move(unique);
        }

        consteval glz::opts MakeReadOpts()
        {
            glz::opts opts{};
            opts.error_on_unknown_keys = false;
            opts.null_terminated = false;
            return opts;
        }

        consteval glz::opts MakeWriteOpts()
        {
            glz::opts opts{};
            opts.prettify = true;
            return opts;
        }

        inline constexpr auto kReadOpts = MakeReadOpts();
        inline constexpr auto kWriteOpts = MakeWriteOpts();

        std::atomic<std::uint64_t> g_tempCounter{ 0 };

        std::filesystem::path MakeTempPath(const std::filesystem::path& a_target)
        {
            const auto seq = g_tempCounter.fetch_add(1, std::memory_order_relaxed) + 1;
#ifdef _WIN32
            const auto pid = static_cast<std::uint64_t>(::GetCurrentProcessId());
#else
            const auto pid = 0ULL;
#endif
            auto tmp = a_target;
            tmp += std::format(".tmp.{}.{}", pid, seq);
            return tmp;
        }

        bool ReplaceFileAtomic(const std::filesystem::path& a_temp, const std::filesystem::path& a_target, std::string& a_error)
        {
#ifdef _WIN32
            constexpr int kMaxAttempts = 6;
            DWORD lastErr = 0;
            for (int attempt = 0; attempt < kMaxAttempts; ++attempt) {
                if (::MoveFileExW(
                        a_temp.c_str(),
                        a_target.c_str(),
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
            a_error = std::format("atomic replace failed (Win32 error {})", lastErr);
            return false;
#else
            std::error_code ec;
            std::filesystem::rename(a_temp, a_target, ec);
            if (ec) {
                a_error = ec.message();
                return false;
            }
            return true;
#endif
        }
    }

    std::string CanonicalTargetKey(const std::string_view a_plugin, const std::uint32_t a_localFormID)
    {
        return std::format("{}:{:08X}", a_plugin, a_localFormID & 0x00FFFFFFu);
    }

    std::string CanonicalTargetKey(const Target& a_target)
    {
        return CanonicalTargetKey(a_target.plugin, a_target.localFormID);
    }

    bool ParseCanonicalTargetKey(const std::string_view a_key, Target& a_out)
    {
        const auto colon = a_key.rfind(':');
        if (colon == std::string_view::npos || colon == 0 || colon + 1 >= a_key.size()) {
            return false;
        }
        const auto plugin = a_key.substr(0, colon);
        const auto formText = a_key.substr(colon + 1);
        if (!Detail::IsPluginName(plugin)) {
            return false;
        }
        std::uint32_t localID = 0;
        if (!Detail::ParseLocalFormID(formText, localID)) {
            return false;
        }
        a_out.plugin = std::string(plugin);
        a_out.localFormID = localID;
        return true;
    }

    bool ManagerConfig::IsPackDisabled(const std::string_view a_packID) const noexcept
    {
        return std::ranges::any_of(disabledPacks, [&](const std::string& a_entry) {
            return Util::EqualsASCIIFolded(a_entry, a_packID);
        });
    }

    void ManagerConfig::SetPackDisabled(const std::string_view a_packID, const bool a_disabled)
    {
        if (a_packID.empty()) {
            return;
        }
        std::erase_if(disabledPacks, [&](const std::string& a_entry) {
            return Util::EqualsASCIIFolded(a_entry, a_packID);
        });
        if (a_disabled) {
            disabledPacks.emplace_back(a_packID);
        }
    }

    std::optional<std::size_t> ManagerConfig::PackPriorityRank(const std::string_view a_packID) const noexcept
    {
        for (std::size_t i = 0; i < packOrder.size(); ++i) {
            if (Util::EqualsASCIIFolded(packOrder[i], a_packID)) {
                return i;
            }
        }
        return std::nullopt;
    }

    bool ManagerConfig::ComparePacks(const std::string_view a_left, const std::string_view a_right) const noexcept
    {
        const auto leftRank = PackPriorityRank(a_left);
        const auto rightRank = PackPriorityRank(a_right);
        if (leftRank.has_value() != rightRank.has_value()) {
            return leftRank.has_value();
        }
        if (leftRank.has_value() && *leftRank != *rightRank) {
            return *leftRank < *rightRank;
        }
        return AlphabeticalPackLess(a_left, a_right);
    }

    NpcOverride ManagerConfig::GetNpcOverride(const std::string_view a_canonicalKey) const
    {
        if (const auto exact = npcOverrides.find(std::string(a_canonicalKey)); exact != npcOverrides.end()) {
            return exact->second;
        }
        for (const auto& [key, value] : npcOverrides) {
            if (Util::EqualsASCIIFolded(key, a_canonicalKey)) {
                return value;
            }
        }
        return {};
    }

    NpcOverride ManagerConfig::GetNpcOverride(const Target& a_target) const
    {
        return GetNpcOverride(CanonicalTargetKey(a_target));
    }

    void ManagerConfig::SetNpcOverride(const std::string_view a_canonicalKey, const NpcOverride& a_override)
    {
        Target parsed{};
        const std::string canonical = ParseCanonicalTargetKey(a_canonicalKey, parsed)
            ? CanonicalTargetKey(parsed)
            : std::string(a_canonicalKey);

        for (auto it = npcOverrides.begin(); it != npcOverrides.end();) {
            if (Util::EqualsASCIIFolded(it->first, canonical)) {
                it = npcOverrides.erase(it);
            } else {
                ++it;
            }
        }

        if (a_override.mode == NpcOverrideMode::kAuto) {
            return;
        }
        if (a_override.mode == NpcOverrideMode::kPack && a_override.pack.empty()) {
            return;
        }
        npcOverrides.emplace(canonical, a_override);
    }

    void ManagerConfig::SetNpcOverride(const Target& a_target, const NpcOverride& a_override)
    {
        SetNpcOverride(CanonicalTargetKey(a_target), a_override);
    }

    bool ManagerConfig::MovePack(const std::span<const std::string> a_installedPacks, const std::string_view a_packID, const int a_delta)
    {
        if (a_delta == 0 || a_installedPacks.size() < 2) {
            return false;
        }

        std::vector<std::string> effective{ a_installedPacks.begin(), a_installedPacks.end() };
        DeduplicateStrings(effective);
        std::ranges::sort(effective, [&](const std::string& a_left, const std::string& a_right) {
            return ComparePacks(a_left, a_right);
        });

        const auto it = std::ranges::find_if(effective, [&](const std::string& a_item) {
            return Util::EqualsASCIIFolded(a_item, a_packID);
        });
        if (it == effective.end()) {
            return false;
        }

        const auto index = static_cast<std::ptrdiff_t>(std::distance(effective.begin(), it));
        const auto targetIndex = std::clamp<std::ptrdiff_t>(
            index + a_delta,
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
            const bool present = std::ranges::any_of(effective, [&](const std::string& a_item) {
                return Util::EqualsASCIIFolded(a_item, existing);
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

    void ManagerConfig::ResetAll()
    {
        packOrder.clear();
        disabledPacks.clear();
        npcOverrides.clear();
    }

    bool ManagerConfig::Empty() const noexcept
    {
        return packOrder.empty() && disabledPacks.empty() && npcOverrides.empty();
    }

    bool ParseManagerConfig(
        const std::string_view a_json,
        ManagerConfig& a_out,
        bool& a_unsupportedVersion,
        std::string& a_error)
    {
        a_unsupportedVersion = false;
        a_error.clear();

        if (a_json.size() > kMaxManagerConfigBytes) {
            a_error = "manager config exceeds maximum size";
            return false;
        }

        // Probe schemaVersion before strict field parsing so a future schema version
        // with incompatible field shapes is still flagged unsupportedVersion and
        // preserved read-only rather than overwritten.
        SchemaVersionProbe probe{};
        if (!glz::read<kReadOpts>(probe, a_json) &&
            probe.schemaVersion.has_value() &&
            *probe.schemaVersion != static_cast<std::int64_t>(kManagerConfigSchemaVersion)) {
            a_unsupportedVersion = true;
            a_error = std::format("unsupported manager.json schemaVersion {}", *probe.schemaVersion);
            return false;
        }

        SerializedManagerConfig raw{};
        const auto ec = glz::read<kReadOpts>(raw, a_json);
        if (ec) {
            a_error = glz::format_error(ec, a_json);
            return false;
        }

        if (raw.schemaVersion != static_cast<std::int64_t>(kManagerConfigSchemaVersion)) {
            a_unsupportedVersion = true;
            a_error = std::format("unsupported manager.json schemaVersion {}", raw.schemaVersion);
            return false;
        }

        ManagerConfig parsed{};
        parsed.packOrder = std::move(raw.packOrder);
        DeduplicateStrings(parsed.packOrder);

        parsed.disabledPacks = std::move(raw.disabledPacks);
        DeduplicateStrings(parsed.disabledPacks);

        for (const auto& [key, entry] : raw.npcOverrides) {
            Target target{};
            if (!ParseCanonicalTargetKey(key, target)) {
                continue;
            }
            if (Util::EqualsASCIIFolded(entry.mode, "vanilla")) {
                parsed.SetNpcOverride(target, NpcOverride{ NpcOverrideMode::kVanilla, {} });
            } else if (Util::EqualsASCIIFolded(entry.mode, "pack") && entry.pack && !entry.pack->empty()) {
                parsed.SetNpcOverride(target, NpcOverride{ NpcOverrideMode::kPack, *entry.pack });
            }
        }

        a_out = std::move(parsed);
        return true;
    }

    namespace
    {
        bool SerializeManagerConfigChecked(const ManagerConfig& a_config, std::string& a_out, std::string& a_error)
        {
            SerializedManagerConfig raw{};
            raw.schemaVersion = kManagerConfigSchemaVersion;
            raw.packOrder = a_config.packOrder;
            raw.disabledPacks = a_config.disabledPacks;
            for (const auto& [key, entry] : a_config.npcOverrides) {
                if (entry.mode == NpcOverrideMode::kVanilla) {
                    raw.npcOverrides.emplace(key, SerializedNpcOverride{ "vanilla", std::nullopt });
                } else if (entry.mode == NpcOverrideMode::kPack && !entry.pack.empty()) {
                    raw.npcOverrides.emplace(key, SerializedNpcOverride{ "pack", entry.pack });
                }
            }

            a_out.clear();
            const auto ec = glz::write<kWriteOpts>(raw, a_out);
            if (ec) {
                a_out.clear();
                a_error = "could not serialize manager config";
                return false;
            }
            a_out.push_back('\n');
            return true;
        }
    }

    std::string SerializeManagerConfig(const ManagerConfig& a_config)
    {
        std::string buffer;
        std::string error;
        if (!SerializeManagerConfigChecked(a_config, buffer, error)) {
            return {};
        }
        return buffer;
    }

    ManagerConfigLoadResult LoadManagerConfig(const std::filesystem::path& a_path)
    {
        ManagerConfigLoadResult result{};
        if (a_path.empty()) {
            return result;
        }

        std::error_code ec;
        if (!std::filesystem::exists(a_path, ec) || ec) {
            return result;
        }
        result.existed = true;

        const auto size = std::filesystem::file_size(a_path, ec);
        if (ec || size > kMaxManagerConfigBytes) {
            result.error = ec ? ec.message() : "manager config file is too large";
            return result;
        }

        std::ifstream stream{ a_path, std::ios::binary };
        if (!stream.is_open()) {
            result.error = "could not open manager config file";
            return result;
        }

        std::string text(static_cast<std::size_t>(size), '\0');
        if (size > 0) {
            stream.read(text.data(), static_cast<std::streamsize>(size));
            if (stream.bad()) {
                result.error = "could not read manager config file";
                return result;
            }
            text.resize(static_cast<std::size_t>(stream.gcount()));
        }

        if (text.size() >= 3 &&
            static_cast<unsigned char>(text[0]) == 0xEF &&
            static_cast<unsigned char>(text[1]) == 0xBB &&
            static_cast<unsigned char>(text[2]) == 0xBF) {
            text.erase(0, 3);
        }

        result.loaded = ParseManagerConfig(text, result.config, result.unsupportedVersion, result.error);
        return result;
    }

    bool SaveManagerConfigAtomic(
        const std::filesystem::path& a_path,
        const ManagerConfig& a_config,
        std::string& a_error)
    {
        a_error.clear();
        if (a_path.empty()) {
            a_error = "manager config path is empty";
            return false;
        }

        std::error_code ec;
        if (a_path.has_parent_path()) {
            std::filesystem::create_directories(a_path.parent_path(), ec);
            if (ec) {
                a_error = ec.message();
                return false;
            }
        }

        std::string json;
        if (!SerializeManagerConfigChecked(a_config, json, a_error)) {
            return false;
        }
        const auto tempPath = MakeTempPath(a_path);
        {
            std::ofstream stream{ tempPath, std::ios::binary | std::ios::trunc };
            if (!stream.is_open()) {
                a_error = "could not open temporary manager config file";
                return false;
            }
            stream.write(json.data(), static_cast<std::streamsize>(json.size()));
            stream.flush();
            if (!stream.good()) {
                stream.close();
                std::filesystem::remove(tempPath, ec);
                a_error = "could not write temporary manager config file";
                return false;
            }
        }

        if (!ReplaceFileAtomic(tempPath, a_path, a_error)) {
            std::filesystem::remove(tempPath, ec);
            return false;
        }
        return true;
    }

#ifdef _WIN32
    AsyncManagerConfigWriter::AsyncManagerConfigWriter(std::filesystem::path a_path)
        : m_path(std::move(a_path))
    {
        if (!m_path.empty()) {
            m_work = ::CreateThreadpoolWork(
                [](PTP_CALLBACK_INSTANCE, PVOID a_context, PTP_WORK) noexcept {
                    static_cast<AsyncManagerConfigWriter*>(a_context)->DrainWork();
                },
                this,
                nullptr);
            if (!m_work) {
                m_lastError = std::format("could not create threadpool work item (Win32 error {})", ::GetLastError());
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

    void AsyncManagerConfigWriter::ScheduleSave(ManagerConfig a_config)
    {
        if (m_path.empty()) {
            return;
        }
        PTP_WORK workToSubmit = nullptr;
        {
            const std::scoped_lock lock{ m_mutex };
            if (m_stopping || !m_work) {
                return;
            }
            m_pending = std::move(a_config);
            if (!m_writing) {
                m_writing = true;
                workToSubmit = static_cast<PTP_WORK>(m_work);
            }
        }
        if (workToSubmit) {
            ::SubmitThreadpoolWork(workToSubmit);
        }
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
                saved = false;
                error = e.what();
            } catch (...) {
                saved = false;
                error = "unknown error saving manager config";
            }

            {
                const std::scoped_lock lock{ m_mutex };
                m_lastError = saved ? std::string{} : std::move(error);
            }
        }
    }
#else
    AsyncManagerConfigWriter::AsyncManagerConfigWriter(std::filesystem::path a_path)
        : m_path(std::move(a_path))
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

    void AsyncManagerConfigWriter::ScheduleSave(ManagerConfig a_config)
    {
        if (m_path.empty()) {
            return;
        }
        {
            const std::scoped_lock lock{ m_mutex };
            if (m_stopping) {
                return;
            }
            m_pending = std::move(a_config);
        }
        m_cv.notify_one();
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
            const bool saved = SaveManagerConfigAtomic(m_path, *next, error);

            {
                const std::scoped_lock lock{ m_mutex };
                m_writing = false;
                m_lastError = saved ? std::string{} : std::move(error);
            }
            m_cv.notify_all();
        }
    }
#endif

    AssignmentSelectionResult SelectConfiguredAssignments(
        const std::span<const ResolvedAssignmentIdentity> a_candidates,
        const ManagerConfig& a_config)
    {
        AssignmentSelectionResult result;
        const auto count = a_candidates.size();
        if (count == 0) {
            return result;
        }

        struct CandidateKey
        {
            std::uint32_t baseFormID;
            std::size_t index;
        };

        std::vector<CandidateKey> keys(count);
        for (std::size_t i = 0; i < count; ++i) {
            keys[i] = CandidateKey{ a_candidates[i].baseFormID, i };
        }

        std::ranges::sort(keys, [](const CandidateKey& a_left, const CandidateKey& a_right) noexcept {
            return a_left.baseFormID != a_right.baseFormID
                ? a_left.baseFormID < a_right.baseFormID
                : a_left.index < a_right.index;
        });

        const auto identityLess = [&](const ResolvedAssignmentIdentity& a_left, const ResolvedAssignmentIdentity& a_right) noexcept {
            if (!Util::EqualsASCIIFolded(a_left.packID, a_right.packID)) {
                return a_config.ComparePacks(a_left.packID, a_right.packID);
            }
            if (a_left.packID != a_right.packID) {
                return a_left.packID < a_right.packID;
            }
            if (const int cmp = Util::CompareASCIIFolded(a_left.plugin, a_right.plugin); cmp != 0) {
                return cmp < 0;
            }
            if (a_left.plugin != a_right.plugin) {
                return a_left.plugin < a_right.plugin;
            }
            return a_left.localFormID < a_right.localFormID;
        };

        result.winnerForCandidate.assign(count, AssignmentSelectionResult::kNoWinner);
        result.winnerIndices.reserve(count);

        for (std::size_t groupStart = 0; groupStart < count;) {
            const auto baseFormID = keys[groupStart].baseFormID;
            std::size_t groupEnd = groupStart + 1;
            while (groupEnd < count && keys[groupEnd].baseFormID == baseFormID) {
                ++groupEnd;
            }

            // Look up any per-NPC override matching any candidate's canonical plugin:localID in this group.
            NpcOverride npcOverride{};
            for (std::size_t k = groupStart; k < groupEnd; ++k) {
                const auto& cand = a_candidates[keys[k].index];
                const auto found = a_config.GetNpcOverride(CanonicalTargetKey(cand.plugin, cand.localFormID));
                if (found.mode != NpcOverrideMode::kAuto) {
                    npcOverride = found;
                    break;
                }
            }

            std::size_t winner = AssignmentSelectionResult::kNoWinner;
            if (npcOverride.mode != NpcOverrideMode::kVanilla) {
                if (npcOverride.mode == NpcOverrideMode::kPack && !npcOverride.pack.empty()) {
                    for (std::size_t k = groupStart; k < groupEnd; ++k) {
                        const auto idx = keys[k].index;
                        const auto& cand = a_candidates[idx];
                        if (!a_config.IsPackDisabled(cand.packID) &&
                            Util::EqualsASCIIFolded(cand.packID, npcOverride.pack)) {
                            if (winner == AssignmentSelectionResult::kNoWinner ||
                                identityLess(cand, a_candidates[winner])) {
                                winner = idx;
                            }
                        }
                    }
                }
                if (winner == AssignmentSelectionResult::kNoWinner) {
                    for (std::size_t k = groupStart; k < groupEnd; ++k) {
                        const auto idx = keys[k].index;
                        const auto& cand = a_candidates[idx];
                        if (a_config.IsPackDisabled(cand.packID)) {
                            continue;
                        }
                        if (winner == AssignmentSelectionResult::kNoWinner ||
                            identityLess(cand, a_candidates[winner])) {
                            winner = idx;
                        }
                    }
                }
            }

            if (winner != AssignmentSelectionResult::kNoWinner) {
                result.winnerIndices.push_back(winner);
                for (std::size_t k = groupStart; k < groupEnd; ++k) {
                    result.winnerForCandidate[keys[k].index] = winner;
                }
            }
            groupStart = groupEnd;
        }
        return result;
    }
}
