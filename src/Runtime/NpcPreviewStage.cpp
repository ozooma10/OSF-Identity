#include "NpcPreviewStage.h"

#include "Util/Log.h"

#include "RE/A/Actor.h"
#include "RE/A/ActorEquipManager.h"
#include "RE/B/BGSDefaultObject.h"
#include "RE/B/BGSHeadPart.h"
#include "RE/B/BGSInventoryItem.h"
#include "RE/B/BGSInventoryList.h"
#include "RE/B/BGSKeyword.h"
#include "RE/B/BGSObjectInstance.h"
#include "RE/B/BGSOutfit.h"
#include "RE/B/BSMenu3D.h"
#include "RE/I/IMenu.h"
#include "RE/M/MenuPaperDoll.h"
#include "RE/N/NiAVObject.h"
#include "RE/N/NiCamera.h"
#include "RE/N/NiNode.h"
#include "RE/N/NiUpdateData.h"
#include "RE/P/PlayerCharacter.h"
#include "RE/T/TESBoundObject.h"
#include "RE/T/TESForm.h"
#include "RE/T/TESNPC.h"
#include "RE/T/TESObjectARMO.h"
#include "RE/T/TESObjectCELL.h"
#include "RE/T/TESObjectREFR.h"
#include "REL/ASM.h"
#include "REL/Relocation.h"
#include "REL/Trampoline.h"
#include "REL/Utility.h"
#include "REX/TScopeExit.h"

#include <Windows.h>
#undef near
#undef far

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <numbers>
#include <string>
#include <string_view>
#include <vector>

namespace Runtime
{
    namespace
    {
        // Entry detour. StolenBytes must cover whole position-independent instructions.
        // An entry that is already a JMP5 (0xE9) or JMP6/JMP14 (0xFF 0x25) belongs to
        // another mod (e.g. OSF Bestiary): chain to it cleanly without copying RIP-relative bytes.
        [[nodiscard]] bool CanInstallDetour(const REL::ID a_target, const std::size_t a_stolenBytes) noexcept
        {
            const auto target = a_target.address();
            if (target == 0) {
                return false;
            }
            const auto* bytes = reinterpret_cast<const std::uint8_t*>(target);
            if (bytes[0] == 0xE9 || (bytes[0] == 0xFF && bytes[1] == 0x25)) {
                return true;
            }
            // Refuse to steal a relative CALL/JMP opcode at entry that cannot be relocated verbatim.
            if (bytes[0] == 0xE8 || bytes[0] == 0xEB) {
                return false;
            }
            return a_stolenBytes >= sizeof(REL::ASM::JMP5);
        }

        template <std::size_t StolenBytes, class Fn>
        bool InstallDetour(const REL::ID a_target, Fn a_thunk, Fn& a_original)
        {
            static_assert(StolenBytes >= sizeof(REL::ASM::JMP5));
            const auto target = a_target.address();
            if (!CanInstallDetour(a_target, StolenBytes)) {
                return false;
            }
            auto& trampoline = REL::GetTrampoline();
            const auto* bytes = reinterpret_cast<const std::uint8_t*>(target);
            if (bytes[0] == 0xE9) {
                a_original = reinterpret_cast<Fn>(REL::ASM::JMP5::TARGET(target));
            } else if (bytes[0] == 0xFF && bytes[1] == 0x25) {
                std::int32_t disp = 0;
                std::memcpy(&disp, bytes + 2, sizeof(disp));
                const auto slotAddr = static_cast<std::uintptr_t>(
                    static_cast<std::intptr_t>(target + 6) + static_cast<std::intptr_t>(disp));
                std::uintptr_t chained = 0;
                std::memcpy(&chained, reinterpret_cast<const void*>(slotAddr), sizeof(chained));
                if (chained == 0) {
                    return false;
                }
                a_original = reinterpret_cast<Fn>(chained);
            } else {
                constexpr std::size_t kGatewaySize = StolenBytes + sizeof(REL::ASM::JMP14);
                auto* gateway = static_cast<std::byte*>(trampoline.allocate(kGatewaySize));
                const REL::ASM::JMP14 jumpBack{ target + StolenBytes };
                std::memcpy(gateway, reinterpret_cast<const void*>(target), StolenBytes);
                std::memcpy(gateway + StolenBytes, &jumpBack, sizeof(jumpBack));
                ::FlushInstructionCache(::GetCurrentProcess(), gateway, kGatewaySize);
                a_original = reinterpret_cast<Fn>(gateway);
            }
            trampoline.write_jmp<5>(target, a_thunk);
            ::FlushInstructionCache(::GetCurrentProcess(), reinterpret_cast<const void*>(target), sizeof(REL::ASM::JMP5));
            return true;
        }

        std::atomic<bool> g_hooksReady{ false };

        // MenuActor 5-bit apparel visibility mask (ActorShouldShow*_DO:
        // 0x01=Spacesuit, 0x02=Helmet, 0x04=Pack, 0x08=ApparelBody, 0x10=ApparelHead).
        // CreateMenuActor zeroes visibleApparelMask/requestedApparelMask to 0, which
        // causes ApplyApparelVisibility to cull ALL worn body armor/clothes unless a
        // nonzero mask is requested.
        constexpr std::uint32_t kApparelMaskCasualBody = 0x08u;     // clothes without hat
        constexpr std::uint32_t kApparelMaskSpacesuitBody = 0x05u;  // spacesuit + pack without helmet
        constexpr std::uint64_t kMaxApparelMaskWaitMs = 500;
        // High bits 35..37 are body/hand/face skin pieces (never strip as headwear).
        constexpr std::uint64_t kSkinBipedMask = (1ull << 35) | (1ull << 36) | (1ull << 37);
        constexpr std::uint64_t kHeadwearBipedMask = (1ull << 0) | (1ull << 1) | (1ull << 4);
        constexpr std::uint64_t kBodyApparelBipedMask = (1ull << 3) | (1ull << 5);
        constexpr std::uint32_t kSpacesuitBodyKeywordFormID = 0x0023C7C0;
        constexpr std::uint32_t kSpacesuitHelmetKeywordFormID = 0x0023C7C1;
        constexpr std::uint64_t kState2ReadyNudgeMs = 100;
        constexpr std::uint64_t kState2FallbackNudgeMs = 300;
        constexpr std::uint64_t kHairCheckDelayMs = 300;
        constexpr std::uint64_t kCameraWriteSettleMs = 100;
        constexpr std::uint64_t kCameraAnchorSettleMs = 175;

