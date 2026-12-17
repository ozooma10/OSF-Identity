#include "FaceTextureCompositor.h"
#include "Util/Log.h"
#include "PublicationTicket.h"

#include "RE/B/BSFaceGenTexture.h"
#include "RE/C/CreationRenderer.h"

#include <algorithm>
#include <unordered_map>
#include <utility>

namespace Runtime
{
    namespace
    {
        using Textures = RE::BSFaceGenUtils::FaceTextureSet;

        // Native drain only, like every function in this file. One owning set per
        // configured template, independent of world references. Never release
        // renderer resources from DLL detach.
        std::unordered_map<std::uint32_t, Textures> templateTextures;
    }

    struct alignas(16) FaceTextureComposite
    {
        RE::BSFaceGenUtils::FaceTextureCompositeOutput output{};
        PublicationTicket update;
        Textures targets{};
    };

    bool NeedsFaceTextureComposite(const RE::TESNPC* a_npc) noexcept
    {
        return a_npc && !a_npc->tintAVMData.empty();
    }

    FaceTextureComposite* CreateFaceTextureComposite()
    {
        auto* composite = new FaceTextureComposite{};
        composite->output.Construct();

        // The engine constructor creates an unowned carrier. CharGen acquires one owner
        // reference immediately after construction, and heap carriers are destroyed when
        // this count transitions from one to zero.
        composite->output.ownerRefCount = 1;
        return composite;
    }

    void DestroyUnstartedFaceTextureComposite(FaceTextureComposite* a_composite) noexcept
    {
        if (!a_composite) {
            return;
        }
        a_composite->output.DestroyUnstartedRequests();
        delete a_composite;
    }

    bool StartFaceTextureComposite(FaceTextureComposite* a_composite, RE::TESNPC* a_npc) noexcept
    {
        if (!a_composite || !a_npc) {
            return false;
        }
        a_composite->output.Submit(a_npc, false);

        const auto requestCount = a_composite->output.requestCount;
        if (requestCount == 0) {
            REX::ERROR("[FaceTextureCompositor] engine submission produced no face-texture requests for base=0x{:08X}", a_npc->GetFormID());
            return false;
        }

        a_composite->targets = RE::BSFaceGenUtils::GetCurrentFaceTextures();
        IDENTITY_DEBUG("[FaceTextureCompositor] submitted {} generated face-texture requests for base=0x{:08X} layers={} loadOrderIndex=0x{:04X}",
            requestCount, a_npc->GetFormID(), a_npc->tintAVMData.size(), a_npc->loadOrderIndex);
        return true;
    }

    bool IsFaceTextureCompositeReady(FaceTextureComposite* a_composite) noexcept
    {
        return a_composite && a_composite->output.IsReady();
    }

    bool FinalizeFaceTextureComposite(FaceTextureComposite* a_composite) noexcept
    {
        if (!a_composite || a_composite->targets != RE::BSFaceGenUtils::GetCurrentFaceTextures()) {
            return false;
        }
        const auto before = RE::CreationRenderer::ReadPublishedCursor();
        a_composite->output.Finalize();
        a_composite->update = PublicationTicket::Capture(before, RE::CreationRenderer::ReadPublishedCursor());
        IDENTITY_DEBUG("[FaceTextureCompositor] finalized generated face textures");
        return true;
    }

    bool WasFaceTextureUpdateConsumed(const FaceTextureComposite* a_composite) noexcept
    {
        if (!a_composite) {
            return false;
        }
        const auto consumed = RE::CreationRenderer::ReadConsumedCursor();
        return a_composite->update.Drained(consumed, RE::CreationRenderer::ReadPublishedCursor());
    }

    bool IsFaceTexturePublicationIdle() noexcept
    {
        return RE::BSFaceGenUtils::IsFaceTexturePublicationIdle();
    }

    bool RetainFaceTextures(FaceTextureComposite* output, std::uint32_t id)
    {
        if (!output ||
            output->targets != RE::BSFaceGenUtils::GetCurrentFaceTextures() ||
            std::ranges::find(output->targets, nullptr) != output->targets.end()) {
            return false;
        }
        auto& textures = templateTextures[id];
        RE::BSFaceGenUtils::RetainFaceTextures(output->targets);
        RE::BSFaceGenUtils::ReleaseFaceTextures(std::exchange(textures, output->targets));
        return true;
    }

    void ReleaseRetainedFaceTextures(std::uint32_t id) noexcept
    {
        if (const auto it = templateTextures.find(id); it != templateTextures.end()) {
            RE::BSFaceGenUtils::ReleaseFaceTextures(it->second);
            templateTextures.erase(it);
        }
    }

    void ReleaseAllRetainedFaceTextures() noexcept
    {
        for (const auto& entry : templateTextures) {
            RE::BSFaceGenUtils::ReleaseFaceTextures(entry.second);
        }
        templateTextures.clear();
    }

    RE::NiPointer<RE::NiAVObject> FindFaceGeometry(RE::Actor& actor, RE::TESNPC& base)
    {
        RE::NiPointer<RE::NiAVObject> root;
        {
            auto data = actor.loadedData.LockRead();
            if (*data) {
                root = (*data)->data3D;
            }
        }
        if (!root) {
            return {};
        }
        const auto* part = base.GetHeadPart(1);
        if (!part || part->formEditorID.empty()) {
            return {};
        }
        static_assert(offsetof(RE::BGSHeadPart, formEditorID) == 0x70);
        const RE::BSFixedString name{ part->formEditorID.c_str() };
        auto* object = root->GetObjectByName(name);
        if (!object || object->name != name) {
            return {};
        }
        // ID 69662 uses NiObject::GetAsGeometryNode (slot 10 / +0x50), then ID 1015376
        // requires the exact interned name.
        auto* face = object->GetAsGeometryNode();
        return RE::NiPointer<RE::NiAVObject>{ face && face->name == name ? face : nullptr };
    }

    bool BindFaceTextures(std::uint32_t id, RE::NiAVObject& geometry)
    {
        const auto it = templateTextures.find(id);
        if (it == templateTextures.end()) {
            return false;
        }
        return RE::BSFaceGenUtils::UpdateFaceCustomizationTexturesNode::Enqueue(geometry, it->second);
    }
}
