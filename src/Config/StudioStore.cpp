#include "StudioStore.h"

#include "ConfigDetail.h"
#include "Preset.h"
#include "Util/String.h"

#include <chrono>
#include <cwchar>
#include <format>
#include <fstream>
#include <system_error>
#include <thread>
#include <utility>

#ifdef _WIN32
#include <Windows.h>
#endif

namespace Config
{
    namespace
    {
        std::atomic<std::uint64_t> g_studioTempCounter{ 0 };

        std::filesystem::path MakeStudioTempPath(const std::filesystem::path& target)
        {
            const auto seq = g_studioTempCounter.fetch_add(1, std::memory_order_relaxed) + 1;
#ifdef _WIN32
            const auto pid = static_cast<std::uint64_t>(::GetCurrentProcessId());
#else
            const auto pid = 0ULL;
#endif
            auto tmp = target;
            tmp += std::format(".tmp.{}.{}", pid, seq);
            return tmp;
        }

        bool ReplaceStudioFileAtomic(
            const std::filesystem::path& temp,
            const std::filesystem::path& target,
            std::string& error)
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
            error = std::format("atomic Studio preset replace failed (Win32 error {})", lastErr);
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

        std::filesystem::path PathFromUTF8(const std::string_view text)
        {
            return std::filesystem::path(
                std::u8string_view(reinterpret_cast<const char8_t*>(text.data()), text.size()));
        }

        bool PathsMatch(const std::filesystem::path& left, const std::filesystem::path& right)
        {
            const auto normLeft = left.lexically_normal();
            const auto normRight = right.lexically_normal();
#ifdef _WIN32
            return ::_wcsicmp(normLeft.c_str(), normRight.c_str()) == 0;
#else
            return Util::EqualsASCIIFolded(normLeft.string(), normRight.string());
#endif
        }

        bool IsValidStudioTargetPath(const std::filesystem::path& path, const std::filesystem::path& studioRoot)
        {
            if (studioRoot.empty() || path.empty()) return false;
            const auto normalized = path.lexically_normal();
            const auto parent = normalized.parent_path();
            return !parent.empty() && parent.has_parent_path() &&
                   !PathsMatch(parent, studioRoot) &&
                   PathsMatch(parent.parent_path(), studioRoot);
        }
    }

    std::optional<std::filesystem::path> StudioPresetPath(
        const std::filesystem::path& studioRoot,
        const std::string_view plugin,
        const std::uint32_t localFormID)
    {
        if (studioRoot.empty() || !Detail::IsPluginName(plugin) || localFormID == 0 || localFormID > 0x00FFFFFFu) {
            return std::nullopt;
        }
        return studioRoot / PathFromUTF8(plugin) / std::format("{:08X}.npc", localFormID);
    }

    bool SaveStudioPresetAtomic(
        const std::filesystem::path& path,
        const std::string_view contents,
        std::string& error)
    {
        error.clear();
        if (path.empty() || contents.empty() || contents.size() > kMaxPresetBytes) {
            error = "Studio preset path or size is invalid";
            return false;
        }

        std::error_code ec;
        if (path.has_parent_path()) {
            std::filesystem::create_directories(path.parent_path(), ec);
            if (ec) {
                error = ec.message();
                return false;
            }
        }

        const auto tempPath = MakeStudioTempPath(path);
        {
            std::ofstream stream{ tempPath, std::ios::binary | std::ios::trunc };
            if (!stream.is_open()) {
                error = "could not open temporary Studio preset file";
                return false;
            }
            stream.write(contents.data(), static_cast<std::streamsize>(contents.size()));
            stream.close();
            if (!stream) {
                std::filesystem::remove(tempPath, ec);
                error = "could not write temporary Studio preset file";
                return false;
            }
        }

        if (!ReplaceStudioFileAtomic(tempPath, path, error)) {
            std::filesystem::remove(tempPath, ec);
            return false;
        }
        return true;
    }

