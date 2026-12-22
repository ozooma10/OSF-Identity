#pragma once

namespace Runtime
{
    struct FaceTextureComposite;

    enum class FaceTextureRetainResult
    {
        kRetained,
        kSuperseded,
        kMissingTexture
    };

    [[nodiscard]] bool NeedsFaceTextureComposite(const RE::TESNPC* npc) noexcept;

    // Call everything below from a NativeMainThreadQueue task.
    // The output is process-lifetime once submission starts. Render-graph work and FaceDB publication retain resources beyond the initiating task.
    [[nodiscard]] FaceTextureComposite* CreateFaceTextureComposite();
    void DestroyUnstartedFaceTextureComposite(FaceTextureComposite* composite) noexcept;

    [[nodiscard]] bool CanSubmitFaceTextureComposite() noexcept;
    [[nodiscard]] bool StartFaceTextureComposite(FaceTextureComposite* composite, RE::TESNPC* npc) noexcept;
    [[nodiscard]] bool IsFaceTextureCompositeReady(FaceTextureComposite* composite) noexcept;
    [[nodiscard]] bool FinalizeFaceTextureComposite(FaceTextureComposite* composite) noexcept;
    [[nodiscard]] bool IsFaceTexturePublicationReady(const FaceTextureComposite* composite) noexcept;
    [[nodiscard]] FaceTextureRetainResult RetainFaceTextures(FaceTextureComposite* output, std::uint32_t id);
    void ReleaseRetainedFaceTextures(std::uint32_t id) noexcept;
    void ReleaseAllRetainedFaceTextures() noexcept;
    [[nodiscard]] RE::NiPointer<RE::NiAVObject> FindFaceGeometry(RE::Actor& actor, RE::TESNPC& base);
    [[nodiscard]] bool BindFaceTextures(std::uint32_t id, RE::NiAVObject& geometry);
}
