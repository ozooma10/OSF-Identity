#pragma once

#include <cstddef>
#include <cstdint>
#include <unordered_map>

namespace Runtime
{
    // Track only overrides that actually differ from the pre-Identity bit.
    // The token is compared against a *fresh* lookup, never dereferenced.
    class GeneratedFaceFlags
    {
    public:
        static constexpr std::uint32_t kMask = 0x8000;

        [[nodiscard]] static constexpr bool Read(std::uint32_t flags) noexcept
        {
            return (flags & kMask) != 0;
        }

        [[nodiscard]] static constexpr std::uint32_t With(std::uint32_t flags, bool enabled) noexcept
        {
            return enabled ? flags | kMask : flags & ~kMask;
        }

        // A second enable (e.g. publication followed by actor refresh) must
        // not replace the original value with our own override.
        [[nodiscard]] bool Set(std::uint32_t id, std::uintptr_t token, bool before, bool desired)
        {
            const auto found = entries.find(id);
            if (found != entries.end() && found->second.token == token) {
                before = found->second.original;
            }
            if (before != desired) {
                entries.insert_or_assign(id, Entry{ token, before });
            } else if (found != entries.end()) {
                entries.erase(found);
            }
            return depth ? before : desired;
        }

        // Both directions change the bit only while it still has our expected
        // value. A rejected write retires the record, including on ID reuse.
        template <class Exchange>
        std::size_t Begin(Exchange exchange) noexcept
        {
            return depth++ == 0 ? Change(true, exchange) : 0;
        }

        template <class Exchange>
        std::size_t End(Exchange exchange) noexcept
        {
            return depth && --depth == 0 ? Change(false, exchange) : 0;
        }

        void ForgetGenerated() noexcept
        {
            std::erase_if(entries, [](const auto& pair) { return (pair.first >> 24) == 0xFF; });
        }

        [[nodiscard]] bool Saving() const noexcept { return depth != 0; }

    private:
        struct Entry
        {
            std::uintptr_t token;
            bool original;
        };

        template <class Exchange>
        std::size_t Change(bool suspend, Exchange exchange) noexcept
        {
            for (auto it = entries.begin(); it != entries.end();) {
                const auto& entry = it->second;
                const bool value = suspend ? entry.original : !entry.original;
                if (exchange(it->first, entry.token, !value, value)) {
                    ++it;
                } else {
                    it = entries.erase(it);
                }
            }
            return entries.size();
        }

        std::unordered_map<std::uint32_t, Entry> entries;
        std::size_t depth{};
    };
}
