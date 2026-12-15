#pragma once

// The required-ID accessor in this CommonLib pin terminates on a missing
// entry. Reject unknown test runtimes before resolving engine addresses.
struct TestBindings : REL::IDDB
{
    static bool Supported(std::initializer_list<std::pair<std::size_t, std::uint32_t>> required)
    {
        using View = std::span<std::uint32_t> (REL::IDDB::*)() const noexcept;
        const auto view = static_cast<View>(&TestBindings::get_id2offset<std::uint32_t>);
        auto offsets = (REL::IDDB::GetSingleton()->*view)();
        for (const auto& [id, rva] : required) {
            if (id >= offsets.size() || !rva || offsets[id] != rva) return false;
        }
        return true;
    }
};
