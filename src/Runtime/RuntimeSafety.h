#pragma once

#include <string_view>

namespace Runtime
{
    [[nodiscard]] bool IsRuntimeOperational();
    void KillRuntime(std::string_view a_reason);
}
