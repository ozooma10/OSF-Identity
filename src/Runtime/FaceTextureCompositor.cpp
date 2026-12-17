#include "FaceTextureCompositor.h"
#include "Util/Log.h"
#include "PublicationTicket.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstring>
#include <unordered_map>

namespace Runtime
{
    namespace
    {
        constexpr std::size_t kOutputSize = 0x48;
        constexpr std::size_t kOwnerReferenceCountOffset = 0x0;
        constexpr std::size_t kRequestCountOffset = 0x38;

        using ConstructOutput = void (*)(void*);
        using SubmitComposite = void (*)(RE::TESNPC*, void*, void*, bool);
        using CompositeReady = bool (*)(void*);
        using FinalizeComposite = void (*)(void*);
        using DestroyRequests = void (*)(void*);

        // Renderer update queue cursors: 54145 advances the published position and
        // 54146 the consumed one. Identity only reads them.
        PublicationTicket::Position ReadCursor(const REL::ID id) noexcept
        {
            auto* cursor = reinterpret_cast<PublicationTicket::Position*>(id.address());
            return std::atomic_ref(*cursor).load(std::memory_order_acquire);
        }
        constexpr REL::ID kPublishedCursor{ 821725 };
        constexpr REL::ID kConsumedCursor{ 821728 };

        using Textures = std::array<void*, 4>;
        // Native drain only, like every function in this file. One owning set per
        // configured template, independent of world references. Never release
        // renderer resources from DLL detach.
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

        void Release(const Textures& textures)
        {
            for (auto* item : textures) {
                if (item) Virtual<void (*)(void*)>(item, 1)(item);
            }
        }
    }

    struct alignas(16) FaceTextureComposite
    {
        std::array<std::byte, kOutputSize> storage{};
        PublicationTicket update;
        Textures targets{};
    };

    bool NeedsFaceTextureComposite(const RE::TESNPC* a_npc) noexcept
    {
        return !a_npc->tintAVMData.empty();
    }

    FaceTextureComposite* CreateFaceTextureComposite()
    {
        auto* composite = new FaceTextureComposite{};
        static REL::Relocation<ConstructOutput> construct{ REL::ID(69637) };
        construct(composite->storage.data());

        // The engine constructor creates an unowned carrier. CharGen acquires one owner reference immediately after construction, and heap carriers are destroyed when this count transitions from one to zero.
        constexpr std::uint32_t ownerReference = 1;
        std::memcpy(composite->storage.data() + kOwnerReferenceCountOffset, &ownerReference, sizeof(ownerReference));
        return composite;
    }

    void DestroyUnstartedFaceTextureComposite(FaceTextureComposite* a_composite) noexcept
    {
        static REL::Relocation<DestroyRequests> destroyRequests{ REL::ID(40952) };
        destroyRequests(a_composite->storage.data() + 8);
        delete a_composite;
    }

    bool StartFaceTextureComposite(FaceTextureComposite* a_composite, RE::TESNPC* a_npc) noexcept
    {
        static REL::Relocation<SubmitComposite> submit{ REL::ID(69597) };
        static REL::Relocation<std::uintptr_t> faceTextureNames{ REL::ID(910759) };
        submit(a_npc, a_composite->storage.data(), reinterpret_cast<void*>(faceTextureNames.address()), false);

        const auto requestCount = ReadAt<std::uint32_t>(a_composite->storage.data(), kRequestCountOffset);
        if (requestCount == 0) {
            REX::ERROR("[FaceTextureCompositor] engine submission produced no face-texture requests for base=0x{:08X}", a_npc->GetFormID());
            return false;
        }

        a_composite->targets = CurrentTextures();
        IDENTITY_DEBUG("[FaceTextureCompositor] submitted {} generated face-texture requests for base=0x{:08X} layers={} loadOrderIndex=0x{:04X}",
            requestCount, a_npc->GetFormID(), a_npc->tintAVMData.size(), a_npc->loadOrderIndex);
        return true;
    }

    bool IsFaceTextureCompositeReady(FaceTextureComposite* a_composite) noexcept
    {
        static REL::Relocation<CompositeReady> ready{ REL::ID(69633) };
        return ready(a_composite->storage.data());
    }

    bool FinalizeFaceTextureComposite(FaceTextureComposite* a_composite) noexcept
    {
        static REL::Relocation<FinalizeComposite> finalize{ REL::ID(69634) };
        if (a_composite->targets != CurrentTextures()) return false;
        const auto before = ReadCursor(kPublishedCursor);
        finalize(a_composite->storage.data());
        a_composite->update = PublicationTicket::Capture(before, ReadCursor(kPublishedCursor));
        IDENTITY_DEBUG("[FaceTextureCompositor] finalized generated face textures");
        return true;
    }

    bool WasFaceTextureUpdateConsumed(const FaceTextureComposite* a_composite) noexcept
    {
        const auto consumed = ReadCursor(kConsumedCursor);
        return a_composite->update.Drained(consumed, ReadCursor(kPublishedCursor));
    }

    bool IsFaceTexturePublicationIdle() noexcept
    {
        static REL::Relocation<std::uint8_t*> publicationBusy{ REL::ID(1141378) };
        return *publicationBusy == 0;
    }

    bool RetainFaceTextures(FaceTextureComposite* output, std::uint32_t id)
    {
        if (output->targets != CurrentTextures() || std::ranges::find(output->targets, nullptr) != output->targets.end())
            return false;
        auto& textures = templateTextures[id];
        for (auto* item : output->targets)
            _InterlockedIncrement(reinterpret_cast<volatile long*>(static_cast<std::byte*>(item) + 0x14));
        Release(std::exchange(textures, output->targets));
        return true;
    }

    void ReleaseRetainedFaceTextures(std::uint32_t id) noexcept
    {
        if (const auto it = templateTextures.find(id); it != templateTextures.end()) {
            Release(it->second);
            templateTextures.erase(it);
        }
    }

    void ReleaseAllRetainedFaceTextures() noexcept
    {
        for (const auto& entry : templateTextures) {
            Release(entry.second);
        }
        templateTextures.clear();
    }

    RE::NiPointer<RE::NiAVObject> FindFaceGeometry(RE::Actor& actor, RE::TESNPC& base)
    {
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
        auto* queue = *manager + 0x10;
        auto* state = ReadAt<void*>(queue, 0x30);
        auto* storage = allocate(queue, 0xE0);
        if (!storage) return false;
        auto* task = construct(storage, &geometry, &textures[0], &textures[1], &textures[2], &textures[3], nullptr);
        alignas(16) std::array<std::byte, 16> ticket{};
        enqueue(queue, ticket.data(), task);
        if (auto* wake = ReadAt<void*>(state, 0x238)) Virtual<void (*)(void*)>(wake, 2)(wake);
        return true;
    }
}