        // Right-side 3D portrait aperture matching IdentityPanel.as:
        // Left sidebar occupies [0..700], 3D stage occupies [700..1920] x [0..1080].
        constexpr float kStageW = 1920.0f;
        constexpr float kStageH = 1080.0f;
        constexpr float kStageAspect = kStageW / kStageH;
        constexpr float kApertureX0 = 728.0f;
        constexpr float kApertureY0 = 44.0f;
        constexpr float kApertureW = 1160.0f;
        constexpr float kApertureH = 932.0f;
        constexpr float kApertureCenterU = (kApertureX0 + kApertureW * 0.5f) / kStageW;
        constexpr float kApertureCenterV = (kApertureY0 + kApertureH * 0.5f) / kStageH;
        constexpr float kApertureFracW = kApertureW / kStageW;
        constexpr float kApertureFracH = kApertureH / kStageH;

        constexpr std::uint64_t kSwitchDebounceMs = 70;
        constexpr std::uint64_t kMaxLoadWaitMs = 6000;
        constexpr float kTwoPi = 2.0f * std::numbers::pi_v<float>;
        // MenuPaperDoll spawns the actor facing +Y while its default NiCamera looks along +X,
        // putting rotation=0 at a 90 deg left profile. Positive rotation turns clockwise from
        // above (moving the front left), so -pi/2 faces the NPC directly toward the camera.
        constexpr float kInitialPortraitYaw = -std::numbers::pi_v<float> * 0.5f;
        constexpr float kBasePitchRad = -0.05f;
        constexpr float kMinPitchRad = -0.55f;
        constexpr float kMaxPitchRad = 0.45f;
        constexpr float kMinPitchOffset = kMinPitchRad - kBasePitchRad;
        constexpr float kMaxPitchOffset = kMaxPitchRad - kBasePitchRad;
        constexpr float kPortraitFillRatio = 1.06f;

        using DollVoidFn = void (*)(RE::MenuPaperDoll*);
        using InitFromNpcFn = void (*)(RE::Actor*, RE::TESNPC*, std::uint8_t);
        using ShouldAttachRefFn = bool (*)(RE::TESObjectCELL*, RE::TESObjectREFR*);

        DollVoidFn g_origCreateMenuActor{ nullptr };
        DollVoidFn g_origCopyInventory{ nullptr };
        InitFromNpcFn g_origInitFromNpc{ nullptr };
        ShouldAttachRefFn g_origShouldAttachRefInCell{ nullptr };

        struct alignas(64) HookState
        {
            std::atomic<RE::Actor*> liveMenuActor{ nullptr };
            std::atomic<RE::MenuPaperDoll*> creatingDoll{ nullptr };
            std::atomic<std::uint32_t> createThreadId{ 0 };
            std::atomic<std::uint32_t> desiredApparelMask{ kApparelMaskCasualBody };
            std::atomic<std::uint32_t> lastInvCount{ 0 };
            std::atomic<std::uint32_t> lastWornCount{ 0 };
            RE::TESNPC* targetNpc{ nullptr };
            bool inInitFromNpc{ false };
        };
        HookState g_hook{};

        [[nodiscard]] float WrapRadians(float a_rad) noexcept
        {
            a_rad = std::fmod(a_rad, kTwoPi);
            return a_rad < 0.0f ? (a_rad + kTwoPi) : a_rad;
        }

        [[nodiscard]] RE::NiPointer<RE::NiAVObject> GetRefData3D(RE::TESObjectREFR* a_refr) noexcept
        {
            if (!a_refr) return {};
            const auto loaded = a_refr->loadedData.LockRead();
            return *loaded ? (*loaded)->data3D : RE::NiPointer<RE::NiAVObject>{};
        }

        [[nodiscard]] RE::NiPoint3 Normalize(const RE::NiPoint3& a_v, const RE::NiPoint3& a_fallback) noexcept
        {
            const float lenSq = a_v.x * a_v.x + a_v.y * a_v.y + a_v.z * a_v.z;
            if (!(lenSq > 1e-8f) || !std::isfinite(lenSq)) return a_fallback;
            const float inv = 1.0f / std::sqrt(lenSq);
            return { a_v.x * inv, a_v.y * inv, a_v.z * inv };
        }

        [[nodiscard]] RE::NiPoint3 Cross(const RE::NiPoint3& a_a, const RE::NiPoint3& a_b) noexcept
        {
            return {
                a_a.y * a_b.z - a_a.z * a_b.y,
                a_a.z * a_b.x - a_a.x * a_b.z,
                a_a.x * a_b.y - a_a.y * a_b.x
            };
        }

        [[nodiscard]] float Dot(const RE::NiPoint3& a_a, const RE::NiPoint3& a_b) noexcept
        {
            return a_a.x * a_b.x + a_a.y * a_b.y + a_a.z * a_b.z;
        }

        [[nodiscard]] bool IsFinitePoint(const RE::NiPoint3& a_p) noexcept
        {
            return std::isfinite(a_p.x) && std::isfinite(a_p.y) && std::isfinite(a_p.z);
        }

        void PropagateNiObjectTransform(RE::NiAVObject* a_obj, RE::NiCamera* a_camera) noexcept
        {
            RE::NiUpdateData upd{};
            upd.camera = a_camera;
            upd.flags = 1;
            upd.flags2 = 0;
            upd.flags3 = 0;
            a_obj->UpdateWorldData(&upd);
            a_obj->Update(&upd);
        }

        // Frame the full standing NPC body (head-to-toe) while recording C_Head Z so zooming in
        // smoothly pans up onto the face and hair.
        [[nodiscard]] bool ComputeBodyAnchor(
            RE::NiAVObject* a_root,
            RE::NiPoint3& a_outCenter,
            float& a_outRadius,
            float& a_outHeadZ) noexcept
        {
            if (!a_root) {
                return false;
            }
            const float rootZ = IsFinitePoint(a_root->world.translate) ? a_root->world.translate.z : 0.0f;

            if (auto* head = a_root->GetObjectByName(RE::BSFixedString("C_Head"))) {
                const auto& pos = head->world.translate;
                if (IsFinitePoint(pos)) {
                    const float topZ = pos.z + 0.24f;
                    const float height = std::clamp(topZ - rootZ, 1.10f, 2.40f);
                    a_outCenter = { pos.x, pos.y, rootZ + height * 0.50f };
                    a_outRadius = std::clamp(height * 0.54f, 0.72f, 1.35f);
                    a_outHeadZ = pos.z - 0.04f;
                    return true;
                }
            }
            const auto rb = a_root->worldBound;
            if (IsFinitePoint(rb.center) && std::isfinite(rb.radius) && rb.radius >= 0.12f && rb.radius <= 12.0f) {
                a_outCenter = rb.center;
                a_outRadius = std::clamp(rb.radius, 0.65f, 2.5f);
                a_outHeadZ = rb.center.z + rb.radius * 0.55f;
                return true;
            }
            return false;
        }

