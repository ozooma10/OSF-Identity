#pragma once

#include <cstdint>
#include <optional>

namespace Runtime
{
    // Tracks one Finalize() submission across both the renderer update ring
    // (63-bit monotonic cursors) and StorageTable's AppWriterSchedule commit
    // frame (32-bit monotonic writeFrame). A finalized job is safe to follow
    // with a new Submit() only once the renderer has consumed the update packet
    // AND committed the StorageTable write epoch.
    struct PublicationTicket
    {
        using Position = std::uint64_t;
        using Frame = std::uint32_t;

        static constexpr Position kInvalidPosition = Position{ 1 } << 63;
        static constexpr Position kPositionMask = kInvalidPosition - 1;
        static constexpr Position kHalfPositionRange = kInvalidPosition >> 1;
        static constexpr Frame kHalfFrameRange = Frame{ 1 } << 31;

        Position end{ kInvalidPosition };
        std::optional<Frame> writeFrame{};

        constexpr bool operator==(const PublicationTicket&) const = default;

        [[nodiscard]] constexpr bool Valid() const noexcept
        {
            return end < kInvalidPosition && writeFrame.has_value();
        }

        [[nodiscard]] static constexpr PublicationTicket Capture(
            const Position before,
            const Position after,
            const std::optional<Frame> writeFrameAfter) noexcept
        {
            if (before >= kInvalidPosition || after >= kInvalidPosition || !writeFrameAfter) {
                return {};
            }
            const Position delta = (after - before) & kPositionMask;
            if (delta == 0 || delta >= kHalfPositionRange) {
                return {};
            }
            return { after, writeFrameAfter };
        }

        // Covers everything published so far. Replaces a ticket that could not
        // record its own position, at the cost of waiting for later work too.
        [[nodiscard]] static constexpr PublicationTicket Fence(
            const Position published,
            const std::optional<Frame> currentWriteFrame) noexcept
        {
            if (published >= kInvalidPosition || !currentWriteFrame) {
                return {};
            }
            return { published, currentWriteFrame };
        }

        [[nodiscard]] constexpr bool Committed(
            const Position consumed,
            const std::optional<Frame> currentWriteFrame) const noexcept
        {
            if (!Valid() || consumed >= kInvalidPosition || !currentWriteFrame) {
                return false;
            }
            const Position cursorDelta = (consumed - end) & kPositionMask;
            const Frame frameDelta = static_cast<Frame>(*currentWriteFrame - *writeFrame);
            return cursorDelta < kHalfPositionRange && frameDelta > 0 && frameDelta < kHalfFrameRange;
        }

        // Polls whether this ticket has committed and guards against a delayed-consume
        // frame: if writeFrame already advanced while the packet was still unconsumed,
        // rebase writeFrame to currentWriteFrame so a later frame's consumption must
        // also observe its own StorageTable commit.
        [[nodiscard]] constexpr bool PollCommitted(
            const Position consumed,
            const std::optional<Frame> currentWriteFrame) noexcept
        {
            if (!Valid() || consumed >= kInvalidPosition || !currentWriteFrame) {
                return false;
            }
            const Position cursorDelta = (consumed - end) & kPositionMask;
            const Frame frameDelta = static_cast<Frame>(*currentWriteFrame - *writeFrame);
            if (cursorDelta >= kHalfPositionRange) {
                if (frameDelta > 0 && frameDelta < kHalfFrameRange) {
                    writeFrame = *currentWriteFrame;
                }
                return false;
            }
            return frameDelta > 0 && frameDelta < kHalfFrameRange;
        }
    };
}
