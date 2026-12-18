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

    [[nodiscard]] std::string CanonicalTargetKey(std::string_view plugin, std::uint32_t localFormID);
    [[nodiscard]] std::string CanonicalTargetKey(const Target& target);
    [[nodiscard]] bool ParseCanonicalTargetKey(std::string_view key, Target& out);

    struct TargetKeyLess
    {
        using is_transparent = void;
        bool operator()(std::string_view left, std::string_view right) const noexcept;
    };

    struct ManagerConfig
    {
        std::vector<std::string> packOrder;
        std::vector<std::string> disabledPacks;
        std::map<std::string, NpcOverride, TargetKeyLess> npcOverrides;

        bool operator==(const ManagerConfig&) const = default;

        [[nodiscard]] bool IsPackDisabled(std::string_view packID) const noexcept;
        void SetPackDisabled(std::string_view packID, bool disabled);

        [[nodiscard]] std::optional<std::size_t> PackPriorityRank(std::string_view packID) const noexcept;
        [[nodiscard]] bool ComparePacks(std::string_view left, std::string_view right) const noexcept;

        [[nodiscard]] NpcOverride GetNpcOverride(std::string_view key) const;
        void SetNpcOverride(std::string_view key, const NpcOverride& choice);

        // Moves a pack up (delta < 0) or down (delta > 0) within the effective
        // installed pack list. Returns true if the effective order changed.
        bool MovePack(std::span<const std::string> installedPacks, std::string_view packID, int delta);
        void ResetPackOrder();
        [[nodiscard]] bool Empty() const noexcept;
    };

    struct ManagerConfigLoadResult
    {
        ManagerConfig config;
        bool unsupportedVersion{ false };
        std::string error;

        [[nodiscard]] bool CanSave() const noexcept { return error.empty(); }
    };

    [[nodiscard]] ManagerConfigLoadResult LoadManagerConfig(const std::filesystem::path& path);
    [[nodiscard]] bool SaveManagerConfigAtomic(const std::filesystem::path& path, const ManagerConfig& config, std::string& error);

    class AsyncManagerConfigWriter
    {
    public:
        explicit AsyncManagerConfigWriter(std::filesystem::path path);
        ~AsyncManagerConfigWriter();

        AsyncManagerConfigWriter(const AsyncManagerConfigWriter&) = delete;
        AsyncManagerConfigWriter& operator=(const AsyncManagerConfigWriter&) = delete;

        void ScheduleSave(ManagerConfig config);
        void Flush();
        [[nodiscard]] std::string LastError() const;
        [[nodiscard]] std::size_t ErrorRevision() const noexcept { return m_errorRevision.load(); }

    private:
        void SetErrorLocked(std::string error);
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
        std::atomic_size_t m_errorRevision{};
        bool m_writing{ false };
        bool m_stopping{ false };
#ifdef _WIN32
        void* m_work{ nullptr };
#else
        std::thread m_worker;
#endif
    };
}
