#include "FaceTextureCompositor.h"
#include "Util/Log.h"
#include "PublicationTicket.h"

#include "RE/B/BSFaceGenManager.h"
#include "RE/B/BSFaceGenTexture.h"
#include "RE/C/CreationRenderer.h"
#include "RE/S/StorageTableAppWriterSchedule.h"

#include <algorithm>
#include <cstddef>
#include <optional>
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
        std::unordered_map<std::uint32_t, Textures> g_templateTextures;

        // Tracks the most recent Finalize() globally across detached, replaced,
        // reset, or disabled slots so a later Submit() cannot overwrite
        // CustomizationLayerConstants in the same uncommitted StorageTable frame.
        std::optional<PublicationTicket> g_pendingPublication;
        std::uint64_t g_pendingPublicationId{ 0 };
        std::uint64_t g_nextPublicationId{ 0 };

        [[nodiscard]] std::optional<PublicationTicket::Frame> ReadStorageTableWriteFrame() noexcept
        {
            auto* schedule = RE::StorageTable::AppWriterSchedule::GetSingleton();
            return schedule ? std::optional{ schedule->GetWriteFrame() } : std::nullopt;
        }

        // Returns null when idle, otherwise a static description for the log.
        [[nodiscard]] const char* FindFaceGenManagerBlocker() noexcept
        {
            using enum RE::BSFaceGenManager::Activity;
            auto* manager = RE::BSFaceGenManager::GetSingleton();
            switch (manager ? manager->GetActivity() : kIdle) {
            case kIdle:
                return nullptr;
            case kCompositing:
                return "BSFaceGenManager is compositing";
            case kHolding:
                return "BSFaceGenManager is holding a finished face";
            case kPendingRequests:
                return "BSFaceGenManager has pending requests";
            case kPresets:
                return "BSFaceGenManager is compositing presets";
            case kQueuedMessages:
                return "BSFaceGenManager has queued messages";
            }
            return "BSFaceGenManager is busy";
        }

        // Finalize() returns only after its packet is published, so an unusable
        // ticket can safely wait for everything published by now instead.
        [[nodiscard]] bool IsCommitted(PublicationTicket& ticket) noexcept
        {
            if (!ticket.Valid()) {
                ticket = PublicationTicket::Fence(
                    RE::CreationRenderer::ReadPublishedCursor(), ReadStorageTableWriteFrame());
            }
            return ticket.PollCommitted(RE::CreationRenderer::ReadConsumedCursor(), ReadStorageTableWriteFrame());
        }

        [[nodiscard]] bool IsPendingPublicationCommitted() noexcept
        {
            if (!g_pendingPublication) {
                return true;
            }
            if (!IsCommitted(*g_pendingPublication)) {
                return false;
            }
            g_pendingPublication.reset();
            g_pendingPublicationId = 0;
            return true;
        }
    }

    struct alignas(16) FaceTextureComposite
    {
        RE::BSFaceGenUtils::FaceTextureCompositeOutput output{};
        PublicationTicket update;
        std::uint64_t publicationId{ 0 };
        Textures targets{};
    };

    bool NeedsFaceTextureComposite(const RE::TESNPC* npc) noexcept
    {
        return npc && !npc->tintAVMData.empty();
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

    void DestroyUnstartedFaceTextureComposite(FaceTextureComposite* composite) noexcept
    {
        if (!composite) {
            return;
        }
        composite->output.DestroyUnstartedRequests();
        delete composite;
    }

    const char* FindFaceTextureSubmitBlocker() noexcept
    {
        if (!ReadStorageTableWriteFrame()) {
            return "the renderer write schedule is unavailable";
        }
        if (!IsPendingPublicationCommitted()) {
            return "the previous face is not committed by the renderer";
        }
        if (!RE::BSFaceGenUtils::IsFaceTexturePublicationIdle()) {
            return "CharGen is publishing face textures";
        }
        return FindFaceGenManagerBlocker();
    }

    bool StartFaceTextureComposite(FaceTextureComposite* composite, RE::TESNPC* npc) noexcept
    {
        if (!composite || !npc) {
            return false;
        }
        composite->output.Submit(npc, false);

        const auto requestCount = composite->output.requestCount;
        if (requestCount == 0) {
            REX::ERROR("[FaceTextureCompositor] engine submission produced no face-texture requests for base=0x{:08X}", npc->GetFormID());
            return false;
        }

        composite->targets = RE::BSFaceGenUtils::GetCurrentFaceTextures();
        IDENTITY_DEBUG("[FaceTextureCompositor] submitted {} generated face-texture requests for base=0x{:08X} layers={} loadOrderIndex=0x{:04X}",
            requestCount, npc->GetFormID(), npc->tintAVMData.size(), npc->loadOrderIndex);
        return true;
    }

    bool IsFaceTextureCompositeReady(FaceTextureComposite* composite) noexcept
    {
        return composite && composite->output.IsReady();
    }

    bool FinalizeFaceTextureComposite(FaceTextureComposite* composite) noexcept
    {
        if (!composite || composite->targets != RE::BSFaceGenUtils::GetCurrentFaceTextures()) {
            return false;
        }
        const auto before = RE::CreationRenderer::ReadPublishedCursor();
        composite->output.Finalize();
        const auto after = RE::CreationRenderer::ReadPublishedCursor();
        const auto writeFrame = ReadStorageTableWriteFrame();
        composite->publicationId = ++g_nextPublicationId;
        composite->update = PublicationTicket::Capture(before, after, writeFrame);
        g_pendingPublication = composite->update;
        g_pendingPublicationId = composite->publicationId;
        if (!composite->update.Valid()) {
            REX::WARN("[FaceTextureCompositor] finalization ticket invalid (before={} after={} hasFrame={}), waiting for all published work",
                before, after, writeFrame.has_value());
        }
        IDENTITY_DEBUG("[FaceTextureCompositor] finalized generated face textures");
        return true;
    }

    bool IsFaceTexturePublicationReady(FaceTextureComposite* composite) noexcept
    {
        if (!composite) {
            return false;
        }
        const bool committed = IsCommitted(composite->update);
        if (g_pendingPublication && g_pendingPublicationId == composite->publicationId) {
            if (committed) {
                g_pendingPublication.reset();
                g_pendingPublicationId = 0;
            } else {
                // Keep the global gate synchronized if Fence() or PollCommitted() updated the ticket.
                *g_pendingPublication = composite->update;
            }
        }
        if (!committed) {
            return false;
        }
        return RE::BSFaceGenUtils::IsFaceTexturePublicationIdle();
    }

    FaceTextureRetainResult RetainFaceTextures(FaceTextureComposite* output, std::uint32_t id)
    {
        if (!output) {
            return FaceTextureRetainResult::kMissingTexture;
        }
        if (output->targets != RE::BSFaceGenUtils::GetCurrentFaceTextures()) {
            return FaceTextureRetainResult::kSuperseded;
        }
        if (std::ranges::find(output->targets, nullptr) != output->targets.end()) {
            return FaceTextureRetainResult::kMissingTexture;
        }
        auto& textures = g_templateTextures[id];
        RE::BSFaceGenUtils::RetainFaceTextures(output->targets);
        RE::BSFaceGenUtils::ReleaseFaceTextures(std::exchange(textures, output->targets));
        return FaceTextureRetainResult::kRetained;
    }

    void ReleaseRetainedFaceTextures(std::uint32_t id) noexcept
    {
        if (const auto it = g_templateTextures.find(id); it != g_templateTextures.end()) {
            RE::BSFaceGenUtils::ReleaseFaceTextures(it->second);
            g_templateTextures.erase(it);
        }
    }

    void ReleaseAllRetainedFaceTextures() noexcept
    {
        for (const auto& entry : g_templateTextures) {
            RE::BSFaceGenUtils::ReleaseFaceTextures(entry.second);
        }
        g_templateTextures.clear();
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
        const auto it = g_templateTextures.find(id);
        if (it == g_templateTextures.end()) {
            return false;
        }
        return RE::BSFaceGenUtils::UpdateFaceCustomizationTexturesNode::Enqueue(geometry, it->second);
    }
}
