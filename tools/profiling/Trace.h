#pragma once

#include <cstdint>

namespace IdentityPerf
{
    using Tick = std::int64_t;
    using ID = std::uint32_t;
    bool Start() noexcept;
    Tick Now() noexcept;
    void SetGeneration(ID value) noexcept;
    void QueueWait(Tick start, ID subject, std::uint64_t serial) noexcept;

    class Scope
    {
    public:
        Scope(const char* label, ID subject, std::uint64_t serial = 0) noexcept;
        ~Scope() noexcept;
        Scope(const Scope&) = delete;
        Scope& operator=(const Scope&) = delete;
    private:
        Scope* parent;
        const char* name;
        ID base, generation;
        std::uint64_t ticket;
        Tick begin, children{};
    };

    template <class Fn>
    auto Measure(const char* label, ID subject, Fn&& fn)
    {
        Scope sample{ label, subject };
        return fn();
    }
}
