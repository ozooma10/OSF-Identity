#pragma once

#include <cstdint>

namespace UI
{
    inline constexpr char kIdentityManagerMenuName[] = "OSFIdentityManagerMenu";
    inline constexpr char kOpenManagerActionId[] = "openManager";

    // Keyboard virtual-key codes intercepted in IdentityManagerMenu before
    // BasicMenuNav maps E to Accept (or forwards raw Activate as Enter).
    [[nodiscard]] constexpr bool IsKeyboardTabSwitchKeyCode(const std::int32_t a_keyCode) noexcept
    {
        return a_keyCode == 'Q' || a_keyCode == 'E';
    }

    void RegisterIdentityManagerMenu();
}
