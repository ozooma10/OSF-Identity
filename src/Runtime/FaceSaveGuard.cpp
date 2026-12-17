#include "FaceSaveGuard.h"
#include "Util/Log.h"
#include "Util/Performance.h"
#include "GeneratedFaceFlags.h"
#include "IdentityService.h"
#include "Integration/SettingsBridge.h"
#include "NpcPreviewStage.h"
#include "OverlayRuntime.h"

#include <REL/THook.h>
#include <REX/TScopeExit.h>

#include <mutex>
#include <optional>

namespace Runtime
{
    namespace
    {
        GeneratedFaceFlags flags;
        std::mutex flagMutex;
        std::atomic<bool> saving{};

        void Write(RE::TESNPC& target, bool value) noexcept
        {
            auto& bits = target.actorData.actorBaseFlags;
            bits = static_cast<RE::ACTOR_BASE_DATA::Flag>(GeneratedFaceFlags::With(bits.underlying(), value));
        }

        bool Exchange(std::uint32_t id, std::uintptr_t token, bool expected, bool value) noexcept
        {
            auto* npc = RE::TESForm::LookupByID<RE::TESNPC>(id);
            if (!npc || reinterpret_cast<std::uintptr_t>(npc) != token ||
                GeneratedFaceFlags::Read(npc->actorData.actorBaseFlags.underlying()) != expected) {
                return false;
            }
            Write(*npc, value);
            return true;
        }

        // Steam 1.16.244.0: all save callers (including the silent request
        // path without a begin event) converge on 98622. Its sole call at
        // +CD passes manager, file context, slot and flags to 98623, which
        // runs the actual save before the manager closes the file.
        using Save = bool(RE::BGSSaveLoadManager*, void*, std::int32_t, std::uint32_t);
        bool SaveThunk(RE::BGSSaveLoadManager* manager, void* file, std::int32_t slot, std::uint32_t options) noexcept;

        std::optional<REL::THook<Save>>& SaveHookSlot()
        {
            // Construct FHookStore before the function-local hook slot so static
            // teardown unregisters the hook while the store is still alive.
            (void)REL::FHookStore::GetSingleton();
            static std::optional<REL::THook<Save>> hook;
            return hook;
        }

        bool SaveThunk(RE::BGSSaveLoadManager* manager, void* file, std::int32_t slot, std::uint32_t options) noexcept
        {
            try {
                [[maybe_unused]] std::size_t count{};
                {
                    IDENTITY_SCOPE("save.suspend", 0);
                    const std::scoped_lock lock{ flagMutex };
                    saving.store(true, std::memory_order_release);
                    count = flags.Begin(Exchange);
                }
                IDENTITY_DEBUG("[FaceSaveGuard] suspended {} live face flags", count);

                const REX::TScopeExit restoreFlags{ [&]() noexcept {
                    try {
                        [[maybe_unused]] std::size_t restored{};
                        {
                            IDENTITY_SCOPE("save.restore", 0);
                            const std::scoped_lock lock{ flagMutex };
                            restored = flags.End(Exchange);
                            saving.store(flags.Saving(), std::memory_order_release);
                        }
                        IDENTITY_DEBUG("[FaceSaveGuard] restored {} live face flags", restored);
                    } catch (...) {
                        const std::scoped_lock lock{ flagMutex };
                        saving.store(flags.Saving(), std::memory_order_release);
                    }
                } };

                auto& slotHook = SaveHookSlot();
                if (!slotHook) {
                    REX::ERROR("[FaceSaveGuard] save hook slot unavailable during SaveThunk");
                    return false;
                }
                return IDENTITY_TIME("engine.save", 0, (*slotHook)(manager, file, slot, options));
            } catch (...) {
                REX::ERROR("[FaceSaveGuard] exception caught inside SaveThunk");
                return false;
            }
        }

        class ResetSink final : public RE::BSTEventSink<RE::GameResetEvent>
        {
        public:
            RE::BSEventNotifyControl ProcessEvent(const RE::GameResetEvent&, RE::BSTEventSource<RE::GameResetEvent>*) noexcept override
            {
                try {
                    // FF IDs can be reused across worlds, even at the same address.
                    // Reset can arrive off-thread. Touch only plugin-owned state.
                    GetOverlayRuntime().OnWorldEvent(OverlayPlan::Transition::Reset);
                    GetIdentityService().OnWorldReset();
                    NpcPreviewStage::Get().OnWorldReset();
                    Integration::CancelPendingSettingsHandoff();
                } catch (...) {
                    REX::ERROR("[FaceSaveGuard] exception during GameResetEvent");
                }
                return RE::BSEventNotifyControl::kContinue;
            }
        };