        [[nodiscard]] bool ContainsASCIIFolded(const std::string_view a_haystack, const std::string_view a_needle) noexcept
        {
            if (a_needle.empty() || a_needle.size() > a_haystack.size()) return false;
            for (std::size_t i = 0; i + a_needle.size() <= a_haystack.size(); ++i) {
                bool match = true;
                for (std::size_t j = 0; j < a_needle.size(); ++j) {
                    const auto a = static_cast<unsigned char>(a_haystack[i + j]);
                    const auto b = static_cast<unsigned char>(a_needle[j]);
                    if (std::tolower(a) != std::tolower(b)) {
                        match = false;
                        break;
                    }
                }
                if (match) return true;
            }
            return false;
        }

        [[nodiscard]] std::vector<std::string> CollectExpectedHairNames(RE::TESNPC* a_npc, bool& a_expectsHair)
        {
            a_expectsHair = false;
            std::vector<std::string> expected;
            if (!a_npc) return expected;
            auto parts = a_npc->headParts.Lock();
            for (const auto* part : *parts) {
                if (part &&
                    part->type.get() == RE::BGSHeadPart::HeadPartType::kHair &&
                    !part->model.empty()) {
                    a_expectsHair = true;
                    if (!part->formEditorID.empty()) {
                        if (const char* edid = part->formEditorID.c_str(); edid && *edid) {
                            expected.emplace_back(edid);
                        }
                    }
                }
            }
            return expected;
        }

        [[nodiscard]] std::string DescribeRootChildren(RE::NiAVObject* a_root)
        {
            std::string out;
            auto* node = a_root ? a_root->GetAsNiNode() : nullptr;
            if (!node || !node->children) {
                return out;
            }
            for (std::uint16_t i = 0; i < node->childrenSize; ++i) {
                const auto* child = node->children[i];
                if (!child) continue;
                const char* raw = child->name.c_str();
                const std::string_view name = (raw && *raw) ? std::string_view{ raw } : std::string_view{ "<unnamed>" };
                if (!out.empty()) out += ", ";
                out += name;
                if ((child->flags & 1ull) != 0) {
                    out += "(culled)";
                }
            }
            return out;
        }

        [[nodiscard]] bool FaceGenNodeHasHairGeometry(
            RE::NiAVObject* a_root,
            const std::vector<std::string>& a_expectedHairNames,
            std::string& a_outSummary)
        {
            a_outSummary.clear();
            if (!a_root) {
                return false;
            }
            auto* fgObj = a_root->GetObjectByName(RE::BSFixedString("BSFaceGenNiNodeSkinned"));
            auto* fgNode = fgObj ? fgObj->GetAsNiNode() : nullptr;
            if (!fgNode || !fgNode->children) {
                return false;
            }
            bool hasHair = false;
            for (std::uint16_t i = 0; i < fgNode->childrenSize; ++i) {
                const auto* child = fgNode->children[i];
                if (!child) continue;
                const char* raw = child->name.c_str();
                const std::string_view name = raw ? std::string_view{ raw } : std::string_view{};
                if (!name.empty()) {
                    if (!a_outSummary.empty()) a_outSummary += ", ";
                    a_outSummary += name;
                    const bool matchedEditorID = std::ranges::any_of(a_expectedHairNames, [&](const std::string& a_edid) {
                        return ContainsASCIIFolded(name, a_edid);
                    });
                    if (matchedEditorID ||
                        (ContainsASCIIFolded(name, "hair") && !ContainsASCIIFolded(name, "facialhair"))) {
                        hasHair = true;
                    }
                }
            }
            return hasHair;
        }
    }

    NpcPreviewStage& NpcPreviewStage::Get() noexcept
    {
        // Process-lifetime singleton; avoid releasing BSFixedString m_sceneName
        // during DLL_PROCESS_DETACH after BSStringPool teardown.
        static auto* instance = new NpcPreviewStage();
        return *instance;
    }

    void NpcPreviewStage::InstallHooks()
    {
        // Preflight all four detour targets and trampoline space before patching any bytes
        // so preview hooks install all-or-nothing.
        constexpr std::size_t kRequiredTrampolineBytes = 4 * (16 + sizeof(REL::ASM::JMP14));
        auto& trampoline = REL::GetTrampoline();
        if (trampoline.free_size() < kRequiredTrampolineBytes ||
            !CanInstallDetour(RE::ID::MenuPaperDoll::CreateMenuActor, 5) ||
            !CanInstallDetour(RE::ID::MenuPaperDoll::CopyPlayerInventory, 5) ||
            !CanInstallDetour(RE::ID::Actor::InitFromNPC, 5) ||
            !CanInstallDetour(RE::ID::TESObjectCELL::ShouldAttachRef, 7)) {
            REX::WARN("[NpcPreviewStage] 3D portrait preview unavailable (trampoline free={} or unsupported hook prologue)",
                trampoline.free_size());
            g_hooksReady.store(false, std::memory_order_release);
            return;
        }

        const bool ok =
            InstallDetour<5>(RE::ID::MenuPaperDoll::CreateMenuActor, &NpcPreviewStage::CreateMenuActorThunk, g_origCreateMenuActor) &&
            InstallDetour<5>(RE::ID::MenuPaperDoll::CopyPlayerInventory, &NpcPreviewStage::CopyInventoryThunk, g_origCopyInventory) &&
            InstallDetour<5>(RE::ID::Actor::InitFromNPC, &NpcPreviewStage::InitFromNpcThunk, g_origInitFromNpc) &&
            InstallDetour<7>(RE::ID::TESObjectCELL::ShouldAttachRef, &NpcPreviewStage::ShouldAttachRefInCellThunk, g_origShouldAttachRefInCell);
        g_hooksReady.store(ok, std::memory_order_release);
        if (ok) {
            REX::INFO("[NpcPreviewStage] live 3D NPC portrait stage ready");
        } else {
            REX::WARN("[NpcPreviewStage] 3D portrait hook installation failed; preview disabled");
        }
    }

    void NpcPreviewStage::OnWorldReset() noexcept
    {
        m_worldGeneration.fetch_add(1, std::memory_order_acq_rel);
    }

