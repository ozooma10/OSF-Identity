#include "StudioAPI.h"

#include "Runtime/FaceSaveGuard.h"
#include "Runtime/GeneratedFaceFlags.h"
#include "Runtime/IdentityService.h"
#include "Runtime/OverlayRuntime.h"
#include "Util/Log.h"

#include <algorithm>
#include <cstring>
#include <exception>
#include <string>

namespace
{
    using namespace OSFIdentity::API;

    class IdentityAPIImpl final : public IIdentity
    {
    public:
        bool IsOperational() noexcept override
        {
            try {
                return Runtime::GetIdentityService().IsOperational();
            } catch (...) {
                return false;
            }
        }

        bool QueryNpcStatus(const std::uint32_t configuredBaseId, NpcStatus* out) noexcept override
        {
            if (!out || out->structSize < sizeof(NpcStatus)) {
                return false;
            }
            try {
                const auto status = Runtime::GetIdentityService().QueryNpcStatus(configuredBaseId);
                out->operational = status.operational;
                out->hasStudioOverride = status.hasStudioOverride;
                out->hasPackOverride = status.hasPackOverride;
                out->failed = status.failed;
                std::memset(out->activePack, 0, sizeof(out->activePack));
                if (!status.activePack.empty()) {
                    const auto len = std::min(status.activePack.size(), sizeof(out->activePack) - 1);
                    std::memcpy(out->activePack, status.activePack.data(), len);
                }
                return true;
            } catch (const std::exception& e) {
                REX::ERROR("[StudioAPI] QueryNpcStatus failed: {}", e.what());
            } catch (...) {
                REX::ERROR("[StudioAPI] QueryNpcStatus threw unknown exception");
            }
            return false;
        }

        bool BeginStudioEdit(const std::uint32_t configuredBaseId, const std::uint32_t liveCloneBaseId) noexcept override
        {
            return Runtime::GetOverlayRuntime().BeginStudioEdit(configuredBaseId, liveCloneBaseId);
        }

        void SetStudioGeneratedFace(const std::uint32_t targetBaseId, const bool desired) noexcept override
        {
            try {
                if (targetBaseId == 0) return;
                auto* npc = RE::TESForm::LookupByID<RE::TESNPC>(targetBaseId);
                if (!npc) return;
                const bool before = Runtime::GeneratedFaceFlags::Read(npc->actorData.actorBaseFlags.underlying());
                Runtime::SetGeneratedFace(*npc, before, desired);
            } catch (const std::exception& e) {
                REX::ERROR("[StudioAPI] SetStudioGeneratedFace failed: {}", e.what());
            } catch (...) {
                REX::ERROR("[StudioAPI] SetStudioGeneratedFace threw unknown exception");
            }
        }

        bool CommitStudioPreset(
            const char* plugin,
            const std::uint32_t localFormId,
            const std::uint32_t liveCloneBaseId,
            const char* ckNpcJson,
            const TextSink errorOut) noexcept override
        {
            if (!plugin || !ckNpcJson) {
                errorOut("Missing plugin name or preset JSON.");
                return false;
            }
            try {
                std::string error;
                const bool ok = Runtime::GetIdentityService().CommitStudioPreset(
                    plugin, localFormId, liveCloneBaseId, ckNpcJson, error);
                if (!ok && !error.empty()) {
                    errorOut(error.c_str());
                }
                return ok;
            } catch (const std::exception& e) {
                REX::ERROR("[StudioAPI] CommitStudioPreset failed: {}", e.what());
                errorOut(e.what());
            } catch (...) {
                REX::ERROR("[StudioAPI] CommitStudioPreset threw unknown exception");
                errorOut("Unexpected error committing Studio preset.");
            }
            return false;
        }

        bool ClearStudioPreset(
            const char* plugin,
            const std::uint32_t localFormId,
            const std::uint32_t liveCloneBaseId,
            const bool forceVanilla) noexcept override
        {
            if (!plugin) {
                return false;
            }
            try {
                return Runtime::GetIdentityService().ClearStudioPreset(
                    plugin, localFormId, liveCloneBaseId, forceVanilla);
            } catch (const std::exception& e) {
                REX::ERROR("[StudioAPI] ClearStudioPreset failed: {}", e.what());
            } catch (...) {
                REX::ERROR("[StudioAPI] ClearStudioPreset threw unknown exception");
            }
            return false;
        }

        void EndStudioEdit(
            const std::uint32_t configuredBaseId,
            const std::uint32_t liveCloneBaseId,
            const bool committed) noexcept override
        {
            Runtime::GetOverlayRuntime().EndStudioEdit(configuredBaseId, liveCloneBaseId, committed);
        }

        void EnumerateStudioOverrides(const OverrideVisitorFn visitor, void* context) noexcept override
        {
            if (!visitor) {
                return;
            }
            try {
                const auto items = Runtime::GetIdentityService().EnumerateStudioOverrides();
                for (const auto& item : items) {
                    const StudioOverrideEntry entry{
                        .structSize = sizeof(StudioOverrideEntry),
                        .plugin = item.plugin.c_str(),
                        .localFormId = item.localFormId,
                        .runtimeBaseId = item.runtimeBaseId,
                        .displayName = item.displayName.c_str(),
                        .active = item.active
                    };
                    if (!visitor(entry, context)) {
                        break;
                    }
                }
            } catch (const std::exception& e) {
                REX::ERROR("[StudioAPI] EnumerateStudioOverrides failed: {}", e.what());
            } catch (...) {
                REX::ERROR("[StudioAPI] EnumerateStudioOverrides threw unknown exception");
            }
        }
    };

    IdentityAPIImpl g_api;
}

extern "C" __declspec(dllexport) void* OSFIdentity_RequestAPI(
    const std::uint32_t version,
    std::uint32_t* outVersion) noexcept
{
    if (outVersion) {
        *outVersion = OSFIdentity::API::kVersion;
    }
    if (!OSFIdentity::API::Supports(OSFIdentity::API::kVersion, version)) {
        return nullptr;
    }
    return &g_api;
}
