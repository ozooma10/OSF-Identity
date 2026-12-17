#include "NpcPreviewStage.h"

#include "Util/AddressTable.h"
#include "Util/Log.h"

#include "RE/A/Actor.h"
#include "RE/A/ActorEquipManager.h"
#include "RE/B/BGSHeadPart.h"
#include "RE/B/BGSInventoryItem.h"
#include "RE/B/BGSInventoryList.h"
#include "RE/B/BGSKeyword.h"
#include "RE/B/BGSObjectInstance.h"
#include "RE/B/BGSOutfit.h"
#include "RE/I/IMenu.h"
#include "RE/M/MemoryManager.h"
#include "RE/N/NiAVObject.h"
#include "RE/N/NiCamera.h"
#include "RE/N/NiNode.h"
#include "RE/P/PlayerCharacter.h"
#include "RE/T/TESBoundObject.h"
#include "RE/T/TESForm.h"
#include "RE/T/TESNPC.h"
#include "RE/T/TESObjectARMO.h"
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
#include <limits>
#include <numbers>
#include <string>
#include <string_view>
#include <vector>

namespace Runtime
{
    namespace
    {
        // Starfield 1.16.244 (Address Library v21) MenuPaperDoll & BSMenu3D anchors
        // (matching OSF RE module ui.menu3d_paperdoll and OSF Bestiary CreatureStage).
        constexpr REL::ID kMenuPaperDollCtor{ 91208 };
        constexpr REL::ID kMenuPaperDollUpdateClearColor{ 91212 };
        constexpr REL::ID kMenuPaperDollUpdate{ 91213 };
        constexpr REL::ID kCreateMenuActor{ 91215 };
        constexpr REL::ID kCopyPlayerInventory{ 91216 };
        constexpr REL::ID kActorInitFromNpc{ 100449 };
        constexpr REL::ID kShouldAttachRefInCell{ 62690 };
        constexpr REL::ID kActorFinalizeMenu3D{ 1015336 };
        constexpr REL::ID kActorInitInventory{ 101312 };        // 0x14195dcc0 (Actor::InitInventory / UpdateEquipment)
        constexpr REL::ID kDrainQueuedEquips{ 102390 };         // 0x1419fa5d0 (AIProcess::DrainQueuedEquips)
        constexpr REL::ID kApplyObjectTemplate{ 41662 };
        constexpr REL::ID kIMenuPushScene{ 44195 };
        constexpr REL::ID kIMenuClearScenes{ 91357 };
        constexpr REL::ID kSceneState3Refresh{ 130596 };
        constexpr REL::ID kDORecordContainerPaperDollCell{ 909458 };

        template <class T>
        [[nodiscard]] inline T& MemberAt(void* a_base, const std::ptrdiff_t a_offset) noexcept
        {
            return *reinterpret_cast<T*>(static_cast<std::byte*>(a_base) + a_offset);
        }

        template <class T>
        [[nodiscard]] inline const T& MemberAt(const void* a_base, const std::ptrdiff_t a_offset) noexcept
        {
            return *reinterpret_cast<const T*>(static_cast<const std::byte*>(a_base) + a_offset);
        }

        template <class T>
        [[nodiscard]] inline T& MemberAt(const std::uintptr_t a_base, const std::ptrdiff_t a_offset) noexcept
        {
            return *reinterpret_cast<T*>(a_base + static_cast<std::uintptr_t>(a_offset));
        }

        struct PreparedDetour
        {
            std::uintptr_t targetAddr{ 0 };
            std::uintptr_t thunkAddr{ 0 };
            std::uintptr_t origTarget{ 0 };
            std::uintptr_t branchTarget{ 0 };
            std::size_t stolenBytes{ 0 };
            bool chained{ false };
            std::array<std::uint8_t, sizeof(REL::ASM::JMP5)> savedBytes{};
            void** origSlot{ nullptr };
        };

        [[nodiscard]] bool IsUnsafeRawPrologueEntry(const std::uint8_t* a_bytes) noexcept
        {
            const std::uint8_t b0 = a_bytes[0];
            if (b0 == 0xEB || b0 == 0xE8 || b0 == 0xCC || b0 == 0xC3 || b0 == 0xC2 || b0 == 0xFF) {
                return true;
            }
            if ((b0 >= 0x70 && b0 <= 0x7F) || (b0 >= 0xE0 && b0 <= 0xE3)) {
                return true;
            }
            if (b0 == 0x0F && a_bytes[1] >= 0x80 && a_bytes[1] <= 0x8F) {
                return true;
            }
            return false;
        }

        // Phase 1: inspect the entry site without mutating code or allocating trampoline memory.
        // Chains cleanly over existing JMP5 (0xE9) and JMP6/JMP14 (0xFF 0x25) detours from
        // earlier mods (e.g. OSF Bestiary) and rejects unexpected branch/trap prologues.
        template <std::size_t StolenBytes, class FnPtr>
        bool PrepareDetour(const REL::ID a_targetID, FnPtr a_thunk, FnPtr& a_origOut, PreparedDetour& a_out)
        {
            static_assert(StolenBytes >= sizeof(REL::ASM::JMP5));
            const auto targetAddr = a_targetID.address();
            if (!targetAddr) {
                return false;
            }

            a_out = PreparedDetour{};
            a_out.targetAddr = targetAddr;
            a_out.thunkAddr = reinterpret_cast<std::uintptr_t>(a_thunk);
            a_out.stolenBytes = StolenBytes;
            a_out.origSlot = reinterpret_cast<void**>(&a_origOut);

            const auto* bytes = reinterpret_cast<const std::uint8_t*>(targetAddr);
            std::memcpy(a_out.savedBytes.data(), bytes, a_out.savedBytes.size());

            if (bytes[0] == 0xE9) {
                std::int32_t rel32 = 0;
                std::memcpy(&rel32, bytes + 1, sizeof(rel32));
                const auto chainedTarget = static_cast<std::uintptr_t>(
                    static_cast<std::intptr_t>(targetAddr + sizeof(REL::ASM::JMP5)) + rel32);
                if (!chainedTarget) {
                    return false;
                }
                a_out.origTarget = chainedTarget;
                a_out.chained = true;
                return true;
            }

            if (bytes[0] == 0xFF && bytes[1] == 0x25) {
                std::int32_t disp32 = 0;
                std::memcpy(&disp32, bytes + 2, sizeof(disp32));
                const auto slotAddr = static_cast<std::uintptr_t>(
                    static_cast<std::intptr_t>(targetAddr + sizeof(REL::ASM::JMP6)) + disp32);
                if (!slotAddr) {
                    return false;
                }
                std::uintptr_t indirectTarget = 0;
                std::memcpy(&indirectTarget, reinterpret_cast<const void*>(slotAddr), sizeof(indirectTarget));
                if (!indirectTarget) {
                    return false;
                }
                a_out.origTarget = indirectTarget;
                a_out.chained = true;
                return true;
            }

            if (IsUnsafeRawPrologueEntry(bytes)) {
                REX::WARN("[NpcPreviewStage] unsupported entry opcode 0x{:02X} 0x{:02X} at 0x{:X}",
                    bytes[0], bytes[1], targetAddr);
                return false;
            }

            a_out.chained = false;
            return true;
        }

