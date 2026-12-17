#include "FaceTextureCompositor.h"
#include "Util/AddressTable.h"
#include "Util/Log.h"
#include "PublicationTicket.h"

#include "RuntimeSafety.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstring>
#include <new>
#include <unordered_map>

namespace Runtime
{
    namespace
    {
        constexpr std::size_t kOutputSize = 0x48;
        constexpr std::size_t kOwnerReferenceCountOffset = 0x0;
        constexpr std::size_t kRequestCountOffset = 0x38;

        struct ContractSite
        {
            std::string_view name;
            REL::ID functionID;
            std::ptrdiff_t offset;
            std::array<std::uint8_t, 25> expected;
            std::size_t size;
        };

        // 1.16.244: the original CharGen state machine proves the submission argument order, output layout, readiness/finalization entry points, and output cleanup routine used below.
        constexpr std::array kContractSites{
            ContractSite{ "CharGen.facePart", REL::ID(69552), 0x61, { 0x8B, 0xD7, 0x48, 0x8B, 0xCB, 0xE8, 0x95, 0xD4, 0xF4, 0xFF, 0x48, 0x85, 0xC0, 0x74, 0x32, 0x48, 0x8B, 0x48, 0x70 }, 19 },
            ContractSite{ "CharGen.geometry", REL::ID(69662), 0xC, { 0x48, 0x8B, 0xCA, 0xFF, 0x50, 0x50, 0x48, 0x85, 0xC0 }, 9 },
            ContractSite{ "CharGen.outputs", REL::ID(69597), 0x1B2, { 0x4C, 0x8D, 0x3D, 0xBF, 0x3B, 0x17, 0x05 }, 7 },
            ContractSite{ "FaceMaterial.queue", REL::ID(1015376), 0x24, { 0x48, 0x8B, 0x05, 0x55, 0xBA, 0x46, 0x05, 0x48, 0x83, 0xC0, 0x10 }, 11 },
            ContractSite{ "FaceMaterial.retain", REL::ID(1015376), 0x8B, { 0x4C, 0x8B, 0x3D, 0xB6, 0x0C, 0x17, 0x05, 0x4D, 0x85, 0xFF, 0x74, 0x06, 0xF0, 0x41, 0x0F, 0xC1, 0x4F, 0x14 }, 18 },
            ContractSite{ "FaceMaterial.release", REL::ID(1015376), 0x126, { 0x49, 0x8B, 0x07, 0x49, 0x8B, 0xCF, 0xFF, 0x50, 0x08 }, 9 },
            ContractSite{ "FaceMaterial.allocate", REL::ID(1015376), 0xAA, { 0xBA, 0xE0, 0x00, 0x00, 0x00, 0xE8, 0x6C, 0x58, 0xA5, 0x01 }, 10 },
            ContractSite{ "FaceMaterial.dispatch", REL::ID(1015376), 0xF0, { 0xE8, 0x3B, 0x19, 0x68, 0xFF, 0x4C, 0x8B, 0xC0, 0x48, 0x8D, 0x54, 0x24, 0x40, 0x48, 0x8B, 0xCB, 0xE8, 0xCB, 0x5F, 0xA5, 0x01 }, 21 },
            ContractSite{ "FaceMaterial.wake", REL::ID(1015376), 0x10A, { 0x48, 0x8B, 0x48, 0x30, 0x48, 0x8B, 0x89, 0x38, 0x02, 0x00, 0x00, 0x48, 0x85, 0xC9, 0x74, 0x07, 0x48, 0x8B, 0x01, 0xFF, 0x50, 0x10 }, 22 },
            ContractSite{ "FaceMaterial.ownsTextures", REL::ID(40881), 0xEB, { 0x49, 0x8B, 0x0E, 0x48, 0x85, 0xC9, 0x74, 0x09, 0x8B, 0xC7, 0xF0, 0x0F, 0xC1, 0x41, 0x14, 0xEB, 0x03, 0x48, 0x8B, 0xCD }, 20 },
            ContractSite{ "FaceMaterial.optionalSignal", REL::ID(1015375), 0x10D, { 0x48, 0x8B, 0x87, 0xD8, 0x00, 0x00, 0x00, 0x48, 0x85, 0xC0, 0x74, 0x03, 0xC6, 0x00, 0x00 }, 15 },
            ContractSite{ "CharGen.submitCall", REL::ID(69553), 0x1CB, { 0x45, 0x33, 0xC9, 0x4C, 0x8D, 0x05, 0x3B, 0x71, 0x17, 0x05, 0x48, 0x8B, 0x97, 0x28, 0x5B, 0x00, 0x00, 0x49, 0x8B, 0xCA, 0xE8, 0xBC, 0x33, 0x00, 0x00 }, 25 },
            ContractSite{ "CharGen.publicationBarrier", REL::ID(69553), 0x380, { 0x40, 0x38, 0x2D, 0xC9, 0x6F, 0x17, 0x05 }, 7 },
            ContractSite{ "CharGen.outputConstructorCall", REL::ID(69538), 0xA7, { 0x48, 0x8D, 0x8F, 0x90, 0x5B, 0x00, 0x00, 0xE8, 0x6D, 0xD2, 0x00, 0x00 }, 12 },
            ContractSite{ "FaceTextureComposite.ready", REL::ID(69633), 0x0, { 0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x7C, 0x24, 0x10, 0x48, 0x8B, 0x41, 0x30, 0x41, 0xB3 }, 16 },
            ContractSite{ "FaceTextureComposite.finalize", REL::ID(69634), 0x0, { 0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57, 0x48, 0x81, 0xEC, 0xB0, 0x00 }, 16 },
            ContractSite{ "FaceTextureComposite.construct", REL::ID(69637), 0x0, { 0x48, 0x89, 0x5C, 0x24, 0x10, 0x48, 0x89, 0x6C, 0x24, 0x18, 0x48, 0x89, 0x4C, 0x24, 0x08, 0x56 }, 16 },
            ContractSite{ "FaceTextureComposite.destroyRequests", REL::ID(40952), 0x0, { 0x48, 0x89, 0x5C, 0x24, 0x18, 0x56, 0x48, 0x83, 0xEC, 0x20, 0x83, 0x79, 0x30, 0x00, 0x48, 0x8B }, 16 }
        };

