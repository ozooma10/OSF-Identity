#pragma once

#include "RE/B/BSFixedString.h"
#include "RE/N/NiPoint.h"

#include <atomic>
#include <cstdint>

namespace RE
{
    class IMenu;
}

namespace Runtime
{
    enum class PreviewStageState : std::uint8_t
    {
        kUnavailable = 0,
        kIdle = 1,
        kLoading = 2,
        kReady = 3,
        kFailed = 4
    };

    // Renders any TESNPC as a live 3D bust/portrait inside OSFIdentityManagerMenu using
    // Starfield's MenuPaperDoll / BSMenu3D pipeline (1.16.244, chain-safe with OSF Bestiary).
    class NpcPreviewStage
    {
    public:
        [[nodiscard]] static NpcPreviewStage& Get() noexcept;

        bool Initialize();
        [[nodiscard]] bool IsAvailable() const noexcept { return m_ready; }

        // Requests a TESNPC FormID for 3D portrait preview (0 clears).
        void SelectNpc(std::uint32_t a_npcFormID, bool a_forceReload = false);

        // User orbit (yaw, vertical pitch) and zoom deltas from mouse drag / wheel / gamepad stick.
        void ApplyOrbitDelta(float a_deltaYaw, float a_deltaPitch, float a_deltaZoom);
        void ResetView();
        void Clear();

        // Drives MenuPaperDoll construction, scene attachment, and portrait camera framing.
        // Call from IdentityManagerMenu::Unk_0B().
        void Tick(RE::IMenu* a_menu);

        // Immediately detaches the BSMenu3D::Scene from a_menu and destroys the live doll.
        void DetachAndClear(RE::IMenu* a_menu);

        // World lifecycle notifications from FaceSaveGuard (may arrive off the UI thread).
        void OnWorldReset() noexcept;
        void OnWorldLoadState(bool a_loading) noexcept;

        [[nodiscard]] PreviewStageState State() const noexcept { return m_stageState.load(std::memory_order_acquire); }
        [[nodiscard]] std::uint32_t ActiveFormID() const noexcept { return m_desiredFormID.load(std::memory_order_acquire); }

    private:
        void SpawnDoll(RE::IMenu* a_menu, std::uint32_t a_npcFormID);
        void DestroyDoll(RE::IMenu* a_menu, bool a_clearAttachedScenes = true);
        void UpdateCameraFraming(std::uintptr_t a_sceneAddr, std::uintptr_t a_data3DAddr, std::uint64_t a_nowMs);

        static void CreateMenuActorThunk(std::uintptr_t a_doll);
        static void InitFromNpcThunk(std::uintptr_t a_actor, std::uintptr_t a_npc, std::uint8_t a_arg3);
        static void CopyInventoryThunk(std::uintptr_t a_doll);
        static bool ShouldAttachRefInCellThunk(std::uintptr_t a_cell, std::uintptr_t a_refr);

        bool m_ready{ false };

        std::atomic<std::uint32_t> m_desiredFormID{ 0 };
        std::atomic<std::uint64_t> m_desiredRevision{ 0 };
        std::atomic<std::uint64_t> m_selectTickMs{ 0 };
        std::atomic<float> m_yawOffset{ 0.0f };
        std::atomic<float> m_pitchOffset{ 0.0f };
        std::atomic<float> m_zoomOffset{ 0.0f };
        std::atomic<std::uint64_t> m_worldGeneration{ 0 };
        std::atomic<bool> m_worldLoading{ false };
        std::atomic<PreviewStageState> m_stageState{ PreviewStageState::kUnavailable };

        // UI-thread-only live doll state
        RE::IMenu* m_attachedMenu{ nullptr };
        std::uintptr_t m_doll{ 0 };
        std::uint32_t m_spawnedFormID{ 0 };
        std::uint64_t m_spawnedRevision{ 0 };
        std::uint64_t m_spawnedWorldGen{ 0 };
        std::uint32_t m_failedFormID{ 0 };
        std::uint64_t m_failedRevision{ 0 };
        std::uint8_t m_lastDollState{ 0xFF };
        bool m_sceneAttached{ false };
        std::uint64_t m_state1StartMs{ 0 };
        std::uint64_t m_state2StartMs{ 0 };
        std::uint64_t m_state2Data3DStartMs{ 0 };
        std::uint64_t m_state3StartMs{ 0 };
        std::uint64_t m_apparelWaitStartMs{ 0 };
        bool m_nudgedState2{ false };
        bool m_hairRecoveryAttempted{ false };
        bool m_loggedStageReady{ false };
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
