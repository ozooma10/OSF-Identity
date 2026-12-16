#pragma once

#include <REL/IDDB.h>
#include <span>

namespace Util
{
    // The required-ID accessor terminates on a missing mapping. Check the
    // dense Steam v5 table before using an engine capability.
    struct AddressTable : REL::IDDB
    {
        static std::span<const std::uint32_t> Offsets()
        {
            using View = std::span<std::uint32_t> (REL::IDDB::*)() const noexcept;
            const auto view = static_cast<View>(&AddressTable::get_id2offset<std::uint32_t>);
            return (REL::IDDB::GetSingleton()->*view)();
        }

        static std::uint32_t Offset(std::size_t id)
        {
            const auto offsets = Offsets();
            return id < offsets.size() ? offsets[id] : 0;
        }
    };
}
