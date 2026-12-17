#pragma once

#include "Config.h"

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#ifndef _WIN32
#include <thread>
#endif
#include <vector>

namespace Config
{
    inline constexpr std::uint32_t kManagerConfigSchemaVersion = 1;

    enum class NpcOverrideMode
    {
        kAuto,
        kPack,
        kVanilla
    };

    struct NpcOverride
    {
        NpcOverrideMode mode{ NpcOverrideMode::kAuto };
        std::string pack;

        bool operator==(const NpcOverride&) const = default;
    };

    [[nodiscard]] std::string CanonicalTargetKey(std::string_view a_plugin, std::uint32_t a_localFormID);
    [[nodiscard]] std::string CanonicalTargetKey(const Target& a_target);
    [[nodiscard]] bool ParseCanonicalTargetKey(std::string_view a_key, Target& a_out);

    struct ManagerConfig
    {
        std::vector<std::string> packOrder;
        std::vector<std::string> disabledPacks;
        std::map<std::string, NpcOverride, std::less<>> npcOverrides;

        bool operator==(const ManagerConfig&) const = default;

        [[nodiscard]] bool IsPackDisabled(std::string_view a_packID) const noexcept;
        void SetPackDisabled(std::string_view a_packID, bool a_disabled);

        [[nodiscard]] std::optional<std::size_t> PackPriorityRank(std::string_view a_packID) const noexcept;
        [[nodiscard]] bool ComparePacks(std::string_view a_left, std::string_view a_right) const noexcept;

        [[nodiscard]] NpcOverride GetNpcOverride(std::string_view a_canonicalKey) const;
        [[nodiscard]] NpcOverride GetNpcOverride(const Target& a_target) const;
        void SetNpcOverride(const Target& a_target, const NpcOverride& a_override);
        void SetNpcOverride(std::string_view a_canonicalKey, const NpcOverride& a_override);

        // Moves a pack up (a_delta < 0) or down (a_delta > 0) within the effective
        // installed pack list. Returns true if the effective order changed.
        bool MovePack(std::span<const std::string> a_installedPacks, std::string_view a_packID, int a_delta);
        void ResetPackOrder();
        void ResetAll();
        [[nodiscard]] bool Empty() const noexcept;
    };

    struct ManagerConfigLoadResult
    {
        ManagerConfig config;
        bool existed{ false };
        bool loaded{ false };
        bool unsupportedVersion{ false };
        std::string error;
    };

    [[nodiscard]] bool ParseManagerConfig(std::string_view a_json, ManagerConfig& a_out, bool& a_unsupportedVersion, std::string& a_error);
    [[nodiscard]] std::string SerializeManagerConfig(const ManagerConfig& a_config);
    [[nodiscard]] ManagerConfigLoadResult LoadManagerConfig(const std::filesystem::path& a_path);
    [[nodiscard]] bool SaveManagerConfigAtomic(const std::filesystem::path& a_path, const ManagerConfig& a_config, std::string& a_error);

    class AsyncManagerConfigWriter
    {
    public:
        explicit AsyncManagerConfigWriter(std::filesystem::path a_path);
        ~AsyncManagerConfigWriter();

        AsyncManagerConfigWriter(const AsyncManagerConfigWriter&) = delete;
        AsyncManagerConfigWriter& operator=(const AsyncManagerConfigWriter&) = delete;

        void ScheduleSave(ManagerConfig a_config);
        void Flush();
        [[nodiscard]] std::string LastError() const;

    private:
#ifdef _WIN32
        void DrainWork() noexcept;
#else
        void Run();
#endif

        std::filesystem::path m_path;
        mutable std::mutex m_mutex;
        std::condition_variable m_cv;
        std::optional<ManagerConfig> m_pending;
        std::string m_lastError;
        bool m_writing{ false };
        bool m_stopping{ false };
#ifdef _WIN32
        void* m_work{ nullptr };
#else
        std::thread m_worker;
#endif
    };
}
