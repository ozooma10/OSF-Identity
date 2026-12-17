#pragma once

namespace Util::NativeMainThreadQueue
{
    enum class PostResult
    {
        kQueued,        // engine took task; runs inside next drain (or onDrop fires)
        kUnavailable,   // unsafe to defer or refused, caller must retry
    };

    // False while the engine would refuse the post or run it inline on this thread.
    [[nodiscard]] bool CanPost() noexcept;

    PostResult Post(
        std::function<void()> a_task,
        std::string_view a_label,
        std::function<void()> a_onDrop = {});
}