        // Phase 2: preflight trampoline capacity, build gateways/branches, then patch all
        // targets atomically with full rollback if any WriteSafe call fails.
        template <std::size_t N>
        bool CommitDetourBatch(std::array<PreparedDetour, N>& a_detours)
        {
            auto& trampoline = REL::GetTrampoline();
            std::size_t requiredBytes = 0;
            for (const auto& d : a_detours) {
                requiredBytes += sizeof(REL::ASM::JMP14); // allocate_branch5
                if (!d.chained) {
                    requiredBytes += d.stolenBytes + sizeof(REL::ASM::JMP14); // gateway
                }
            }
            if (trampoline.free_size() < requiredBytes) {
                REX::WARN("[NpcPreviewStage] insufficient trampoline space (need {}B, free {}B)",
                    requiredBytes, trampoline.free_size());
                return false;
            }

            for (auto& d : a_detours) {
                if (!d.chained) {
                    auto* gateway = static_cast<std::byte*>(trampoline.allocate(d.stolenBytes + sizeof(REL::ASM::JMP14)));
                    if (!gateway) {
                        return false;
                    }
                    std::memcpy(gateway, reinterpret_cast<const void*>(d.targetAddr), d.stolenBytes);
                    const REL::ASM::JMP14 jumpBack{ d.targetAddr + d.stolenBytes };
                    std::memcpy(gateway + d.stolenBytes, &jumpBack, sizeof(jumpBack));
                    ::FlushInstructionCache(::GetCurrentProcess(), gateway, d.stolenBytes + sizeof(REL::ASM::JMP14));
                    d.origTarget = reinterpret_cast<std::uintptr_t>(gateway);
                }

                d.branchTarget = trampoline.allocate_branch5(d.thunkAddr);
                const auto disp = static_cast<std::intptr_t>(d.branchTarget) -
                    static_cast<std::intptr_t>(d.targetAddr + sizeof(REL::ASM::JMP5));
                if (disp < std::numeric_limits<std::int32_t>::min() ||
                    disp > std::numeric_limits<std::int32_t>::max()) {
                    REX::WARN("[NpcPreviewStage] trampoline branch out of rel32 range for 0x{:X}", d.targetAddr);
                    for (auto& entry : a_detours) {
                        *entry.origSlot = nullptr;
                    }
                    return false;
                }
                *d.origSlot = reinterpret_cast<void*>(d.origTarget);
            }

            std::atomic_thread_fence(std::memory_order_release);
            for (std::size_t i = 0; i < N; ++i) {
                const REL::ASM::JMP5 jmp{ a_detours[i].targetAddr, a_detours[i].branchTarget };
                if (!REL::WriteSafeData(a_detours[i].targetAddr, jmp)) {
                    REX::WARN("[NpcPreviewStage] failed to write detour at 0x{:X}; rolling back", a_detours[i].targetAddr);
                    for (std::size_t j = i; j > 0; --j) {
                        const auto& prev = a_detours[j - 1];
                        (void)REL::WriteSafe(prev.targetAddr, prev.savedBytes.data(), prev.savedBytes.size());
                        ::FlushInstructionCache(::GetCurrentProcess(), reinterpret_cast<void*>(prev.targetAddr), prev.savedBytes.size());
                    }
                    for (auto& entry : a_detours) {
                        *entry.origSlot = nullptr;
                    }
                    return false;
                }
                ::FlushInstructionCache(::GetCurrentProcess(), reinterpret_cast<void*>(a_detours[i].targetAddr), sizeof(REL::ASM::JMP5));
            }
            return true;
        }

        struct BSMenu3DSceneView
        {
            std::byte pad00[0x18];
            RE::NiCamera* camera;       // 18
            std::byte pad20[0x08];
            std::uint32_t handle;       // 28
            std::byte pad2C[0x08];
            std::uint8_t compositeFlag; // 34
        };
        static_assert(offsetof(BSMenu3DSceneView, camera) == 0x18);
        static_assert(offsetof(BSMenu3DSceneView, compositeFlag) == 0x34);

        struct MenuPaperDollView
        {
            std::byte pad00[0x60];
            BSMenu3DSceneView* scene;  // 60
            std::byte pad68[0x48];
            RE::Actor* menuActor;      // B0
            std::byte padB8[0x0C];
            std::uint8_t state;        // C4
            std::byte padC5[0xBB];
            float rotation;            // 180
        };
        static_assert(offsetof(MenuPaperDollView, scene) == 0x60);
        static_assert(offsetof(MenuPaperDollView, menuActor) == 0xB0);
        static_assert(offsetof(MenuPaperDollView, state) == 0xC4);
        static_assert(offsetof(MenuPaperDollView, rotation) == 0x180);

