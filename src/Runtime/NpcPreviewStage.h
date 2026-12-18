#pragma once

#include "Portrait.h"
#include "RE/B/BSFixedString.h"
#include "RE/N/NiPoint.h"

#include <atomic>
#include <cstdint>

namespace RE
{
    class IMenu;
    class MenuPaperDoll;
    class NiAVObject;

    namespace BSMenu3D
    {
        class Scene;
    }
}

namespace Runtime
{
    // Renders any TESNPC as a live 3D bust/portrait inside OSFIdentityManagerMenu using
    // Starfield's MenuPaperDoll / BSMenu3D pipeline (chains with OSF Bestiary's detours).
    class NpcPreviewStage
    {
    public:
        [[nodiscard]] static NpcPreviewStage& Get() noexcept;

        // Call once from kPostLoad, before data and cell worker threads start.
        static void InstallHooks();

        // Requests a TESNPC FormID for 3D portrait preview (0 clears).
        void SelectNpc(std::uint32_t npcFormID, bool forceReload = false);

        // User orbit (yaw, vertical pitch) and zoom deltas from mouse drag / wheel / gamepad stick.
        void ApplyOrbitDelta(float deltaYaw, float deltaPitch, float deltaZoom);
        void Clear();

        // Drives MenuPaperDoll construction, scene attachment, and portrait camera framing.
        // Call from IdentityManagerMenu::Unk_0B().
        void Tick(RE::IMenu& menu);

        // Immediately detaches the BSMenu3D::Scene from menu and destroys the live doll.
        void DetachAndClear(RE::IMenu& menu);

        // World lifecycle notifications from FaceSaveGuard (may arrive off the UI thread).
        void OnWorldReset() noexcept;
        void OnWorldLoadState(bool loading) noexcept;

        [[nodiscard]] PreviewStageState State() const noexcept { return m_stageState.load(std::memory_order_acquire); }

    private:
        [[nodiscard]] bool SpawnDoll(RE::IMenu& menu, std::uint32_t npcFormID, std::uint64_t revision);
        void DestroyDoll(RE::IMenu& menu);
        void UpdateCameraFraming(RE::BSMenu3D::Scene& scene, RE::NiAVObject& data3D, Portrait::Clock::duration elapsed);

        std::atomic<std::uint32_t> m_desiredFormID{ 0 };
        std::atomic<std::uint64_t> m_desiredRevision{ 0 };
        std::atomic<Portrait::Clock::time_point> m_selectedAt{};
        std::atomic<float> m_yawOffset{ 0.0f };
        std::atomic<float> m_pitchOffset{ 0.0f };
        std::atomic<float> m_zoomOffset{ 0.0f };
        std::atomic<std::uint64_t> m_worldGeneration{ 0 };
        std::atomic<bool> m_worldLoading{ false };
        std::atomic<PreviewStageState> m_stageState{ PreviewStageState::kIdle };

        // UI-thread-only live doll state
        RE::IMenu* m_ownerMenu{ nullptr };
        RE::MenuPaperDoll* m_doll{ nullptr };
        std::uint32_t m_spawnedFormID{ 0 };
        std::uint64_t m_spawnedRevision{ 0 };
        std::uint64_t m_spawnedWorldGen{ 0 };
        std::uint32_t m_failedFormID{ 0 };
        std::uint64_t m_failedRevision{ 0 };
        Portrait m_portrait;
        RE::BSFixedString m_sceneName;

        // Portrait camera framing state (UI thread only)
        bool m_capturedDefaultCam{ false };
        RE::NiPoint3 m_baseHorizFwd{ 0.0f, -1.0f, 0.0f };
        RE::NiPoint3 m_camForward{ 0.0f, -1.0f, 0.0f };
        RE::NiPoint3 m_camUp{ 0.0f, 0.0f, 1.0f };
        RE::NiPoint3 m_camRight{ -1.0f, 0.0f, 0.0f };
        bool m_hasLatchedAnchor{ false };
        RE::NiPoint3 m_frameCenter{ 0.0f, 0.0f, 0.95f };
        float m_headFocusZ{ 1.56f };
        float m_frameRadius{ 1.00f };
        bool m_cameraApplied{ false };
        float m_cachedPitch{ 0.0f };
        float m_cachedZoom{ 0.0f };
        float m_cachedZoomScale{ 1.0f };
        float m_cachedTanHalfX{ 0.0f };
        float m_cachedTanHalfY{ 0.0f };
        float m_appliedNear{ 0.0f };
        RE::NiPoint3 m_appliedCamPos{ 0.0f, 0.0f, 0.0f };
    };
}
