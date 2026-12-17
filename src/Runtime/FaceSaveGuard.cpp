#include "FaceSaveGuard.h"
#include "Util/AddressTable.h"
#include "Util/Log.h"
#include "Util/Performance.h"
#include "GeneratedFaceFlags.h"
#include "IdentityService.h"
#include "Integration/SettingsBridge.h"
#include "NpcPreviewStage.h"
#include "OverlayRuntime.h"

#include <REL/FHookStore.h>
#include <REL/THook.h>

#include <cstring>
#include <mutex>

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
            try {
                auto* npc = RE::TESForm::LookupByID<RE::TESNPC>(id);
                if (!npc || reinterpret_cast<std::uintptr_t>(npc) != token ||
                    GeneratedFaceFlags::Read(npc->actorData.actorBaseFlags.underlying()) != expected) {
                    return false;
                }
                Write(*npc, value);
                return true;
            } catch (...) {
                REX::ERROR("[FaceSaveGuard] failed to resolve base=0x{:08X}", id);
                return false;
            }
        }

        // Steam 1.16.244.0: all save callers (including the silent request
        // path without a begin event) converge on 98622. Its sole call at
        // +CD passes manager, file context, slot and flags to 98623, which
        // runs the actual save before the manager closes the file.
        using Save = bool(RE::BGSSaveLoadManager*, void*, std::int32_t, std::uint32_t);
        std::optional<REL::THook<Save>>& SaveHook()
        {
            (void)REL::FHookStore::GetSingleton();
            static std::optional<REL::THook<Save>> hook;
            return hook;
        }

        struct RestoreAfterSave
        {
            ~RestoreAfterSave() noexcept
            {
                try {
                    IDENTITY_SCOPE("save.restore", 0);
                    [[maybe_unused]] std::size_t restored{};
                    {
                        const std::scoped_lock lock{ flagMutex };
                        restored = flags.End(Exchange);
                        saving.store(flags.Saving(), std::memory_order_release);
                    }
                    IDENTITY_DEBUG("[FaceSaveGuard] restored {} live face flags", restored);
                } catch (...) {
                    REX::ERROR("[FaceSaveGuard] could not resume face overrides");
                }
            }
        };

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
                const RestoreAfterSave restore{};
                IDENTITY_DEBUG("[FaceSaveGuard] suspended {} live face flags", count);
                return IDENTITY_TIME("engine.save", 0, (*SaveHook())(manager, file, slot, options));
            } catch (...) {
                REX::ERROR("[FaceSaveGuard] save dispatch threw");
                return false;
            }
        }

        struct GameResetEvent { bool fullReset; };
        class ResetSink final : public RE::BSTEventSink<GameResetEvent>
        {
        public:
            RE::BSEventNotifyControl ProcessEvent(const GameResetEvent&, RE::BSTEventSource<GameResetEvent>*) noexcept override
            {
                // FF IDs can be reused across worlds, even at the same address.
                // Reset can arrive off-thread. Touch only plugin-owned state.
                GetOverlayRuntime().OnWorldEvent(OverlayPlan::Transition::Reset);
                GetIdentityService().OnWorldReset();
                NpcPreviewStage::Get().OnWorldReset();
                Integration::CancelPendingSettingsHandoff();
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
                return RE::BSEventNotifyControl::kContinue;
            }

            RE::BSEventNotifyControl ProcessEvent(const RE::TESLoadGameEvent&,
                RE::BSTEventSource<RE::TESLoadGameEvent>*) noexcept override
            {
                GetOverlayRuntime().OnWorldEvent(OverlayPlan::Transition::Loaded);
                NpcPreviewStage::Get().OnWorldLoadState(false);
                return RE::BSEventNotifyControl::kContinue;
            }
        };

    }

    bool InstallFaceSaveGuard()
    {
        using Util::AddressTable;
        // Replacing an installed THook would chain the thunk to itself.
        auto& hook = SaveHook();
        if (hook) {
            return hook->GetEnabled();
        }

        constexpr REL::ID manager{ 98622 };
        constexpr std::ptrdiff_t dispatch = 0xCD;
        const auto module = REX::FModule::GetExecutingModule();
        if (module.GetFileVersion() != REL::Version{ 1, 16, 244, 0 } ||
            AddressTable::Offset(manager.id()) != 0x183C590 || AddressTable::Offset(98623) != 0x183C830 ||
            AddressTable::Offset(44957) != 0x51A7A0 ||
            AddressTable::Offset(99638) != 0x18A2BB0 || AddressTable::Offset(939772) != 0x61EFD00 ||
            AddressTable::Offset(450695) != 0x4CB2DA8 ||
            AddressTable::Offset(RE::ID::SaveLoadEvent::GetEventSource.id()) != 0x12EDC50 ||
            AddressTable::Offset(939107) != 0x61EEA40 || AddressTable::Offset(433957) != 0x4C448D0 ||
            AddressTable::Offset(RE::ID::TESLoadGameEvent::GetEventSource.id()) != 0xB9A260 ||
            AddressTable::Offset(838425) != 0x5978080 || AddressTable::Offset(413741) != 0x4B98070) {
            REX::ERROR("[FaceSaveGuard] unverified save or reset bindings for this runtime and Address Library");
            return false;
        }

        // Verify the argument setup, not the live branch destination. THook
        // chains to the current callee even when another plugin got here first.
        constexpr std::uint8_t args[]{ 0x45, 0x8B, 0xCE, 0x45, 0x8B, 0xC7, 0x48, 0x8B, 0xD0, 0x48, 0x8B, 0xCF };
        const auto* site = reinterpret_cast<const std::uint8_t*>(manager.address() + dispatch);
        if (*site != 0xE8 || std::memcmp(site - sizeof(args), args, sizeof(args)) != 0) {
            REX::ERROR("[FaceSaveGuard] unsupported save call site at 98622+0xCD");
            return false;
        }
        using Source = RE::BSTEventSource<GameResetEvent>;
        REL::Relocation<Source* (*)()> getReset{ REL::ID(99638) };
        auto* reset = getReset();
        if (reinterpret_cast<std::uintptr_t>(reset) != REL::ID(939772).address() ||
            *reinterpret_cast<const std::uintptr_t*>(reset) != REL::ID(450695).address()) {
            REX::ERROR("[FaceSaveGuard] unexpected GameResetEvent source");
            return false;
        }
        auto* requests = RE::SaveLoadEvent::GetEventSource();
        auto* complete = RE::TESLoadGameEvent::GetEventSource();
        if (reinterpret_cast<std::uintptr_t>(requests) != REL::ID(939107).address() ||
            *reinterpret_cast<const std::uintptr_t*>(requests) != REL::ID(433957).address() ||
            reinterpret_cast<std::uintptr_t>(complete) != REL::ID(838425).address() ||
            *reinterpret_cast<const std::uintptr_t*>(complete) != REL::ID(413741).address()) {
            REX::ERROR("[FaceSaveGuard] unexpected load event source");
            return false;
        }
        static ResetSink sink;
        static LoadSink load;
        try {
            hook.emplace("[FaceSaveGuard] Save", manager, dispatch, &SaveThunk);
            if (hook->Init() && hook->Enable()) {
                reset->RegisterSink(&sink);
                requests->RegisterSink(&load);
                complete->RegisterSink(&load);
                return true;
            }
        } catch (...) {
            if (hook && hook->GetEnabled()) {
                hook->Disable();
            }
            hook.reset();
            throw;
        }
        hook.reset();
        return false;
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