        struct SceneDesc
        {
            float unk0{ 1.0f };
            float fovParam{ 0.0f };
            const void* name{ nullptr }; // BSFixedString::_data entry pointer, NOT c_str()
            std::uint32_t colorKey{ 0xFFFFFF };
            std::uint32_t unk14{ 0 };
        };
        static_assert(sizeof(SceneDesc) == 0x18);

        struct alignas(0x10) RawNiUpdateData
        {
            float time{ 0.0f };
            std::uint32_t pad04{ 0 };
            RE::NiCamera* camera{ nullptr };
            std::byte pad10[0x28]{};
            std::uint32_t flags{ 1 };
            std::uint32_t pad3C{ 0 };
            std::byte pad40[0x20]{};
        };
        static_assert(sizeof(RawNiUpdateData) == 0x60);

        constexpr std::size_t kDollObjectSize = 0x1B0;
        constexpr std::ptrdiff_t kIMenuScenesOffset = 0x98;
        constexpr std::ptrdiff_t kActorLoadStateByteOffset = 0xFC;
        constexpr std::ptrdiff_t kNpcTemplateCountOffset = 0x70;
        constexpr std::ptrdiff_t kArmoBipedSlotsOffset = 0x208; // BGSBipedObjectForm::bipedObjectSlots (1.16.244)
        // MenuActor 5-bit apparel visibility mask (ActorShouldShow*_DO:
        // 0x01=Spacesuit, 0x02=Helmet, 0x04=Pack, 0x08=ApparelBody, 0x10=ApparelHead).
        // CreateMenuActor zeroes +0x580/+0x584 to 0, which causes ApplyApparelVisibility
        // to cull ALL worn body armor/clothes unless a nonzero mask is requested.
        constexpr std::ptrdiff_t kMenuActorVisibleApparelMaskOffset = 0x580;
        constexpr std::ptrdiff_t kMenuActorRequestedApparelMaskOffset = 0x584;
        constexpr std::ptrdiff_t kMiddleHighCachedApparelMaskOffset = 0x570;
        constexpr std::uint32_t kApparelMaskCasualBody = 0x08u;     // clothes without hat
        constexpr std::uint32_t kApparelMaskSpacesuitBody = 0x05u;  // spacesuit + pack without helmet
        constexpr std::uint64_t kMaxApparelMaskWaitMs = 500;
        // High bits 35..37 are body/hand/face skin pieces (never strip as headwear).
        constexpr std::uint64_t kSkinBipedMask = (1ull << 35) | (1ull << 36) | (1ull << 37);
        constexpr std::uint64_t kHeadwearBipedMask = (1ull << 0) | (1ull << 1) | (1ull << 4);
        constexpr std::uint64_t kBodyApparelBipedMask = (1ull << 3) | (1ull << 5);
        constexpr std::uint32_t kSpacesuitBodyKeywordFormID = 0x0023C7C0;
        constexpr std::uint32_t kSpacesuitHelmetKeywordFormID = 0x0023C7C1;
        constexpr std::uint64_t kState2FallbackNudgeMs = 1500;
        constexpr std::uint64_t kHairCheckDelayMs = 300;
        constexpr std::uint64_t kCameraWriteSettleMs = 100;
        constexpr std::uint64_t kCameraAnchorSettleMs = 175;

        struct RawObjectInstance
        {
            RE::TESForm*                          object{ nullptr };
            RE::BSTSmartPointer<RE::TBO_InstanceData> instanceData{};
        };
        static_assert(sizeof(RawObjectInstance) == sizeof(RE::BGSObjectInstance));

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

        constexpr std::uint64_t kSwitchDebounceMs = 120;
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

        using DollVoidFn = void (*)(std::uintptr_t);
        using InitFromNpcFn = void (*)(std::uintptr_t, std::uintptr_t, std::uint8_t);
        using ShouldAttachRefFn = bool (*)(std::uintptr_t, std::uintptr_t);

        DollVoidFn g_origCreateMenuActor{ nullptr };
        DollVoidFn g_origCopyInventory{ nullptr };
        InitFromNpcFn g_origInitFromNpc{ nullptr };
        ShouldAttachRefFn g_origShouldAttachRefInCell{ nullptr };

        struct alignas(64) HookState
        {
            std::atomic<std::uintptr_t> liveMenuActor{ 0 };
            std::atomic<std::uintptr_t> creatingDoll{ 0 };
            std::atomic<std::uint32_t> createThreadId{ 0 };
            std::atomic<std::uint32_t> desiredApparelMask{ kApparelMaskCasualBody };
            std::atomic<std::uint32_t> lastInvCount{ 0 };
            std::atomic<std::uint32_t> lastWornCount{ 0 };
            std::uintptr_t targetNpcPtr{ 0 };
            bool inInitFromNpc{ false };
        };
        HookState g_hook{};

        [[nodiscard]] float WrapRadians(float a_rad) noexcept
        {
            a_rad = std::fmod(a_rad, kTwoPi);
            return a_rad < 0.0f ? (a_rad + kTwoPi) : a_rad;
        }

        [[nodiscard]] RE::NiAVObject* GetRefData3D(const RE::TESObjectREFR* a_refr) noexcept
        {
            if (!a_refr) return nullptr;
            const auto* loaded = MemberAt<const RE::LOADED_REF_DATA*>(a_refr, offsetof(RE::TESObjectREFR, loadedData));
            return loaded ? loaded->data3D.get() : nullptr;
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
            if (!a_obj) return;
            RawNiUpdateData upd{};
            upd.camera = a_camera;
            upd.flags = 1;
            const auto vtbl = MemberAt<std::uintptr_t>(a_obj, 0x00);
            if (!vtbl) return;
            using UpdateFn = void (*)(RE::NiAVObject*, RawNiUpdateData*);
            if (const auto updateWorldData = MemberAt<UpdateFn>(vtbl, 0x278)) {
                updateWorldData(a_obj, &upd);
            }
            if (const auto updateNode = MemberAt<UpdateFn>(vtbl, 0x248)) {
                updateNode(a_obj, &upd);
            }
        }