        using ConstructOutput = void (*)(void*);
        using SubmitComposite = void (*)(RE::TESNPC*, void*, void*, bool);
        using CompositeReady = bool (*)(void*);
        using FinalizeComposite = void (*)(void*);
        using DestroyRequests = void (*)(void*);

        using Position = PublicationTicket::Position;
        struct UpdateQueue
        {
            Position* published{};
            Position* consumed{};

            static Position Read(Position* cursor) noexcept
            {
                return cursor ? std::atomic_ref<Position>(*cursor).load(std::memory_order_acquire) :
                                PublicationTicket::invalid;
            }
        };
        UpdateQueue updates;

        using Textures = std::array<void*, 4>;
        // Native drain only. One owning set per configured template, independent
        // of world references. Never release renderer resources from DLL detach.
        std::unordered_map<std::uint32_t, Textures> templateTextures;

        Textures CurrentTextures()
        {
            static REL::Relocation<std::uintptr_t> slots{ REL::ID(910760) };
            Textures values{};
            std::memcpy(values.data(), reinterpret_cast<const void*>(slots.address()), sizeof(values));
            return values;
        }

        template <class T>
        T ReadAt(const void* object, std::size_t offset)
        {
            T value;
            std::memcpy(&value, static_cast<const std::byte*>(object) + offset, sizeof(T));
            return value;
        }

        template <class T>
        T Virtual(const void* object, std::size_t slot)
        {
            return ReadAt<T>(ReadAt<void*>(object, 0), slot * sizeof(void*));
        }

        UpdateQueue FindUpdateQueue()
        {
            const auto module = REX::FModule::GetExecutingModule();
            if (module.GetFileVersion() != REL::Version{ 1, 16, 244, 0 }) return {};
            const auto offsets = Util::AddressTable::Offsets();
            const auto data = module.GetSection(".data");
            const auto code = module.GetSection(".text");
            const auto address = [&](std::size_t id, const REX::FModuleSection& section, std::size_t bytes) {
                if (id >= offsets.size() || !offsets[id] || bytes > section.GetSize()) return std::uintptr_t{};
                const auto offset = offsets[id] - static_cast<std::uintptr_t>(section.GetOffset());
                return offset <= section.GetSize() - bytes ? section.GetAddress() + offset : std::uintptr_t{};
            };
            // Check the actual enqueue call and both cursor stores, including
            // their RIP-relative destinations. Never follow a queue slot.
            const auto finalize = address(69634, code, 0x4C);
            const auto push = address(54145, code, 0x182);
            const auto drain = address(54146, code, 0x154);
            const auto published = address(821725, data, sizeof(Position));
            const auto consumed = address(821728, data, sizeof(Position));
            if (!finalize || !push || !drain || !published || !consumed ||
                published % alignof(Position) || consumed % alignof(Position) || published == consumed) return {};
            const auto matches = [](std::uintptr_t site, std::string_view op, std::uintptr_t target) {
                if (std::memcmp(reinterpret_cast<const void*>(site), op.data(), op.size()) != 0) return false;
                std::int32_t displacement{};
                std::memcpy(&displacement, reinterpret_cast<const void*>(site + op.size()), sizeof(displacement));
                return site + op.size() + sizeof(displacement) + displacement == target;
            };
            if (!matches(finalize + 0x47, "\xE8", push) ||
                !matches(push + 0x17B, "\x48\x87\x05", published) ||
                !matches(drain + 0x14D, "\x48\x89\x05", consumed)) return {};
            return { reinterpret_cast<Position*>(published), reinterpret_cast<Position*>(consumed) };
        }

