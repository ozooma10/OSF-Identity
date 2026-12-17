#pragma once

namespace Runtime
{
    struct FaceTextureComposite;

    [[nodiscard]] bool NeedsFaceTextureComposite(const RE::TESNPC* a_npc) noexcept;

    // Call everything below from a NativeMainThreadQueue task.
    // The output is process-lifetime once submission starts. Render-graph work and FaceDB publication retain resources beyond the initiating task.
    [[nodiscard]] FaceTextureComposite* CreateFaceTextureComposite();
    void DestroyUnstartedFaceTextureComposite(FaceTextureComposite* a_composite) noexcept;

    [[nodiscard]] bool StartFaceTextureComposite(FaceTextureComposite* a_composite, RE::TESNPC* a_npc) noexcept;
    [[nodiscard]] bool IsFaceTextureCompositeReady(FaceTextureComposite* a_composite) noexcept;
    [[nodiscard]] bool FinalizeFaceTextureComposite(FaceTextureComposite* a_composite) noexcept;
    [[nodiscard]] bool WasFaceTextureUpdateConsumed(const FaceTextureComposite* a_composite) noexcept;
    [[nodiscard]] bool IsFaceTexturePublicationIdle() noexcept;
    [[nodiscard]] bool RetainFaceTextures(FaceTextureComposite* output, std::uint32_t id);
    void ReleaseRetainedFaceTextures(std::uint32_t id) noexcept;
    void ReleaseAllRetainedFaceTextures() noexcept;
    [[nodiscard]] RE::NiPointer<RE::NiAVObject> FindFaceGeometry(RE::Actor& actor, RE::TESNPC& base);
    [[nodiscard]] bool BindFaceTextures(std::uint32_t id, RE::NiAVObject& geometry);
}