        // Frame the full standing NPC body (head-to-toe) while recording C_Head Z so zooming in
        // smoothly pans up onto the face and hair.
        [[nodiscard]] bool ComputeBodyAnchor(
            RE::NiAVObject* a_root,
            RE::NiPoint3& a_outCenter,
            float& a_outRadius,
            float& a_outHeadZ) noexcept
        {
            if (!a_root) return false;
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

        [[nodiscard]] std::string DescribeRootChildren(RE::NiAVObject* a_root) noexcept
        {
            std::string out;
            auto* node = a_root ? a_root->GetAsNiNode() : nullptr;
            if (!node || !node->children || node->childrenSize == 0 || node->childrenSize > 128) {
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
            std::string& a_outSummary) noexcept
        {
            a_outSummary.clear();
            if (!a_root) return false;
            auto* fgObj = a_root->GetObjectByName(RE::BSFixedString("BSFaceGenNiNodeSkinned"));
            auto* fgNode = fgObj ? fgObj->GetAsNiNode() : nullptr;
            if (!fgNode || !fgNode->children || fgNode->childrenSize == 0 || fgNode->childrenSize > 128) {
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

        void ClearMenuScenes(RE::IMenu* a_menu)
        {
            static REL::Relocation<void (*)(std::uintptr_t)> clearScenes{ kIMenuClearScenes };
            clearScenes(reinterpret_cast<std::uintptr_t>(a_menu) + kIMenuScenesOffset);
        }

        void PushMenuScene(RE::IMenu* a_menu, const std::uintptr_t a_sceneSharedPtrAddr)
        {
            static REL::Relocation<void (*)(std::uintptr_t, std::uintptr_t)> pushScene{ kIMenuPushScene };
            pushScene(reinterpret_cast<std::uintptr_t>(a_menu) + kIMenuScenesOffset, a_sceneSharedPtrAddr);
        }

        void RefreshMenuScene(BSMenu3DSceneView* a_scene)
        {
            static REL::Relocation<void (*)(BSMenu3DSceneView*)> refresh{ kSceneState3Refresh };
            refresh(a_scene);
        }
    }

    NpcPreviewStage& NpcPreviewStage::Get() noexcept
    {
        // Process-lifetime singleton; avoid releasing BSFixedString m_sceneName
        // during DLL_PROCESS_DETACH after BSStringPool teardown.
        static auto* instance = new NpcPreviewStage();
        return *instance;
    }

    bool NpcPreviewStage::Initialize()
    {
        if (m_ready) {
            return true;
        }

        const auto module = REX::FModule::GetExecutingModule();
        if (module.GetFileVersion() != REL::Version{ 1, 16, 244, 0 } ||
            !Util::AddressTable::Offset(kMenuPaperDollCtor.id()) ||
            !Util::AddressTable::Offset(kMenuPaperDollUpdateClearColor.id()) ||
            !Util::AddressTable::Offset(kMenuPaperDollUpdate.id()) ||
            !Util::AddressTable::Offset(kCreateMenuActor.id()) ||
            !Util::AddressTable::Offset(kCopyPlayerInventory.id()) ||
            !Util::AddressTable::Offset(kActorInitFromNpc.id()) ||
            !Util::AddressTable::Offset(kShouldAttachRefInCell.id()) ||
            !Util::AddressTable::Offset(kActorFinalizeMenu3D.id()) ||
            !Util::AddressTable::Offset(kActorInitInventory.id()) ||
            !Util::AddressTable::Offset(kDrainQueuedEquips.id()) ||
            !Util::AddressTable::Offset(kApplyObjectTemplate.id()) ||
            !Util::AddressTable::Offset(RE::ID::Actor::EquipItem.id()) ||
            !Util::AddressTable::Offset(RE::ID::ActorEquipManager::Singleton.id()) ||
            !Util::AddressTable::Offset(RE::ID::ActorEquipManager::UnequipObject.id()) ||
            !Util::AddressTable::Offset(RE::ID::Actor::UpdateAppearance.id()) ||
            !Util::AddressTable::Offset(kIMenuPushScene.id()) ||
            !Util::AddressTable::Offset(kIMenuClearScenes.id()) ||
            !Util::AddressTable::Offset(kSceneState3Refresh.id()) ||
            !Util::AddressTable::Offset(kDORecordContainerPaperDollCell.id())) {
            REX::WARN("[NpcPreviewStage] 3D preview bindings unverified on this runtime; using 2D fallback");
            m_stageState.store(PreviewStageState::kUnavailable, std::memory_order_release);
            return false;
        }

        std::array<PreparedDetour, 4> detours{};
        const bool preparedOk =
            PrepareDetour<5>(kCreateMenuActor, &NpcPreviewStage::CreateMenuActorThunk, g_origCreateMenuActor, detours[0]) &&
            PrepareDetour<5>(kCopyPlayerInventory, &NpcPreviewStage::CopyInventoryThunk, g_origCopyInventory, detours[1]) &&
            PrepareDetour<5>(kActorInitFromNpc, &NpcPreviewStage::InitFromNpcThunk, g_origInitFromNpc, detours[2]) &&
            PrepareDetour<7>(kShouldAttachRefInCell, &NpcPreviewStage::ShouldAttachRefInCellThunk, g_origShouldAttachRefInCell, detours[3]);

        if (!preparedOk || !CommitDetourBatch(detours)) {
            REX::WARN("[NpcPreviewStage] failed to install MenuPaperDoll preview detours; using 2D fallback");
            m_stageState.store(PreviewStageState::kUnavailable, std::memory_order_release);
            return false;
        }

        m_ready = true;
        m_stageState.store(PreviewStageState::kIdle, std::memory_order_release);
        REX::INFO("[NpcPreviewStage] 1.16.244 live 3D NPC portrait stage ready");
        return true;
    }

    void NpcPreviewStage::OnWorldReset() noexcept
    {
        m_worldGeneration.fetch_add(1, std::memory_order_acq_rel);
    }

    void NpcPreviewStage::OnWorldLoadState(const bool a_loading) noexcept
    {
        m_worldLoading.store(a_loading, std::memory_order_release);
    }

    void NpcPreviewStage::CreateMenuActorThunk(const std::uintptr_t a_doll)
    {
        const auto creating = g_hook.creatingDoll.load(std::memory_order_relaxed);
        if (creating == 0 || a_doll != creating) [[likely]] {
            if (g_origCreateMenuActor) {
                g_origCreateMenuActor(a_doll);
            }
            return;
        }

        auto* player = RE::PlayerCharacter::GetSingleton();
        const auto targetNpc = g_hook.targetNpcPtr;
        if (!player || !targetNpc) {
            if (g_origCreateMenuActor) {
                g_origCreateMenuActor(a_doll);
            }
            return;
        }

        auto& baseSlot = MemberAt<std::uintptr_t>(
            player,
            offsetof(RE::TESObjectREFR, data) + offsetof(RE::OBJ_REFR, objectReference));
        const auto savedBase = baseSlot;
        g_hook.inInitFromNpc = false;
        baseSlot = targetNpc;
        g_hook.createThreadId.store(::GetCurrentThreadId(), std::memory_order_release);

        const REX::TScopeExit restoreBase{ [&]() noexcept {
            g_hook.createThreadId.store(0, std::memory_order_release);
            g_hook.inInitFromNpc = false;
            baseSlot = savedBase;
        } };

        if (g_origCreateMenuActor) {
            g_origCreateMenuActor(a_doll);
        }
    }

    void NpcPreviewStage::InitFromNpcThunk(const std::uintptr_t a_actor, const std::uintptr_t a_npc, const std::uint8_t a_arg3)
    {
        const auto createTid = g_hook.createThreadId.load(std::memory_order_relaxed);
        if (createTid == 0 || createTid != ::GetCurrentThreadId()) [[likely]] {
            if (g_origInitFromNpc) {
                g_origInitFromNpc(a_actor, a_npc, a_arg3);
            }
            return;
        }
        if (g_hook.inInitFromNpc || !a_npc || a_npc != g_hook.targetNpcPtr || !a_actor) {
            if (g_origInitFromNpc) {
                g_origInitFromNpc(a_actor, a_npc, a_arg3);
            }
            return;
        }

        g_hook.inInitFromNpc = true;
        const REX::TScopeExit clearReentry{ []() noexcept { g_hook.inInitFromNpc = false; } };

        g_hook.liveMenuActor.store(a_actor, std::memory_order_release);
        if (g_origInitFromNpc) {
            g_origInitFromNpc(a_actor, a_npc, a_arg3);
        }

        const auto tplCount = MemberAt<std::uint32_t>(a_npc, kNpcTemplateCountOffset);
        if (tplCount > 0 && tplCount <= 64) {
            static REL::Relocation<bool (*)(std::uintptr_t, const void*, bool)> applyObjectTemplate{ kApplyObjectTemplate };
            if (applyObjectTemplate(a_actor, nullptr, true) && g_origInitFromNpc) {
                g_origInitFromNpc(a_actor, a_npc, a_arg3);
            }
        }
    }

    bool NpcPreviewStage::ShouldAttachRefInCellThunk(const std::uintptr_t a_cell, const std::uintptr_t a_refr)
    {
        const auto liveActor = g_hook.liveMenuActor.load(std::memory_order_relaxed);
        if (liveActor != 0 && a_refr == liveActor) [[unlikely]] {
            return true;
        }
        return g_origShouldAttachRefInCell ? g_origShouldAttachRefInCell(a_cell, a_refr) : false;
    }

    void NpcPreviewStage::CopyInventoryThunk(const std::uintptr_t a_doll)
    {
        const auto createTid = g_hook.createThreadId.load(std::memory_order_relaxed);
        if (createTid == 0 || createTid != ::GetCurrentThreadId() ||
            a_doll != g_hook.creatingDoll.load(std::memory_order_relaxed)) [[likely]] {
            if (g_origCopyInventory) {
                g_origCopyInventory(a_doll);
            }
            return;
        }

        auto* doll = reinterpret_cast<MenuPaperDollView*>(a_doll);
        auto* menuActor = doll->menuActor;
        if (!menuActor) {
            return;
        }
        g_hook.liveMenuActor.store(reinterpret_cast<std::uintptr_t>(menuActor), std::memory_order_release);

        // Initialize the MenuActor's inventory from its target TESNPC's default/sleep outfit
        // (natively resolving LVLI leveled lists and OMODs via Actor::InitInventory), then strip
        // pure headwear/helmets so face and hair remain unobstructed, and fall back to body skin
        // if the NPC has no body outfit.
        try {
            static REL::Relocation<void (*)(RE::Actor*, bool, bool)> actorInitInventory{ kActorInitInventory };
            actorInitInventory(menuActor, false, true);

            if (menuActor->currentProcess) {
                static REL::Relocation<void (*)(RE::AIProcess*, RE::Actor*)> drainQueuedEquips{ kDrainQueuedEquips };
                drainQueuedEquips(menuActor->currentProcess, menuActor);
            }

            auto* suitBodyKw = RE::TESForm::LookupByID<RE::BGSKeyword>(kSpacesuitBodyKeywordFormID);
            auto* suitHelmKw = RE::TESForm::LookupByID<RE::BGSKeyword>(kSpacesuitHelmetKeywordFormID);
            auto* helmKw = RE::TESForm::LookupByEditorID<RE::BGSKeyword>("ArmorTypeHelmet");
            auto* apparelHeadKw = RE::TESForm::LookupByEditorID<RE::BGSKeyword>("ArmorTypeApparelHead");
            auto* apparelBodyKw = RE::TESForm::LookupByEditorID<RE::BGSKeyword>("ArmorTypeApparelBody");

            std::vector<RawObjectInstance> headwearToUnequip;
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
                        const auto bipedMask = MemberAt<std::uint64_t>(item.object, kArmoBipedSlotsOffset);
                        const bool isSkin = (bipedMask & kSkinBipedMask) != 0 && (bipedMask & ~kSkinBipedMask) == 0;
                        const bool isSuitBody = armor && suitBodyKw && armor->HasKeyword(suitBodyKw);
                        const bool isApparelBody =
                            (armor && apparelBodyKw && armor->HasKeyword(apparelBodyKw)) ||
                            (bipedMask & kBodyApparelBipedMask) != 0;
                        const bool isHeadKw = armor && (
                            (suitHelmKw && armor->HasKeyword(suitHelmKw)) ||
                            (helmKw && armor->HasKeyword(helmKw)) ||
                            (apparelHeadKw && armor->HasKeyword(apparelHeadKw)));
                        const bool isPureHeadwear =
                            !isSkin && !isSuitBody && !isApparelBody &&
                            (isHeadKw || (bipedMask & kHeadwearBipedMask) != 0);

                        if (isPureHeadwear) {
                            headwearToUnequip.push_back(RawObjectInstance{ item.object, item.instanceData });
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

            if (!headwearToUnequip.empty()) {
                if (auto* equipMgr = RE::ActorEquipManager::GetSingleton()) {
                    for (const auto& inst : headwearToUnequip) {
                        equipMgr->UnequipObject(
                            menuActor,
                            reinterpret_cast<const RE::BGSObjectInstance&>(inst),
                            nullptr,
                            false,
                            true,
                            false,
                            false,
                            nullptr);
                    }
                }
            }

            if (wornBodyItems == 0) {
                if (auto* npc = reinterpret_cast<RE::TESNPC*>(g_hook.targetNpcPtr)) {
                    if (auto* skin = npc->GetSkin()) {
                        menuActor->EquipItem(skin, false, true);
                        if (menuActor->currentProcess) {
                            static REL::Relocation<void (*)(RE::AIProcess*, RE::Actor*)> drainQueuedEquips{ kDrainQueuedEquips };
                            drainQueuedEquips(menuActor->currentProcess, menuActor);
                        }
                        ++wornBodyItems;
                    }
                }
            }

            // Choose the 5-bit apparel visibility mask: show casual body apparel (0x08) by
            // default, or spacesuit + pack (0x05) when the NPC only wears a spacesuit. Leave
            // MenuActor::visible (+0x580) at 0 so MenuPaperDoll::Update executes
            // ApplyApparelVisibility once data3D exists in state 3.
            const std::uint32_t desiredMask =
                (wornSpacesuitBody && !wornCasualBody) ? kApparelMaskSpacesuitBody : kApparelMaskCasualBody;
            g_hook.desiredApparelMask.store(desiredMask, std::memory_order_release);
            g_hook.lastInvCount.store(static_cast<std::uint32_t>(totalItems), std::memory_order_release);
            g_hook.lastWornCount.store(static_cast<std::uint32_t>(wornBodyItems), std::memory_order_release);

            if (auto* proc = menuActor->currentProcess) {
                if (auto* middleHigh = MemberAt<void*>(proc, 0x08)) {
                    MemberAt<std::uint32_t>(middleHigh, kMiddleHighCachedApparelMaskOffset) = desiredMask;
                }
            }

            REX::DEBUG("[NpcPreviewStage] MenuActor outfit init: inv={} wornBody={} strippedHead={} mask=0x{:02X}",
                totalItems, wornBodyItems, headwearToUnequip.size(), desiredMask);
        } catch (...) {
            REX::WARN("[NpcPreviewStage] exception while equipping NPC outfit on MenuActor");
        }

        static REL::Relocation<void (*)(const RE::Actor*, std::uint8_t)> actorFinalize{ kActorFinalizeMenu3D };
        actorFinalize(menuActor, 1);
    }

    void NpcPreviewStage::SelectNpc(const std::uint32_t a_npcFormID, const bool a_forceReload)
    {
        if (!m_ready || a_npcFormID == 0) {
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

    void NpcPreviewStage::ResetView()
    {
        m_yawOffset.store(0.0f, std::memory_order_release);
        m_pitchOffset.store(0.0f, std::memory_order_release);
        m_zoomOffset.store(0.0f, std::memory_order_release);
    }

    void NpcPreviewStage::Clear()
    {
        m_desiredFormID.store(0, std::memory_order_release);
        m_yawOffset.store(0.0f, std::memory_order_release);
        m_pitchOffset.store(0.0f, std::memory_order_release);
        m_zoomOffset.store(0.0f, std::memory_order_release);
        if (m_ready) {
            m_stageState.store(PreviewStageState::kIdle, std::memory_order_release);
        }
    }

    void NpcPreviewStage::DestroyDoll(RE::IMenu* a_menu, const bool a_clearAttachedScenes)
    {
        if (m_sceneAttached && a_clearAttachedScenes) {
            // Only clear scenes on a caller-supplied live menu pointer matching m_attachedMenu;
            // never dereference a stale m_attachedMenu pointer if a prior menu exited unexpectedly.
            if (a_menu && a_menu == m_attachedMenu) {
                ClearMenuScenes(a_menu);
            }
        }
        m_sceneAttached = false;
        m_attachedMenu = nullptr;

        if (m_doll != 0) {
            const auto doll = m_doll;
            m_doll = 0;
            g_hook.creatingDoll.store(0, std::memory_order_release);
            g_hook.liveMenuActor.store(0, std::memory_order_release);
            g_hook.createThreadId.store(0, std::memory_order_release);
            g_hook.inInitFromNpc = false;
            if (const auto vtbl = MemberAt<std::uintptr_t>(doll, 0x00)) {
                if (const auto dtor = MemberAt<void* (*)(std::uintptr_t, std::uint32_t)>(vtbl, 0x00)) {
                    dtor(doll, 1);
                }
            }
        }

        g_hook.targetNpcPtr = 0;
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
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!m_ready || !a_menu || a_npcFormID == 0 || m_worldLoading.load(std::memory_order_acquire) ||
            !player || !player->parentCell) {
            m_stageState.store(PreviewStageState::kUnavailable, std::memory_order_release);
            return;
        }

        auto* form = RE::TESForm::LookupByID(a_npcFormID);
        auto* npc = form ? form->As<RE::TESNPC>() : nullptr;
        if (!npc) {
            m_failedFormID = a_npcFormID;
            m_failedRevision = m_desiredRevision.load(std::memory_order_acquire);
            m_stageState.store(PreviewStageState::kFailed, std::memory_order_release);
            return;
        }

        const auto doCellRecord = kDORecordContainerPaperDollCell.address();
        const auto* cell = MemberAt<const RE::TESForm*>(doCellRecord, 0x48);
        if (!cell || cell->GetFormType() != RE::FormType::kCELL) {
            m_failedFormID = a_npcFormID;
            m_failedRevision = m_desiredRevision.load(std::memory_order_acquire);
            m_stageState.store(PreviewStageState::kFailed, std::memory_order_release);
            return;
        }

        auto* memMgr = RE::MemoryManager::GetSingleton();
        void* mem = memMgr ? memMgr->Allocate(kDollObjectSize, 0x10, false) : nullptr;
        if (!mem) {
            m_failedFormID = a_npcFormID;
            m_failedRevision = m_desiredRevision.load(std::memory_order_acquire);
            m_stageState.store(PreviewStageState::kFailed, std::memory_order_release);
            return;
        }
        std::memset(mem, 0, kDollObjectSize);

        m_sceneName = "OSFIdentity3D";
        SceneDesc desc{};
        static_assert(sizeof(RE::BSFixedString) == sizeof(void*));
        std::memcpy(&desc.name, &m_sceneName, sizeof(void*));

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

        static REL::Relocation<void* (*)(void*, std::uintptr_t, void*, SceneDesc*, std::uint8_t)> dollCtor{ kMenuPaperDollCtor };
        g_hook.targetNpcPtr = reinterpret_cast<std::uintptr_t>(npc);
        g_hook.creatingDoll.store(reinterpret_cast<std::uintptr_t>(mem), std::memory_order_release);
        {
            const REX::TScopeExit clearCreating{ []() noexcept {
                g_hook.creatingDoll.store(0, std::memory_order_release);
                g_hook.targetNpcPtr = 0;
            } };
            dollCtor(mem, doCellRecord, nullptr, &desc, 0);
        }
        m_doll = reinterpret_cast<std::uintptr_t>(mem);
    }

    void NpcPreviewStage::UpdateCameraFraming(
        const std::uintptr_t a_sceneAddr,
        const std::uintptr_t a_data3DAddr,
        const std::uint64_t a_nowMs)
    {
        auto* scene = reinterpret_cast<BSMenu3DSceneView*>(a_sceneAddr);
        auto* data3D = reinterpret_cast<RE::NiAVObject*>(a_data3DAddr);
        if (!scene || !data3D || !scene->camera) {
            return;
        }

        const std::uint64_t state3ElapsedMs = (m_state3StartMs != 0 && a_nowMs >= m_state3StartMs)
            ? (a_nowMs - m_state3StartMs)
            : 0;
        auto* camera = scene->camera;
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
            if (ComputeBodyAnchor(data3D, anchor, radius, headZ)) {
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
        RefreshMenuScene(scene);

        m_cachedTanHalfX = tanHalfX;
        m_cachedTanHalfY = tanHalfY;
        m_appliedNear = nearPlane;
        m_appliedCamPos = camPos;
        m_cameraApplied = true;
    }

    void NpcPreviewStage::Tick(RE::IMenu* a_menu)
    {
        if (!m_ready || !a_menu) {
            return;
        }
        if (m_attachedMenu && m_attachedMenu != a_menu) {
            DestroyDoll(nullptr, false);
        }
        if (m_worldLoading.load(std::memory_order_acquire)) {
            if (m_doll != 0) {
                DestroyDoll(a_menu);
            }
            m_stageState.store(PreviewStageState::kUnavailable, std::memory_order_release);
            return;
        }
        if (m_doll != 0 && m_spawnedWorldGen != m_worldGeneration.load(std::memory_order_acquire)) {
            DestroyDoll(a_menu);
        }

        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!player || !player->parentCell) {
            if (m_doll != 0) {
                DestroyDoll(a_menu);
            }
            m_stageState.store(PreviewStageState::kUnavailable, std::memory_order_release);
            return;
        }

        const auto desired = m_desiredFormID.load(std::memory_order_acquire);
        const auto desiredRev = m_desiredRevision.load(std::memory_order_acquire);
        if (desired == 0) {
            if (m_doll != 0) {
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
            if (m_doll == 0 || (nowMs >= selectMs && (nowMs - selectMs) >= kSwitchDebounceMs)) {
                DestroyDoll(a_menu);
                SpawnDoll(a_menu, desired);
            }
        }

        if (m_doll == 0) {
            return;
        }

        auto* doll = reinterpret_cast<MenuPaperDollView*>(m_doll);
        const auto preState = doll->state;
        auto* preActor = doll->menuActor;

        if (preState == 1 && preActor) {
            if (m_state1StartMs == 0) {
                m_state1StartMs = nowMs;
            }
            if (nowMs >= m_state1StartMs && (nowMs - m_state1StartMs) >= kMaxLoadWaitMs) {
                REX::WARN("[NpcPreviewStage] timed out in state 1 for npc=0x{:08X}", m_spawnedFormID);
                m_failedFormID = m_spawnedFormID;
                m_failedRevision = m_spawnedRevision;
                DestroyDoll(a_menu);
                m_stageState.store(PreviewStageState::kFailed, std::memory_order_release);
                return;
            }
        }

        if (preState == 2 && preActor) {
            if (m_state2StartMs == 0) {
                m_state2StartMs = nowMs;
            }
            if (GetRefData3D(preActor)) {
                if (m_state2Data3DStartMs == 0) {
                    m_state2Data3DStartMs = nowMs;
                }
                auto& lsByte = MemberAt<std::uint8_t>(preActor, kActorLoadStateByteOffset);
                // Let human MenuActors reach loadedState==3 naturally so async hair/outfit
                // attachments finish; only nudge as a fallback if a non-standard NPC stalls.
                if (!m_nudgedState2 &&
                    nowMs >= m_state2Data3DStartMs &&
                    (nowMs - m_state2Data3DStartMs) >= kState2FallbackNudgeMs &&
                    (lsByte & 7u) != 3u) {
                    lsByte = static_cast<std::uint8_t>((lsByte & ~7u) | 3u);
                    m_nudgedState2 = true;
                }
            }
            if (nowMs >= m_state2StartMs && (nowMs - m_state2StartMs) >= kMaxLoadWaitMs) {
                REX::WARN("[NpcPreviewStage] timed out in state 2 for npc=0x{:08X}", m_spawnedFormID);
                m_failedFormID = m_spawnedFormID;
                m_failedRevision = m_spawnedRevision;
                DestroyDoll(a_menu);
                m_stageState.store(PreviewStageState::kFailed, std::memory_order_release);
                return;
            }
        }

        const std::uint32_t desiredMask = g_hook.desiredApparelMask.load(std::memory_order_acquire);
        if (preState == 3) {
            doll->rotation = kInitialPortraitYaw - m_yawOffset.load(std::memory_order_acquire);
            if (preActor && GetRefData3D(preActor)) {
                // Request the nonzero 5-bit apparel mask before MenuPaperDoll::Update so it runs
                // ApplyApparelVisibility while data3D is live and un-culls the worn body outfit.
                if (MemberAt<std::uint32_t>(preActor, kMenuActorVisibleApparelMaskOffset) != desiredMask) {
                    MemberAt<std::uint32_t>(preActor, kMenuActorRequestedApparelMaskOffset) = desiredMask;
                }
            }
        }

        static REL::Relocation<void (*)(std::uintptr_t)> dollUpdate{ kMenuPaperDollUpdate };
        if (preState == 0) {
            auto* targetNpc = RE::TESForm::LookupByID<RE::TESNPC>(m_spawnedFormID);
            if (!targetNpc) {
                m_failedFormID = m_spawnedFormID;
                m_failedRevision = m_spawnedRevision;
                DestroyDoll(a_menu);
                m_stageState.store(PreviewStageState::kFailed, std::memory_order_release);
                return;
            }
            g_hook.targetNpcPtr = reinterpret_cast<std::uintptr_t>(targetNpc);
            g_hook.creatingDoll.store(m_doll, std::memory_order_release);
        }
        {
            const REX::TScopeExit clearCreating{ [&]() noexcept {
                if (preState == 0) {
                    g_hook.creatingDoll.store(0, std::memory_order_release);
                    g_hook.targetNpcPtr = 0;
                }
            } };
            dollUpdate(m_doll);
        }

        const auto postState = doll->state;
        m_lastDollState = postState;
        if (postState == 3) {
            auto* scene = doll->scene;
            auto* menuActor = doll->menuActor;
            auto* data3D = GetRefData3D(menuActor);
            if (!m_sceneAttached) {
                if (menuActor && data3D) {
                    const auto visibleMask = MemberAt<std::uint32_t>(menuActor, kMenuActorVisibleApparelMaskOffset);
                    if (visibleMask != desiredMask) {
                        if (m_apparelWaitStartMs == 0) {
                            m_apparelWaitStartMs = nowMs;
                        }
                        if (nowMs >= m_apparelWaitStartMs && (nowMs - m_apparelWaitStartMs) < kMaxApparelMaskWaitMs) {
                            MemberAt<std::uint32_t>(menuActor, kMenuActorRequestedApparelMaskOffset) = desiredMask;
                            return;
                        }
                    }
                }
                static REL::Relocation<void (*)(std::uintptr_t)> updateClearColor{ kMenuPaperDollUpdateClearColor };
                ClearMenuScenes(a_menu);
                PushMenuScene(a_menu, reinterpret_cast<std::uintptr_t>(&doll->scene));
                updateClearColor(m_doll);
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
                const auto visMask = MemberAt<std::uint32_t>(menuActor, kMenuActorVisibleApparelMaskOffset);
                const auto reqMask = MemberAt<std::uint32_t>(menuActor, kMenuActorRequestedApparelMaskOffset);
                std::uint32_t cachedMask = 0;
                if (auto* proc = menuActor->currentProcess) {
                    if (auto* middleHigh = MemberAt<void*>(proc, 0x08)) {
                        cachedMask = MemberAt<std::uint32_t>(middleHigh, kMiddleHighCachedApparelMaskOffset);
                    }
                }
                const auto rootChildren = DescribeRootChildren(data3D);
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
                m_state3StartMs != 0 &&
                nowMs >= m_state3StartMs &&
                (nowMs - m_state3StartMs) >= kHairCheckDelayMs &&
                menuActor && data3D) {
                m_hairRecoveryAttempted = true;
                auto* npc = RE::TESForm::LookupByID<RE::TESNPC>(m_spawnedFormID);
                bool expectsHair = false;
                const auto expectedHairNames = CollectExpectedHairNames(npc, expectsHair);
                if (expectsHair) {
                    std::string fgChildren;
                    if (!FaceGenNodeHasHairGeometry(data3D, expectedHairNames, fgChildren)) {
                        REX::INFO("[NpcPreviewStage] hair missing on MenuActor for npc=0x{:08X} (facegen=[{}]); requesting UpdateAppearance rebuild",
                            m_spawnedFormID, fgChildren);
                        if (auto* proc = menuActor->currentProcess) {
                            if (auto* middleHigh = MemberAt<void*>(proc, 0x08)) {
                                MemberAt<std::uint16_t>(middleHigh, 0x582) |= 4u;
                            }
                        }
                        menuActor->UpdateAppearance(false, 0, true);
                    }
                }
            }
            UpdateCameraFraming(
                reinterpret_cast<std::uintptr_t>(scene),
                reinterpret_cast<std::uintptr_t>(data3D),
                nowMs);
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