        [[nodiscard]] bool InsideNativeDrain(const std::string_view a_operation) noexcept
        {
            const auto drainOwnerTid = RE::BSService::TaskQueue::GetDrainOwnerThreadID();
            const auto currentTid = REX::W32::GetCurrentThreadId();
            if (drainOwnerTid != 0 && currentTid == drainOwnerTid) {
                return true;
            }

            REX::CRITICAL("[FaceTextureCompositor] {} refused outside the native main-thread queue drain (currentTid={} drainOwnerTid={})",
                a_operation, currentTid, drainOwnerTid);
            KillRuntime("face-texture composition was requested outside the native main-thread queue");
            return false;
        }

        [[nodiscard]] std::uint32_t RequestCount(const FaceTextureComposite* a_composite) noexcept;
        [[nodiscard]] std::uint32_t OwnerReferenceCount(const FaceTextureComposite* a_composite) noexcept;

    }

    struct alignas(16) FaceTextureComposite
    {
        std::array<std::byte, kOutputSize> storage{};
        PublicationTicket update;
        Textures targets{};
        bool submitted{ false };
        bool finalized{ false };
    };

    static_assert(alignof(FaceTextureComposite) >= alignof(void*));

    namespace
    {
        std::uint32_t RequestCount(const FaceTextureComposite* a_composite) noexcept
        {
            std::uint32_t count = 0;
            if (a_composite) {
                std::memcpy(&count, a_composite->storage.data() + kRequestCountOffset, sizeof(count));
            }
            return count;
        }

        std::uint32_t OwnerReferenceCount(const FaceTextureComposite* a_composite) noexcept
        {
            std::uint32_t count = 0;
            if (a_composite) {
                std::memcpy(&count, a_composite->storage.data() + kOwnerReferenceCountOffset, sizeof(count));
            }
            return count;
        }
    }

    bool PreflightFaceTextureCompositorContract() noexcept
    {
        // Private render-task ABI. Confirm the mapped callees of the gated
        // edges as well as the globals before constructing REL relocations.
        if (REX::FModule::GetExecutingModule().GetFileVersion() != REL::Version{ 1, 16, 244, 0 } ||
            Util::AddressTable::Offset(68105) != 0xCD5F50 || Util::AddressTable::Offset(40881) != 0x410B40 ||
            Util::AddressTable::Offset(137322) != 0x27E4A30 || Util::AddressTable::Offset(137332) != 0x27E51E0 ||
            Util::AddressTable::Offset(944382) != 0x61FAB90 || Util::AddressTable::Offset(910760) != 0x5EFFE58 ||
            Util::AddressTable::Offset(910759) != 0x5EFFE50 || Util::AddressTable::Offset(1141378) != 0x5EFFE90 ||
            Util::AddressTable::Offset(69597) != 0xD8C0E0) return false;
        bool valid = true;
        for (const auto& site : kContractSites) {
            if (!Util::AddressTable::Offset(site.functionID.id())) return false;
            const REL::Relocation<std::uintptr_t> location{ site.functionID, site.offset };
            if (std::memcmp(reinterpret_cast<const void*>(location.address()), site.expected.data(), site.size) != 0) {
                REX::CRITICAL("[FaceTextureCompositor] byte gate failed at '{}' (Address Library ID {} + 0x{:X})",
                    site.name, site.functionID.id(), site.offset);
                valid = false;
            }
        }
        if (valid) {
            updates = FindUpdateQueue();
            REX::INFO("[FaceTextureCompositor] renderer queue tracking={}", updates.published != nullptr);
        }
        return valid;
    }

    bool NeedsFaceTextureComposite(const RE::TESNPC* a_npc) noexcept
    {
        return a_npc && !a_npc->tintAVMData.empty();
    }