        class LoadSink final : public RE::BSTEventSink<RE::SaveLoadEvent>,
                               public RE::BSTEventSink<RE::TESLoadGameEvent>
        {
        public:
            RE::BSEventNotifyControl ProcessEvent(const RE::SaveLoadEvent& event,
                RE::BSTEventSource<RE::SaveLoadEvent>*) noexcept override
            {
                try {
                    using Op = RE::SaveLoadEvent::OpType;
                    using Status = RE::SaveLoadEvent::Status;
                    using T = OverlayPlan::Transition;
                    if (event.opType == Op::kQuickload || event.opType == Op::kLoad ||
                        event.opType == Op::kLoadMostRecent || event.opType == Op::kLoadNamedFile) {
                        auto& runtime = GetOverlayRuntime();
                        if (event.status == Status::kBegin) {
                            NpcPreviewStage::Get().OnWorldLoadState(true);
                            runtime.OnWorldEvent(T::BeginLoad);
                        } else if (event.status == Status::kLoadSucceeded) {
                            runtime.OnWorldEvent(T::Loaded);
                            NpcPreviewStage::Get().OnWorldLoadState(false);
                        } else if (event.status == Status::kFailed || event.status == Status::kLoadDispatchRefused) {
                            runtime.OnWorldEvent(T::Refused);
                            NpcPreviewStage::Get().OnWorldLoadState(false);
                        }
                    }
                } catch (...) {
                    REX::ERROR("[FaceSaveGuard] exception during SaveLoadEvent");
                }
                return RE::BSEventNotifyControl::kContinue;
            }

            RE::BSEventNotifyControl ProcessEvent(const RE::TESLoadGameEvent&,
                RE::BSTEventSource<RE::TESLoadGameEvent>*) noexcept override
            {
                try {
                    GetOverlayRuntime().OnWorldEvent(OverlayPlan::Transition::Loaded);
                    NpcPreviewStage::Get().OnWorldLoadState(false);
                } catch (...) {
                    REX::ERROR("[FaceSaveGuard] exception during TESLoadGameEvent");
                }
                return RE::BSEventNotifyControl::kContinue;
            }
        };

    }

    bool InstallFaceSaveGuard()
    {
        auto* resetSource = RE::GameResetEvent::GetEventSource();
        auto* saveLoadSource = RE::SaveLoadEvent::GetEventSource();
        auto* loadGameSource = RE::TESLoadGameEvent::GetEventSource();
        if (!resetSource || !saveLoadSource || !loadGameSource) {
            REX::ERROR("[FaceSaveGuard] lifecycle event source unavailable (reset={} saveLoad={} loadGame={})",
                resetSource != nullptr, saveLoadSource != nullptr, loadGameSource != nullptr);
            return false;
        }

        auto& slotHook = SaveHookSlot();
        if (!slotHook) {
            slotHook.emplace("[FaceSaveGuard] Save", RE::ID::BGSSaveLoadManager::SaveGame, 0xCD, &SaveThunk);
            if (!slotHook->Init() || !slotHook->Enable()) {
                slotHook.reset();
                return false;
            }
        }

        static ResetSink reset;
        static LoadSink load;
        resetSource->RegisterSink(&reset);
        saveLoadSource->RegisterSink(&load);
        loadGameSource->RegisterSink(&load);
        return true;
    }

    void ForgetGeneratedFaces()
    {
        const std::scoped_lock lock{ flagMutex };
        flags.ForgetGenerated();
    }

    bool FaceSaveInProgress() noexcept
    {
        return saving.load(std::memory_order_acquire);
    }

    void SetGeneratedFace(RE::TESNPC& target, bool before, bool desired)
    {
        const std::scoped_lock lock{ flagMutex };
        const auto value = flags.Set(target.GetFormID(), reinterpret_cast<std::uintptr_t>(&target), before, desired);
        Write(target, value);
    }
}