    void NpcPreviewStage::OnWorldLoadState(const bool a_loading) noexcept
    {
        m_worldLoading.store(a_loading, std::memory_order_release);
    }

    void NpcPreviewStage::CreateMenuActorThunk(RE::MenuPaperDoll* a_doll)
    {
        const auto* creating = g_hook.creatingDoll.load(std::memory_order_relaxed);
        if (!creating || a_doll != creating) [[likely]] {
            g_origCreateMenuActor(a_doll);
            return;
        }

        // Temporarily alias the player's base pointer in place without altering refcounts.
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!player || !g_hook.targetNpc) {
            g_origCreateMenuActor(a_doll);
            return;
        }
        static_assert(sizeof(player->data.objectReference) == sizeof(RE::TESBoundObject*));
        auto& baseSlot = reinterpret_cast<RE::TESBoundObject*&>(player->data.objectReference);
        auto* savedBase = baseSlot;
        g_hook.inInitFromNpc = false;
        baseSlot = g_hook.targetNpc;
        g_hook.createThreadId.store(::GetCurrentThreadId(), std::memory_order_release);

        const REX::TScopeExit restoreBase{ [&]() noexcept {
            g_hook.createThreadId.store(0, std::memory_order_release);
            g_hook.inInitFromNpc = false;
            baseSlot = savedBase;
        } };