    bool DeleteStudioPresetFile(
        const std::filesystem::path& path,
        const std::filesystem::path& studioRoot,
        std::string& error)
    {
        error.clear();
        if (path.empty()) {
            return true;
        }
        std::error_code ec;
#ifdef _WIN32
        constexpr int kMaxAttempts = 6;
        for (int attempt = 0; attempt < kMaxAttempts; ++attempt) {
            ec.clear();
            std::filesystem::remove(path, ec);
            if (!ec || ec == std::errc::no_such_file_or_directory) {
                ec.clear();
                break;
            }
            const DWORD winErr = static_cast<DWORD>(ec.value());
            if (winErr != ERROR_SHARING_VIOLATION &&
                winErr != ERROR_LOCK_VIOLATION &&
                winErr != ERROR_ACCESS_DENIED) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(15 * (attempt + 1)));
        }
#else
        std::filesystem::remove(path, ec);
#endif
        if (ec && ec != std::errc::no_such_file_or_directory) {
            error = ec.message();
            return false;
        }

        // Remove the plugin subdirectory when it becomes empty, strictly confined to direct children of studioRoot.
        if (!studioRoot.empty() && path.has_parent_path()) {
            const auto parent = path.parent_path();
            if (parent.has_parent_path() &&
                !PathsMatch(parent, studioRoot) &&
                PathsMatch(parent.parent_path(), studioRoot)) {
                std::error_code dirEc;
                if (std::filesystem::is_empty(parent, dirEc) && !dirEc) {
                    std::filesystem::remove(parent, dirEc);
                }
            }
        }
        return true;
    }

    void AsyncStudioPresetWriter::Flush()
    {
        std::unique_lock lock{ m_mutex };
        m_cv.wait(lock, [this] { return m_queue.empty() && !m_writing; });
    }

    std::string AsyncStudioPresetWriter::LastError() const
    {
        const std::scoped_lock lock{ m_mutex };
        return m_lastError;
    }

    void AsyncStudioPresetWriter::SetErrorLocked(std::string error)
    {
        if (error == m_lastError) return;
        m_lastError = std::move(error);
        ++m_errorRevision;
    }

    void AsyncStudioPresetWriter::ExecuteOp(const Op& op) noexcept
    {
        std::string error;
        bool ok = false;
        try {
            ok = op.remove
                ? DeleteStudioPresetFile(op.path, m_studioRoot, error)
                : SaveStudioPresetAtomic(op.path, op.contents, error);
        } catch (const std::exception& e) {
            error = e.what();
        } catch (...) {
            error = "unknown Studio preset I/O error";
        }

        ErrorCallback callback;
        {
            const std::scoped_lock lock{ m_mutex };
            SetErrorLocked(ok ? std::string{} : error);
            if (!ok) {
                callback = m_onError;
            }
        }
        if (callback) {
            try {
                callback(error);
            } catch (...) {
            }
        }
    }

