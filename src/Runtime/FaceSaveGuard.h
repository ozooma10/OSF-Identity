#pragma once

namespace Runtime
{
    [[nodiscard]] bool InstallFaceSaveGuard();
    [[nodiscard]] bool FaceSaveInProgress() noexcept;
    void ForgetGeneratedFaces();
    void SetGeneratedFace(RE::TESNPC& target, bool before, bool desired);
}
