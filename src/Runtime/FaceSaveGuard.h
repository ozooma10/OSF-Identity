#pragma once

namespace Runtime
{
    [[nodiscard]] bool InstallFaceSaveGuard();
    [[nodiscard]] bool FaceSaveInProgress() noexcept;
    void SetGeneratedFace(RE::TESNPC& target, bool before, bool desired);
}