#ifdef _WIN32
    AsyncStudioPresetWriter::AsyncStudioPresetWriter(std::filesystem::path studioRoot, ErrorCallback onError)
        : m_studioRoot(std::move(studioRoot)), m_onError(std::move(onError))
    {
        if (!m_studioRoot.empty()) {
            m_work = ::CreateThreadpoolWork(
                [](PTP_CALLBACK_INSTANCE, PVOID context, PTP_WORK) noexcept {
                    static_cast<AsyncStudioPresetWriter*>(context)->DrainWork();
                },
                this,
                nullptr);
            if (!m_work) {
                SetErrorLocked(std::format("could not create Studio writer work item (Win32 error {})", ::GetLastError()));
            }
        }
    }

    AsyncStudioPresetWriter::~AsyncStudioPresetWriter()
    {
        PTP_WORK work = nullptr;
        {
            const std::scoped_lock lock{ m_mutex };
            m_stopping = true;
            work = static_cast<PTP_WORK>(m_work);
            m_work = nullptr;
        }
        if (work) {
            ::WaitForThreadpoolWorkCallbacks(work, FALSE);
            ::CloseThreadpoolWork(work);
        }
    }

    bool AsyncStudioPresetWriter::ScheduleWrite(const std::filesystem::path& path, std::string contents)
    {
        if (!IsValidStudioTargetPath(path, m_studioRoot) || contents.empty() || contents.size() > kMaxPresetBytes) return false;
        const std::scoped_lock lock{ m_mutex };
        if (m_stopping || !m_work) return false;
        for (auto it = m_queue.begin(); it != m_queue.end();) {
            if (PathsMatch(it->path, path)) it = m_queue.erase(it);
            else ++it;
        }
        m_queue.push_back(Op{ .path = path, .remove = false, .contents = std::move(contents) });
        if (!m_writing) {
            m_writing = true;
            ::SubmitThreadpoolWork(static_cast<PTP_WORK>(m_work));
        }
        return true;
    }

    bool AsyncStudioPresetWriter::ScheduleDelete(const std::filesystem::path& path)
    {
        if (!IsValidStudioTargetPath(path, m_studioRoot)) return false;
        const std::scoped_lock lock{ m_mutex };
        if (m_stopping || !m_work) return false;
        for (auto it = m_queue.begin(); it != m_queue.end();) {
            if (PathsMatch(it->path, path)) it = m_queue.erase(it);
            else ++it;
        }
        m_queue.push_back(Op{ .path = path, .remove = true, .contents = {} });
        if (!m_writing) {
            m_writing = true;
            ::SubmitThreadpoolWork(static_cast<PTP_WORK>(m_work));
        }
        return true;
    }

    void AsyncStudioPresetWriter::DrainWork() noexcept
    {
        for (;;) {
            Op next;
            {
                const std::scoped_lock lock{ m_mutex };
                if (m_queue.empty()) {
                    m_writing = false;
                    m_cv.notify_all();
                    return;
                }
                next = std::move(m_queue.front());
                m_queue.pop_front();
            }
            ExecuteOp(next);
        }
    }
#else
    AsyncStudioPresetWriter::AsyncStudioPresetWriter(std::filesystem::path studioRoot, ErrorCallback onError)
        : m_studioRoot(std::move(studioRoot)), m_onError(std::move(onError))
    {
        if (!m_studioRoot.empty()) {
            m_worker = std::thread([this] { Run(); });
        }
    }

    AsyncStudioPresetWriter::~AsyncStudioPresetWriter()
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

    bool AsyncStudioPresetWriter::ScheduleWrite(const std::filesystem::path& path, std::string contents)
    {
        if (!IsValidStudioTargetPath(path, m_studioRoot) || contents.empty() || contents.size() > kMaxPresetBytes) return false;
        {
            const std::scoped_lock lock{ m_mutex };
            if (m_stopping) return false;
            for (auto it = m_queue.begin(); it != m_queue.end();) {
                if (PathsMatch(it->path, path)) it = m_queue.erase(it);
                else ++it;
            }
            m_queue.push_back(Op{ .path = path, .remove = false, .contents = std::move(contents) });
        }
        m_cv.notify_one();
        return true;
    }

    bool AsyncStudioPresetWriter::ScheduleDelete(const std::filesystem::path& path)
    {
        if (!IsValidStudioTargetPath(path, m_studioRoot)) return false;
        {
            const std::scoped_lock lock{ m_mutex };
            if (m_stopping) return false;
            for (auto it = m_queue.begin(); it != m_queue.end();) {
                if (PathsMatch(it->path, path)) it = m_queue.erase(it);
                else ++it;
            }
            m_queue.push_back(Op{ .path = path, .remove = true, .contents = {} });
        }
        m_cv.notify_one();
        return true;
    }

    void AsyncStudioPresetWriter::Run()
    {
        for (;;) {
            Op next;
            {
                std::unique_lock lock{ m_mutex };
                m_cv.wait(lock, [this] { return m_stopping || !m_queue.empty(); });
                if (m_queue.empty()) {
                    if (m_stopping) return;
                    continue;
                }
                next = std::move(m_queue.front());
                m_queue.pop_front();
                m_writing = true;
            }
            ExecuteOp(next);
            {
                const std::scoped_lock lock{ m_mutex };
                m_writing = false;
            }
            m_cv.notify_all();
        }
    }
#endif
}
