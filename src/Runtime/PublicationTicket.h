#pragma once

#include <cstdint>

namespace Runtime
{
    // The renderer uses monotonic 63-bit positions. Accept only an unambiguous
    // enqueue and an empty queue on a later dispatch. Wrap or contention just
    // leaves the ordinary two-dispatch barrier in charge.
    struct PublicationTicket
    {
        using Position = std::uint64_t;
        static constexpr Position invalid = Position{ 1 } << 63;
        Position end{ invalid };

        static constexpr PublicationTicket Capture(Position before, Position after) noexcept
        {
            return { before < invalid && after < invalid && after == before + 1 ? after : invalid };
        }

        constexpr bool Drained(Position consumed, Position published) const noexcept
        {
            return end < invalid && consumed >= end && consumed < invalid && consumed == published;
        }
    };
}
