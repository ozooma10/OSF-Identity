#pragma once

namespace Runtime
{
    [[nodiscard]] constexpr bool IsLoadOperation(RE::SaveLoadEvent::OpType operation) noexcept
    {
        using enum RE::SaveLoadEvent::OpType;
        return operation == kQuickload || operation == kLoad || operation == kLoadMostRecent || operation == kLoadNamedFile;
    }

    [[nodiscard]] bool InstallFaceSaveGuard();
    [[nodiscard]] bool FaceSaveInProgress() noexcept;
    void ForgetGeneratedFaces();
    void SetGeneratedFace(RE::TESNPC& target, bool before, bool desired);
}