    FaceTextureComposite* CreateFaceTextureComposite() noexcept
    {
        if (!IsRuntimeOperational() || !InsideNativeDrain("output construction")) {
            return nullptr;
        }

        auto* composite = new (std::nothrow) FaceTextureComposite{};
        if (!composite) {
            REX::ERROR("[FaceTextureCompositor] could not allocate the 0x{:X}-byte output carrier", kOutputSize);
            return nullptr;
        }

        static REL::Relocation<ConstructOutput> construct{ REL::ID(69637) };
        construct(composite->storage.data());
        if (OwnerReferenceCount(composite) != 0 || RequestCount(composite) != 0) {
            REX::CRITICAL("[FaceTextureCompositor] newly constructed output carrier violated its empty unowned state");
            delete composite;
            KillRuntime("the engine face-texture output constructor violated its empty-state contract");
            return nullptr;
        }

        // The engine constructor creates an unowned carrier. CharGen acquires one owner reference immediately after construction, and heap carriers are destroyed when this count transitions from one to zero.
        constexpr std::uint32_t ownerReference = 1;
        std::memcpy(composite->storage.data() + kOwnerReferenceCountOffset, &ownerReference, sizeof(ownerReference));
        return composite;
    }

    void DestroyUnstartedFaceTextureComposite(FaceTextureComposite* a_composite) noexcept
    {
        if (!a_composite) {
            return;
        }
        if (a_composite->submitted) {
            REX::CRITICAL("[FaceTextureCompositor] refusing to destroy a submitted output carrier");
            KillRuntime("submitted face-texture output ownership was released");
            return;
        }
        if (!InsideNativeDrain("unstarted output destruction")) {
            return;
        }

        static REL::Relocation<DestroyRequests> destroyRequests{ REL::ID(40952) };
        destroyRequests(a_composite->storage.data() + 8);
        delete a_composite;
    }

    bool StartFaceTextureComposite(FaceTextureComposite* a_composite, RE::TESNPC* a_npc) noexcept
    {
        if (!a_composite || a_composite->submitted || a_composite->finalized || !a_npc ||
            a_npc->GetFormID() == 0 || !NeedsFaceTextureComposite(a_npc) ||
            !IsRuntimeOperational() || !InsideNativeDrain("submission")) {
            return false;
        }

        static REL::Relocation<SubmitComposite> submit{ REL::ID(69597) };
        static REL::Relocation<std::uintptr_t> faceTextureNames{ REL::ID(910759) };
        submit(a_npc, a_composite->storage.data(), reinterpret_cast<void*>(faceTextureNames.address()), false);

        const auto requestCount = RequestCount(a_composite);
        if (requestCount == 0) {
            REX::ERROR("[FaceTextureCompositor] engine submission produced no face-texture requests for base=0x{:08X}", a_npc->GetFormID());
            return false;
        }

        a_composite->submitted = true;
        a_composite->targets = CurrentTextures();
        IDENTITY_DEBUG("[FaceTextureCompositor] submitted {} generated face-texture requests for base=0x{:08X} layers={} loadOrderIndex=0x{:04X} ownerReferences={}",
            requestCount, a_npc->GetFormID(), a_npc->tintAVMData.size(), a_npc->loadOrderIndex, OwnerReferenceCount(a_composite));
        return true;
    }

    bool IsFaceTextureCompositeReady(FaceTextureComposite* a_composite) noexcept
    {
        if (!a_composite || !a_composite->submitted || a_composite->finalized || !IsRuntimeOperational() || !InsideNativeDrain("readiness poll")) {
            return false;
        }

        static REL::Relocation<CompositeReady> ready{ REL::ID(69633) };
        return ready(a_composite->storage.data());
    }

    bool FinalizeFaceTextureComposite(FaceTextureComposite* a_composite) noexcept
    {
        if (!a_composite || !a_composite->submitted || a_composite->finalized || !IsRuntimeOperational() || !InsideNativeDrain("finalization")) {
            return false;
        }

        static REL::Relocation<FinalizeComposite> finalize{ REL::ID(69634) };
        if (a_composite->targets != CurrentTextures()) return false;
        const auto before = UpdateQueue::Read(updates.published);
        finalize(a_composite->storage.data());
        a_composite->update = PublicationTicket::Capture(before, UpdateQueue::Read(updates.published));
        a_composite->finalized = true;
        IDENTITY_DEBUG("[FaceTextureCompositor] finalized generated face textures with ownerReferences={}", OwnerReferenceCount(a_composite));
        return true;
    }

    bool WasFaceTextureUpdateConsumed(const FaceTextureComposite* a_composite) noexcept
    {
        if (!a_composite || !a_composite->finalized || !IsRuntimeOperational() ||
            !InsideNativeDrain("renderer queue poll")) return false;
        const auto consumed = UpdateQueue::Read(updates.consumed);
        return a_composite->update.Drained(consumed, UpdateQueue::Read(updates.published));
    }