        g_origCreateMenuActor(a_doll);
    }

    void NpcPreviewStage::InitFromNpcThunk(RE::Actor* a_actor, RE::TESNPC* a_npc, const std::uint8_t a_arg3)
    {
        const auto createTid = g_hook.createThreadId.load(std::memory_order_relaxed);
        if (createTid != ::GetCurrentThreadId() || g_hook.inInitFromNpc || a_npc != g_hook.targetNpc) [[likely]] {
            g_origInitFromNpc(a_actor, a_npc, a_arg3);
            return;
        }

        g_hook.inInitFromNpc = true;
        const REX::TScopeExit clearReentry{ []() noexcept { g_hook.inInitFromNpc = false; } };

        g_hook.liveMenuActor.store(a_actor, std::memory_order_release);
        g_origInitFromNpc(a_actor, a_npc, a_arg3);

        if (!a_npc->templateItems.items.empty()) {
            if (a_actor->ApplyObjectTemplate(nullptr, true)) {
                g_origInitFromNpc(a_actor, a_npc, a_arg3);
            }
        }
    }

    bool NpcPreviewStage::ShouldAttachRefInCellThunk(RE::TESObjectCELL* a_cell, RE::TESObjectREFR* a_refr)
    {
        const auto* liveActor = g_hook.liveMenuActor.load(std::memory_order_relaxed);
        if (liveActor && a_refr == liveActor) [[unlikely]] {
            return true;
        }
        return g_origShouldAttachRefInCell(a_cell, a_refr);
    }

    void NpcPreviewStage::CopyInventoryThunk(RE::MenuPaperDoll* a_doll)
    {
        const auto createTid = g_hook.createThreadId.load(std::memory_order_relaxed);
        if (createTid != ::GetCurrentThreadId() ||
            a_doll != g_hook.creatingDoll.load(std::memory_order_relaxed)) [[likely]] {
            g_origCopyInventory(a_doll);
            return;
        }

        auto* menuActor = a_doll->menuActor;
        if (!menuActor) {
            return;
        }
        g_hook.liveMenuActor.store(menuActor, std::memory_order_release);

        // Initialize the MenuActor's inventory from its target TESNPC's default/sleep outfit
        // (natively resolving LVLI leveled lists and OMODs via Actor::InitInventory), then strip
        // pure headwear/helmets so face and hair remain unobstructed, and fall back to body skin
        // if the NPC has no body outfit.
        menuActor->InitInventory(false, true);

        if (menuActor->currentProcess) {
            menuActor->currentProcess->DrainQueuedEquips(menuActor);
        }

        auto* suitBodyKw = RE::TESForm::LookupByID<RE::BGSKeyword>(kSpacesuitBodyKeywordFormID);
        auto* suitHelmKw = RE::TESForm::LookupByID<RE::BGSKeyword>(kSpacesuitHelmetKeywordFormID);
        auto* helmKw = RE::TESForm::LookupByEditorID<RE::BGSKeyword>("ArmorTypeHelmet");
        auto* apparelHeadKw = RE::TESForm::LookupByEditorID<RE::BGSKeyword>("ArmorTypeApparelHead");
        auto* apparelBodyKw = RE::TESForm::LookupByEditorID<RE::BGSKeyword>("ArmorTypeApparelBody");

        std::vector<RE::BGSObjectInstance> headwearToUnequip;
        std::size_t totalItems = 0;
        std::size_t wornBodyItems = 0;
        bool wornCasualBody = false;
        bool wornSpacesuitBody = false;

        {
            const auto invLock = menuActor->inventoryList.LockRead();
            if (const auto* list = *invLock) {
                totalItems = list->data.size();
                for (const auto& item : list->data) {
                    if (!item.object || !item.IsEquipped() || item.object->GetFormType() != RE::FormType::kARMO) {
                        continue;
                    }
                    auto* armor = item.object->As<RE::TESObjectARMO>();
                    if (!armor) {
                        continue;
                    }
                    const auto bipedMask = armor->bipedModelData.bipedObjectSlots;
                    const bool isSkin = (bipedMask & kSkinBipedMask) != 0 && (bipedMask & ~kSkinBipedMask) == 0;
                    const auto has = [&](RE::BGSKeyword* a_keyword) { return a_keyword && armor->HasKeyword(a_keyword); };
                    const bool isSuitBody = has(suitBodyKw);
                    const bool isApparelBody = has(apparelBodyKw) || (bipedMask & kBodyApparelBipedMask) != 0;
                    const bool isHeadKw = has(suitHelmKw) || has(helmKw) || has(apparelHeadKw);
                    const bool isPureHeadwear =
                        !isSkin && !isSuitBody && !isApparelBody &&
                        (isHeadKw || (bipedMask & kHeadwearBipedMask) != 0);

                    if (isPureHeadwear) {
                        headwearToUnequip.push_back(RE::BGSObjectInstance::FromExisting(item.object, item.instanceData));
                    } else {
                        ++wornBodyItems;
                        if (isSuitBody) {
                            wornSpacesuitBody = true;
                        } else if (isApparelBody) {
                            wornCasualBody = true;
                        }
                    }
                }
            }
        }

        if (auto* equipMgr = RE::ActorEquipManager::GetSingleton()) {
            for (const auto& inst : headwearToUnequip) {
                equipMgr->UnequipObject(
                    menuActor,
                    inst,
                    nullptr,
                    false,
                    true,
                    false,
                    false,
                    nullptr);
            }
        }

        if (wornBodyItems == 0 && g_hook.targetNpc) {
            if (auto* skin = g_hook.targetNpc->GetSkin()) {
                menuActor->EquipItem(skin, false, true);
                if (menuActor->currentProcess) {
                    menuActor->currentProcess->DrainQueuedEquips(menuActor);
                }
                ++wornBodyItems;
            }
        }

        // Choose the 5-bit apparel visibility mask: show casual body apparel (0x08) by
        // default, or spacesuit + pack (0x05) when the NPC only wears a spacesuit. Leave
        // MenuActor::visibleApparelMask at 0 so MenuPaperDoll::Update executes
        // ApplyApparelVisibility once data3D exists in state 3.
        const std::uint32_t desiredMask =
            (wornSpacesuitBody && !wornCasualBody) ? kApparelMaskSpacesuitBody : kApparelMaskCasualBody;
        g_hook.desiredApparelMask.store(desiredMask, std::memory_order_release);
        g_hook.lastInvCount.store(static_cast<std::uint32_t>(totalItems), std::memory_order_release);
        g_hook.lastWornCount.store(static_cast<std::uint32_t>(wornBodyItems), std::memory_order_release);

        if (auto* proc = menuActor->currentProcess; proc && proc->middleHigh) {
            proc->middleHigh->apparelVisibilityMask = desiredMask;
        }

        IDENTITY_DEBUG("[NpcPreviewStage] MenuActor outfit init: inv={} wornBody={} strippedHead={} mask=0x{:02X}",
            totalItems, wornBodyItems, headwearToUnequip.size(), desiredMask);

        menuActor->FinalizeMenu3D(true);
    }

    void NpcPreviewStage::SelectNpc(const std::uint32_t a_npcFormID, const bool a_forceReload)
    {
        if (a_npcFormID == 0) {
            Clear();
            return;
        }

        const auto prev = m_desiredFormID.exchange(a_npcFormID, std::memory_order_acq_rel);
        if (prev != a_npcFormID || a_forceReload) {
            if (prev != a_npcFormID) {
                m_yawOffset.store(0.0f, std::memory_order_release);
                m_pitchOffset.store(0.0f, std::memory_order_release);
                m_zoomOffset.store(0.0f, std::memory_order_release);
            }
            m_desiredRevision.fetch_add(1, std::memory_order_acq_rel);
            m_selectTickMs.store(::GetTickCount64(), std::memory_order_release);
            m_stageState.store(PreviewStageState::kLoading, std::memory_order_release);
        }
    }

    void NpcPreviewStage::ApplyOrbitDelta(const float a_deltaYaw, const float a_deltaPitch, const float a_deltaZoom)
    {
        if (std::isfinite(a_deltaYaw) && std::abs(a_deltaYaw) > 1e-5f) {
            const float next = WrapRadians(m_yawOffset.load(std::memory_order_relaxed) + a_deltaYaw);
            m_yawOffset.store(next, std::memory_order_release);
        }
        if (std::isfinite(a_deltaPitch) && std::abs(a_deltaPitch) > 1e-5f) {
            const float next = std::clamp(
                m_pitchOffset.load(std::memory_order_relaxed) + a_deltaPitch,
                kMinPitchOffset,
                kMaxPitchOffset);
            m_pitchOffset.store(next, std::memory_order_release);
        }
        if (std::isfinite(a_deltaZoom) && std::abs(a_deltaZoom) > 1e-5f) {
            // 0 = full standing body; positive zooms smoothly up onto the face and hair.
            const float next = std::clamp(
                m_zoomOffset.load(std::memory_order_relaxed) + a_deltaZoom,
                -0.35f,
                2.20f);
            m_zoomOffset.store(next, std::memory_order_release);
        }
    }

    void NpcPreviewStage::Clear()
    {
        m_desiredFormID.store(0, std::memory_order_release);
        m_yawOffset.store(0.0f, std::memory_order_release);
        m_pitchOffset.store(0.0f, std::memory_order_release);
        m_zoomOffset.store(0.0f, std::memory_order_release);
        m_stageState.store(PreviewStageState::kIdle, std::memory_order_release);
    }

    void NpcPreviewStage::DestroyDoll(RE::IMenu* a_menu, const bool a_clearAttachedScenes)
    {
        if (m_sceneAttached && a_clearAttachedScenes) {
            // Only clear scenes on a caller-supplied live menu pointer matching m_attachedMenu;
            // never dereference a stale m_attachedMenu pointer if a prior menu exited unexpectedly.
            if (a_menu && a_menu == m_attachedMenu) {
                a_menu->ClearScenes();
            }
        }
        m_sceneAttached = false;
        m_attachedMenu = nullptr;

        if (m_doll) {
            auto* doll = m_doll;
            m_doll = nullptr;
            g_hook.creatingDoll.store(nullptr, std::memory_order_release);
            g_hook.liveMenuActor.store(nullptr, std::memory_order_release);
            g_hook.createThreadId.store(0, std::memory_order_release);
            g_hook.inInitFromNpc = false;
            doll->Destroy();
        }

        g_hook.targetNpc = nullptr;
        m_spawnedFormID = 0;
        m_spawnedWorldGen = 0;
        m_lastDollState = 0xFF;
        m_state1StartMs = 0;
        m_state2StartMs = 0;
        m_state2Data3DStartMs = 0;
        m_state3StartMs = 0;
        m_apparelWaitStartMs = 0;
        m_nudgedState2 = false;
        m_hairRecoveryAttempted = false;
        m_loggedStageReady = false;
        g_hook.desiredApparelMask.store(kApparelMaskCasualBody, std::memory_order_release);
        g_hook.lastInvCount.store(0, std::memory_order_release);
        g_hook.lastWornCount.store(0, std::memory_order_release);
        m_capturedDefaultCam = false;
        m_hasLatchedAnchor = false;
        m_cameraApplied = false;
        m_cachedPitch = 0.0f;
        m_cachedZoom = 0.0f;
        m_cachedZoomScale = 1.0f;
        m_cachedTanHalfX = 0.0f;
        m_cachedTanHalfY = 0.0f;
        m_appliedNear = 0.0f;
        m_sceneName = RE::BSFixedString{};
    }

    void NpcPreviewStage::SpawnDoll(RE::IMenu* a_menu, const std::uint32_t a_npcFormID)
    {
        auto* npc = RE::TESForm::LookupByID<RE::TESNPC>(a_npcFormID);
        if (!npc) {
            m_failedFormID = a_npcFormID;
            m_failedRevision = m_desiredRevision.load(std::memory_order_acquire);
            m_stageState.store(PreviewStageState::kFailed, std::memory_order_release);
            return;
        }

        auto* renderCellDO = RE::BGSDefaultObject::GetMenuContainerPaperDollRenderCell();
        if (!renderCellDO) {
            m_failedFormID = a_npcFormID;
            m_failedRevision = m_desiredRevision.load(std::memory_order_acquire);
            m_stageState.store(PreviewStageState::kFailed, std::memory_order_release);
            return;
        }

        auto* doll = RE::MenuPaperDoll::Allocate();
        if (!doll) {
            m_failedFormID = a_npcFormID;
            m_failedRevision = m_desiredRevision.load(std::memory_order_acquire);
            m_stageState.store(PreviewStageState::kFailed, std::memory_order_release);
            return;
        }

        m_sceneName = "OSFIdentity3D";
        RE::BSMenu3D::SceneDesc desc{};
        desc.name = m_sceneName;

        m_spawnedFormID = a_npcFormID;
        m_spawnedRevision = m_desiredRevision.load(std::memory_order_acquire);
        m_spawnedWorldGen = m_worldGeneration.load(std::memory_order_acquire);
        m_failedFormID = 0;
        m_lastDollState = 0xFF;
        m_sceneAttached = false;
        m_attachedMenu = a_menu;
        m_state1StartMs = 0;
        m_state2StartMs = 0;
        m_state2Data3DStartMs = 0;
        m_state3StartMs = 0;
        m_apparelWaitStartMs = 0;
        m_nudgedState2 = false;
        m_hairRecoveryAttempted = false;
        m_loggedStageReady = false;
        g_hook.desiredApparelMask.store(kApparelMaskCasualBody, std::memory_order_release);
        g_hook.lastInvCount.store(0, std::memory_order_release);
        g_hook.lastWornCount.store(0, std::memory_order_release);
        m_capturedDefaultCam = false;
        m_hasLatchedAnchor = false;
        m_cameraApplied = false;
        m_stageState.store(PreviewStageState::kLoading, std::memory_order_release);

        g_hook.targetNpc = npc;
        g_hook.creatingDoll.store(doll, std::memory_order_release);
        {
            const REX::TScopeExit clearCreating{ []() noexcept {
                g_hook.creatingDoll.store(nullptr, std::memory_order_release);
                g_hook.targetNpc = nullptr;
            } };
            doll->Construct(renderCellDO, nullptr, desc, 0);
        }
        m_doll = doll;
    }

    void NpcPreviewStage::UpdateCameraFraming(
        RE::BSMenu3D::Scene* a_scene,
        RE::NiAVObject* a_data3D,
        const std::uint64_t a_nowMs)
    {
        if (!a_scene || !a_data3D || !a_scene->camera) {
            return;
        }

        const std::uint64_t state3ElapsedMs = a_nowMs - m_state3StartMs;
        auto* camera = a_scene->camera;
        bool needsCameraWrite = !m_cameraApplied || state3ElapsedMs <= kCameraWriteSettleMs;

        if (!m_capturedDefaultCam) {
            const RE::NiPoint3 defFwd{ camera->local.rotate[0].x, camera->local.rotate[0].y, camera->local.rotate[0].z };
            const RE::NiPoint3 defRight{ camera->local.rotate[2].x, camera->local.rotate[2].y, camera->local.rotate[2].z };
            const RE::NiPoint3 horizFwd = Normalize({ defFwd.x, defFwd.y, 0.0f }, { 0.0f, -1.0f, 0.0f });
            const RE::NiPoint3 worldUp{ 0.0f, 0.0f, 1.0f };
            RE::NiPoint3 right = Normalize(Cross(horizFwd, worldUp), { -1.0f, 0.0f, 0.0f });
            if (Dot(right, defRight) < 0.0f) {
                right = { -right.x, -right.y, -right.z };
            }
            m_baseHorizFwd = horizFwd;
            m_camRight = right;
            m_capturedDefaultCam = true;
            m_cameraApplied = false;
            needsCameraWrite = true;
        }

        const float pitchOffset = m_pitchOffset.load(std::memory_order_acquire);
        if (!m_cameraApplied || std::abs(pitchOffset - m_cachedPitch) > 1e-5f) {
            const RE::NiPoint3 worldUp{ 0.0f, 0.0f, 1.0f };
            const float totalPitch = std::clamp(kBasePitchRad + pitchOffset, kMinPitchRad, kMaxPitchRad);
            const float cosP = std::cos(totalPitch);
            const float sinP = std::sin(totalPitch);
            m_camForward = Normalize({
                m_baseHorizFwd.x * cosP + worldUp.x * sinP,
                m_baseHorizFwd.y * cosP + worldUp.y * sinP,
                m_baseHorizFwd.z * cosP + worldUp.z * sinP
            }, m_baseHorizFwd);
            m_camUp = Normalize({
                worldUp.x * cosP - m_baseHorizFwd.x * sinP,
                worldUp.y * cosP - m_baseHorizFwd.y * sinP,
                worldUp.z * cosP - m_baseHorizFwd.z * sinP
            }, worldUp);
            m_cachedPitch = pitchOffset;
            needsCameraWrite = true;
        }

        if (!m_hasLatchedAnchor || state3ElapsedMs <= kCameraAnchorSettleMs) {
            RE::NiPoint3 anchor{};
            float radius = 0.0f;
            float headZ = 0.0f;
            if (ComputeBodyAnchor(a_data3D, anchor, radius, headZ)) {
                m_frameCenter = anchor;
                m_frameRadius = radius;
                m_headFocusZ = headZ;
                m_hasLatchedAnchor = true;
                needsCameraWrite = true;
            }
        }

        float tanHalfX = (camera->viewFrustum.right - camera->viewFrustum.left) * 0.5f;
        float tanHalfY = (camera->viewFrustum.top - camera->viewFrustum.bottom) * 0.5f;
        if (!std::isfinite(tanHalfX) || tanHalfX < 0.05f || tanHalfX > 4.0f) tanHalfX = 0.55f;
        if (!std::isfinite(tanHalfY) || tanHalfY < 0.05f || tanHalfY > 4.0f) tanHalfY = tanHalfX / kStageAspect;

        const float zoom = m_zoomOffset.load(std::memory_order_acquire);
        if (!m_cameraApplied || std::abs(zoom - m_cachedZoom) > 1e-5f) {
            m_cachedZoom = zoom;
            m_cachedZoomScale = std::pow(0.50f, zoom);
            needsCameraWrite = true;
        }
        if (std::abs(tanHalfX - m_cachedTanHalfX) > 1e-4f || std::abs(tanHalfY - m_cachedTanHalfY) > 1e-4f) {
            needsCameraWrite = true;
        }

        if (!needsCameraWrite) {
            const auto& loc = camera->local.translate;
            const bool moved =
                std::abs(loc.x - m_appliedCamPos.x) > 1e-3f ||
                std::abs(loc.y - m_appliedCamPos.y) > 1e-3f ||
                std::abs(loc.z - m_appliedCamPos.z) > 1e-3f ||
                std::abs(camera->viewFrustum.near - m_appliedNear) > 1e-3f;
            if (!moved) {
                return;
            }
        }

        const float screenAspect = tanHalfX / tanHalfY;
        float scaleX = 1.0f;
        float scaleY = 1.0f;
        if (screenAspect >= kStageAspect) {
            scaleX = kStageAspect / screenAspect;
        } else {
            scaleY = screenAspect / kStageAspect;
        }

        const float targetNdcX = (2.0f * kApertureCenterU - 1.0f) * scaleX;
        const float targetNdcY = (1.0f - 2.0f * kApertureCenterV) * scaleY;
        const float aperHalfNdcW = kApertureFracW * scaleX;
        const float aperHalfNdcH = kApertureFracH * scaleY;

        const float distForH = m_frameRadius / std::max(0.05f, tanHalfY * aperHalfNdcH * kPortraitFillRatio);
        const float distForW = m_frameRadius / std::max(0.05f, tanHalfX * aperHalfNdcW * kPortraitFillRatio);
        const float dist = std::clamp(std::max(distForH, distForW) * m_cachedZoomScale, 0.55f, 8.0f);

        // At zoom=0 frame the full standing body; as user zooms in, pan smoothly up to the face.
        const float headBlend = std::clamp(zoom / 1.6f, 0.0f, 1.0f);
        const float focusZ = m_frameCenter.z + (m_headFocusZ - m_frameCenter.z) * headBlend;
        const RE::NiPoint3 focus{ m_frameCenter.x, m_frameCenter.y, focusZ };

        const float shiftRight = targetNdcX * dist * tanHalfX;
        const float shiftUp = targetNdcY * dist * tanHalfY;
        const RE::NiPoint3 camPos{
            focus.x - m_camForward.x * dist - m_camRight.x * shiftRight - m_camUp.x * shiftUp,
            focus.y - m_camForward.y * dist - m_camRight.y * shiftRight - m_camUp.y * shiftUp,
            focus.z - m_camForward.z * dist - m_camRight.z * shiftRight - m_camUp.z * shiftUp
        };
        if (!IsFinitePoint(camPos)) {
            return;
        }

        const float nearPlane = std::clamp(dist * 0.04f, 0.05f, 0.30f);
        camera->viewFrustum.near = nearPlane;
        camera->viewFrustum.far = std::max(camera->viewFrustum.far, dist + 15.0f);

        camera->local.rotate[0] = { m_camForward.x, m_camForward.y, m_camForward.z, 0.0f };
        camera->local.rotate[1] = { m_camUp.x, m_camUp.y, m_camUp.z, 0.0f };
        camera->local.rotate[2] = { m_camRight.x, m_camRight.y, m_camRight.z, 0.0f };
        camera->local.translate = camPos;
        camera->local.scale = 1.0f;

        PropagateNiObjectTransform(camera, camera);
        a_scene->Refresh();

        m_cachedTanHalfX = tanHalfX;
        m_cachedTanHalfY = tanHalfY;
        m_appliedNear = nearPlane;
        m_appliedCamPos = camPos;
        m_cameraApplied = true;
    }

    void NpcPreviewStage::Tick(RE::IMenu* a_menu)
    {
        if (m_attachedMenu && m_attachedMenu != a_menu) {
            DestroyDoll(nullptr, false);
        }
        if (!g_hooksReady.load(std::memory_order_acquire) || m_worldLoading.load(std::memory_order_acquire)) {
            if (m_doll) {
                DestroyDoll(a_menu);
            }
            m_stageState.store(PreviewStageState::kUnavailable, std::memory_order_release);
            return;
        }
        if (m_doll && m_spawnedWorldGen != m_worldGeneration.load(std::memory_order_acquire)) {
            DestroyDoll(a_menu);
        }

        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!player || !player->parentCell) {
            if (m_doll) {
                DestroyDoll(a_menu);
            }
            m_stageState.store(PreviewStageState::kUnavailable, std::memory_order_release);
            return;
        }

        const auto desired = m_desiredFormID.load(std::memory_order_acquire);
        const auto desiredRev = m_desiredRevision.load(std::memory_order_acquire);
        if (desired == 0) {
            if (m_doll) {
                DestroyDoll(a_menu);
            }
            m_stageState.store(PreviewStageState::kIdle, std::memory_order_release);
            return;
        }

        const auto nowMs = ::GetTickCount64();

        if (desired != m_spawnedFormID || desiredRev != m_spawnedRevision) {
            if (desired == m_failedFormID && desiredRev == m_failedRevision) {
                return;
            }
            const auto selectMs = m_selectTickMs.load(std::memory_order_acquire);
            if (!m_doll || nowMs >= selectMs + kSwitchDebounceMs) {
                DestroyDoll(a_menu);
                SpawnDoll(a_menu, desired);
            }
        }

        if (!m_doll) {
            return;
        }

        auto* doll = m_doll;
        const auto preState = doll->state;
        auto* preActor = doll->menuActor;

        if (preState == 1 && preActor) {
            if (m_state1StartMs == 0) {
                m_state1StartMs = nowMs;
            }
            if (nowMs - m_state1StartMs >= kMaxLoadWaitMs) {
                REX::WARN("[NpcPreviewStage] timed out in state 1 for npc=0x{:08X}", m_spawnedFormID);
                m_failedFormID = m_spawnedFormID;
                m_failedRevision = m_spawnedRevision;
                DestroyDoll(a_menu);
                m_stageState.store(PreviewStageState::kFailed, std::memory_order_release);
                return;
            }
        }

        const std::uint32_t desiredMask = g_hook.desiredApparelMask.load(std::memory_order_acquire);
        if (preState == 2 && preActor) {
            if (m_state2StartMs == 0) {
                m_state2StartMs = nowMs;
            }
            if (auto data3D = GetRefData3D(preActor)) {
                if (m_state2Data3DStartMs == 0) {
                    m_state2Data3DStartMs = nowMs;
                }
                // MenuActor::GetLoadState() normally stays below 3 in this menu even after
                // data3D finishes building. Once FaceGen and skeleton nodes are attached,
                // settle briefly and nudge loadState to 3 (with a fallback for non-humanoids).
                if (!m_nudgedState2 && preActor->GetLoadState() != 3u) {
                    const std::uint64_t data3DElapsedMs = nowMs - m_state2Data3DStartMs;
                    const bool readyToNudge =
                        data3DElapsedMs >= kState2FallbackNudgeMs ||
                        (data3DElapsedMs >= kState2ReadyNudgeMs &&
                            data3D->GetObjectByName(RE::BSFixedString("BSFaceGenNiNodeSkinned")) != nullptr &&
                            data3D->GetObjectByName(RE::BSFixedString("C_Head")) != nullptr);
                    if (readyToNudge) {
                        preActor->SetLoadState(3u);
                        m_nudgedState2 = true;
                    }
                }
                if (preActor->GetLoadState() == 3u && preActor->visibleApparelMask != desiredMask) {
                    preActor->requestedApparelMask = desiredMask;
                }
            }
            if (nowMs - m_state2StartMs >= kMaxLoadWaitMs) {
                REX::WARN("[NpcPreviewStage] timed out in state 2 for npc=0x{:08X}", m_spawnedFormID);
                m_failedFormID = m_spawnedFormID;
                m_failedRevision = m_spawnedRevision;
                DestroyDoll(a_menu);
                m_stageState.store(PreviewStageState::kFailed, std::memory_order_release);
                return;
            }
        }

        if (preState == 3) {
            doll->rotation = kInitialPortraitYaw - m_yawOffset.load(std::memory_order_acquire);
            if (preActor && GetRefData3D(preActor)) {
                // Request the nonzero 5-bit apparel mask before MenuPaperDoll::Update so it runs
                // ApplyApparelVisibility while data3D is live and un-culls the worn body outfit.
                if (preActor->visibleApparelMask != desiredMask) {
                    preActor->requestedApparelMask = desiredMask;
                }
            }
        }

        if (preState == 0) {
            auto* targetNpc = RE::TESForm::LookupByID<RE::TESNPC>(m_spawnedFormID);
            if (!targetNpc) {
                m_failedFormID = m_spawnedFormID;
                m_failedRevision = m_spawnedRevision;
                DestroyDoll(a_menu);
                m_stageState.store(PreviewStageState::kFailed, std::memory_order_release);
                return;
            }
            g_hook.targetNpc = targetNpc;
            g_hook.creatingDoll.store(doll, std::memory_order_release);
        }
        {
            const REX::TScopeExit clearCreating{ [&]() noexcept {
                if (preState == 0) {
                    g_hook.creatingDoll.store(nullptr, std::memory_order_release);
                    g_hook.targetNpc = nullptr;
                }
            } };
            doll->Update();
        }

        const auto postState = doll->state;
        m_lastDollState = postState;
        if (postState == 3) {
            auto* scene = doll->scene.ptr;
            auto* menuActor = doll->menuActor;
            auto data3D = GetRefData3D(menuActor);
            if (!m_sceneAttached) {
                if (menuActor && data3D) {
                    if (menuActor->visibleApparelMask != desiredMask) {
                        if (m_apparelWaitStartMs == 0) {
                            m_apparelWaitStartMs = nowMs;
                        }
                        if (nowMs - m_apparelWaitStartMs < kMaxApparelMaskWaitMs) {
                            menuActor->requestedApparelMask = desiredMask;
                            return;
                        }
                    }
                }
                a_menu->ClearScenes();
                a_menu->PushScene(doll->scene);
                doll->UpdateClearColor();
                if (scene) {
                    scene->compositeFlag = 1;
                }
                m_sceneAttached = true;
                m_attachedMenu = a_menu;
                m_state3StartMs = nowMs;
                m_stageState.store(PreviewStageState::kReady, std::memory_order_release);
            }
            if (!m_loggedStageReady && menuActor && data3D) {
                m_loggedStageReady = true;
                const auto visMask = menuActor->visibleApparelMask;
                const auto reqMask = menuActor->requestedApparelMask;
                std::uint32_t cachedMask = 0;
                if (auto* proc = menuActor->currentProcess; proc && proc->middleHigh) {
                    cachedMask = proc->middleHigh->apparelVisibilityMask;
                }
                const auto rootChildren = DescribeRootChildren(data3D.get());
                REX::INFO("[NpcPreviewStage] stage ready: npc=0x{:08X} inv={} worn={} mask=0x{:02X}/0x{:02X}/0x{:02X} root=[{}]",
                    m_spawnedFormID,
                    g_hook.lastInvCount.load(std::memory_order_relaxed),
                    g_hook.lastWornCount.load(std::memory_order_relaxed),
                    visMask,
                    reqMask,
                    cachedMask,
                    rootChildren);
            }
            if (!m_hairRecoveryAttempted &&
                nowMs - m_state3StartMs >= kHairCheckDelayMs &&
                menuActor && data3D) {
                m_hairRecoveryAttempted = true;
                auto* npc = RE::TESForm::LookupByID<RE::TESNPC>(m_spawnedFormID);
                bool expectsHair = false;
                const auto expectedHairNames = CollectExpectedHairNames(npc, expectsHair);
                if (expectsHair) {
                    std::string fgChildren;
                    if (!FaceGenNodeHasHairGeometry(data3D.get(), expectedHairNames, fgChildren)) {
                        REX::INFO("[NpcPreviewStage] hair missing on MenuActor for npc=0x{:08X} (facegen=[{}]); requesting UpdateAppearance rebuild",
                            m_spawnedFormID, fgChildren);
                        if (auto* proc = menuActor->currentProcess; proc && proc->middleHigh) {
                            proc->middleHigh->appearanceDirtyFlags |= 4u;
                        }
                        menuActor->UpdateAppearance(false, 0, true);
                        data3D = GetRefData3D(menuActor);
                    }
                }
            }
            UpdateCameraFraming(scene, data3D.get(), nowMs);
        }
    }

    void NpcPreviewStage::DetachAndClear(RE::IMenu* a_menu)
    {
        Clear();
        DestroyDoll(a_menu);
        m_failedFormID = 0;
        m_failedRevision = 0;
    }
}
