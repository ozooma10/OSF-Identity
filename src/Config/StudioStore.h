#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#ifndef _WIN32
#include <thread>
#endif

namespace Config
{
    [[nodiscard]] std::optional<std::filesystem::path> StudioPresetPath(
        const std::filesystem::path& studioRoot,
        std::string_view plugin,
        std::uint32_t localFormID);

    [[nodiscard]] bool SaveStudioPresetAtomic(
        const std::filesystem::path& path,
        std::string_view contents,
        std::string& error);

    [[nodiscard]] bool DeleteStudioPresetFile(
        const std::filesystem::path& path,
        const std::filesystem::path& studioRoot,
        std::string& error);

    // Ordered background worker for atomic Studio .npc writes and deletes.
    // Keeps disk I/O off the native game drain while preserving exact per-target order.
    class AsyncStudioPresetWriter
    {
    public:
        using ErrorCallback = std::function<void(std::string_view)>;

        explicit AsyncStudioPresetWriter(std::filesystem::path studioRoot, ErrorCallback onError = {});
        ~AsyncStudioPresetWriter();

        AsyncStudioPresetWriter(const AsyncStudioPresetWriter&) = delete;
        AsyncStudioPresetWriter& operator=(const AsyncStudioPresetWriter&) = delete;

        bool ScheduleWrite(const std::filesystem::path& path, std::string contents);
        bool ScheduleDelete(const std::filesystem::path& path);
        void Flush();
        [[nodiscard]] std::string LastError() const;
        [[nodiscard]] std::size_t ErrorRevision() const noexcept { return m_errorRevision.load(); }

    private:
        struct Op
        {
            std::filesystem::path path;
            bool remove{};
            std::string contents;
        };

        void SetErrorLocked(std::string error);
        void ExecuteOp(const Op& op) noexcept;
#ifdef _WIN32
        void DrainWork() noexcept;
#else
        void Run();
#endif

        std::filesystem::path m_studioRoot;
        ErrorCallback m_onError;
        mutable std::mutex m_mutex;
        std::condition_variable m_cv;
        std::deque<Op> m_queue;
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