    bool IsFaceTexturePublicationIdle() noexcept
    {
        if (!IsRuntimeOperational() || !InsideNativeDrain("publication-barrier poll")) {
            return false;
        }

        static REL::Relocation<std::uint8_t*> publicationBusy{ REL::ID(1141378) };
        return *publicationBusy == 0;
    }

    bool RetainFaceTextures(FaceTextureComposite* output, std::uint32_t id)
    {
        if (!output || !output->finalized || !InsideNativeDrain("retain face textures") ||
            output->targets != CurrentTextures() || std::ranges::find(output->targets, nullptr) != output->targets.end())
            return false;
        auto& textures = templateTextures[id];
        for (auto* item : output->targets)
            _InterlockedIncrement(reinterpret_cast<volatile long*>(static_cast<std::byte*>(item) + 0x14));
        for (auto* item : std::exchange(textures, output->targets)) {
            if (item) Virtual<void (*)(void*)>(item, 1)(item);
        }
        return true;
    }

    void ReleaseRetainedFaceTextures(std::uint32_t id) noexcept
    {
        if (!InsideNativeDrain("release base face textures")) {
            return;
        }
        const auto it = templateTextures.find(id);
        if (it == templateTextures.end()) {
            return;
        }
        for (auto* item : it->second) {
            if (item) Virtual<void (*)(void*)>(item, 1)(item);
        }
        templateTextures.erase(it);
    }

    void ReleaseAllRetainedFaceTextures() noexcept
    {
        if (!InsideNativeDrain("release face textures")) {
            return;
        }
        for (auto& [id, textures] : templateTextures) {
            static_cast<void>(id);
            for (auto* item : textures) {
                if (item) Virtual<void (*)(void*)>(item, 1)(item);
            }
        }
        templateTextures.clear();
    }

    RE::NiPointer<RE::NiAVObject> FindFaceGeometry(RE::Actor& actor, RE::TESNPC& base)
    {
        if (!InsideNativeDrain("face lookup")) return {};
        RE::NiPointer<RE::NiAVObject> root;
        {
            auto data = actor.loadedData.LockRead();
            if (*data) root = (*data)->data3D;
        }
        if (!root) return {};
        static REL::Relocation<RE::BGSHeadPart* (*)(RE::TESNPC*, unsigned)> getPart{ REL::ID(68105) };
        const auto* part = getPart(&base, 1);
        if (!part || part->formEditorID.empty()) return {};
        static_assert(offsetof(RE::BGSHeadPart, formEditorID) == 0x70);
        const RE::BSFixedString name{ part->formEditorID.c_str() };
        auto* object = root->GetObjectByName(name);
        if (!object || object->name != name) return {};
        // 69662 uses vtable +0x50, then 1015376 requires the exact interned name.
        auto* face = Virtual<RE::NiAVObject* (*)(RE::NiAVObject*)>(object, 10)(object);
        return RE::NiPointer<RE::NiAVObject>{ face && face->name == name ? face : nullptr };
    }

    bool BindFaceTextures(std::uint32_t id, RE::NiAVObject& geometry)
    {
        if (!InsideNativeDrain("face material update")) return false;
        const auto it = templateTextures.find(id);
        if (it == templateTextures.end()) return false;
        const auto& textures = it->second;
        // Mirror 1015376 with the template's own handles. 40881 takes strong
        // references to geometry and all four textures. Its task (1015375)
        // retries pending materials and accepts a null CharGen busy signal.
        static REL::Relocation<std::byte**> manager{ REL::ID(944382) };
        static REL::Relocation<void* (*)(void*, std::size_t)> allocate{ REL::ID(137322) };
        using Construct = void* (*)(void*, RE::NiAVObject*, void* const*, void* const*, void* const*, void* const*, void*);
        static REL::Relocation<Construct> construct{ REL::ID(40881) };
        static REL::Relocation<void (*)(void*, void*, void*)> enqueue{ REL::ID(137332) };
        if (!*manager) return false;
        auto* queue = *manager + 0x10;
        auto* state = ReadAt<void*>(queue, 0x30);
        if (!state) return false;
        auto* storage = allocate(queue, 0xE0);
        if (!storage) return false;
        auto* task = construct(storage, &geometry, &textures[0], &textures[1], &textures[2], &textures[3], nullptr);
        alignas(16) std::array<std::byte, 16> ticket{};
        enqueue(queue, ticket.data(), task);
        if (auto* wake = ReadAt<void*>(state, 0x238)) Virtual<void (*)(void*)>(wake, 2)(wake);
        return true;
    }
}
