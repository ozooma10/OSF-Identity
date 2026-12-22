// OSF Identity native service API.
// Self-contained public C/vtable ABI header for external in-game editors such as CharUI Next.
#pragma once

#include <cstdint>
#include <type_traits>
#if defined(__has_include) && __has_include("REX/W32/KERNEL32.h")
#    include "REX/W32/KERNEL32.h"
#    define OSFIDENTITY_API_HAS_REX_W32 1
#elif defined(_WIN32)
#    ifndef WIN32_LEAN_AND_MEAN
#        define WIN32_LEAN_AND_MEAN
#    endif
#    ifndef NOMINMAX
#        define NOMINMAX
#    endif
#    include <Windows.h>
#endif

static_assert(sizeof(void*) == 8, "OSF Identity requires x64");

namespace OSFIdentity::API
{
    // Packed major.minor ABI version, independent of the plugin release version.
    // Additions bump minor; breaking changes require a new major.
    inline constexpr std::uint32_t kVersion = 0x00010000u;
    inline constexpr std::uint32_t kBaseVersion = 0x00010000u;
    inline constexpr wchar_t kModuleName[] = L"OSF Identity.dll";
    inline constexpr char kRequestExportName[] = "OSFIdentity_RequestAPI";
    inline constexpr char kStudioPackId[] = "CharUI Studio";

    [[nodiscard]] constexpr bool Supports(std::uint32_t have, std::uint32_t need) noexcept
    {
        return (have >> 16) == (need >> 16) && (have & 0xFFFFu) >= (need & 0xFFFFu);
    }

    // Receives a single UTF-8 text string from the host; valid only during the callback.
    struct TextSink
    {
        void* context{};
        void (*write)(void* context, const char* text) noexcept = nullptr;

        void operator()(const char* text) const noexcept
        {
            if (write && text) {
                write(context, text);
            }
        }
    };

    struct NpcStatus
    {
        std::uint32_t structSize{ sizeof(NpcStatus) };
        bool operational{};
        bool hasStudioOverride{};
        bool hasPackOverride{};
        bool failed{};
        char activePack[128]{};
    };
    static_assert(std::is_standard_layout_v<NpcStatus> && std::is_trivially_copyable_v<NpcStatus>);

    struct StudioOverrideEntry
    {
        std::uint32_t structSize{ sizeof(StudioOverrideEntry) };
        const char* plugin{};
        std::uint32_t localFormId{};
        std::uint32_t runtimeBaseId{}; // 0 when owning plugin is not loaded
        const char* displayName{};
        bool active{};                 // false when shadowed by another pack or disabled
    };
    static_assert(std::is_standard_layout_v<StudioOverrideEntry> && std::is_trivially_copyable_v<StudioOverrideEntry>);

    // Return false to stop enumeration early. All strings are borrowed for the call only.
    using OverrideVisitorFn = bool (*)(const StudioOverrideEntry& entry, void* context) noexcept;

    struct IIdentity
    {
        // True once startup scan completed, FaceSaveGuard is installed, and OverlayRuntime is armed.
        virtual bool IsOperational() noexcept = 0;

        // Thread-safe snapshot of the current pack/Studio status for a configured plugin TESNPC FormID.
        // Caller initializes out->structSize = sizeof(NpcStatus).
        virtual bool QueryNpcStatus(std::uint32_t configuredBaseId, NpcStatus* out) noexcept = 0;

        // Game drain only. Suspends Identity's background pump and captures pristine
        // VanillaAppearanceSnapshot for configuredBaseId and (when nonzero) liveCloneBaseId
        // BEFORE the caller mutates TESNPC for live preview.
        virtual bool BeginStudioEdit(std::uint32_t configuredBaseId, std::uint32_t liveCloneBaseId) noexcept = 0;

        // Game drain only. Routes actorBaseFlags & 0x8000 writes through FaceSaveGuard.
        virtual void SetStudioGeneratedFace(std::uint32_t targetBaseId, bool desired) noexcept = 0;

        // Game drain only. Strictly parses and resolves ckNpcJson, writes the Studio .npc file
        // atomically on a background worker, upserts the "CharUI Studio" pack entry in
        // IdentityCatalog + ManagerConfig, and reconciles OverlayRuntime (including AVM texture
        // composition/retention and refresh of other loaded instances/clones).
        virtual bool CommitStudioPreset(
            const char* plugin,
            std::uint32_t localFormId,
            std::uint32_t liveCloneBaseId,
            const char* ckNpcJson,
            TextSink errorOut) noexcept = 0;

        // Game drain only. Deletes the Studio .npc file for (plugin, localFormId) and restores
        // either the next enabled Nexus pack (forceVanilla=false) or Vanilla (forceVanilla=true),
        // refreshing live loaded actors and clones.
        virtual bool ClearStudioPreset(
            const char* plugin,
            std::uint32_t localFormId,
            std::uint32_t liveCloneBaseId,
            bool forceVanilla) noexcept = 0;

        // Game drain only. Resumes Identity's background pump after a Studio edit session ends.
        // When !committed, re-queues retained AVM face texture binding on loaded instances so
        // discarded live previews never leave stale shared-slot textures behind.
        virtual void EndStudioEdit(
            std::uint32_t configuredBaseId,
            std::uint32_t liveCloneBaseId,
            bool committed) noexcept = 0;

        // Thread-safe enumeration of every saved "CharUI Studio" override. Callback runs outside internal locks.
        virtual void EnumerateStudioOverrides(OverrideVisitorFn visitor, void* context) noexcept = 0;

    protected:
        ~IIdentity() = default;
    };

    // Borrowed process-lifetime interface, or nullptr if unsupported.
    using AcquireFn = void* (*)(std::uint32_t version, std::uint32_t* outVersion) noexcept;

    [[nodiscard]] inline IIdentity* RequestInterface(
        std::uint32_t version = kBaseVersion,
        std::uint32_t* outVersion = nullptr) noexcept
    {
        if (outVersion) *outVersion = 0;
        if (!Supports(version, kBaseVersion)) return nullptr;
#if defined(OSFIDENTITY_API_HAS_REX_W32)
        const auto module = REX::W32::GetModuleHandleW(kModuleName);
        if (!module) return nullptr;
        const auto fn = reinterpret_cast<AcquireFn>(REX::W32::GetProcAddress(module, kRequestExportName));
#elif defined(_WIN32)
        const auto module = ::GetModuleHandleW(kModuleName);
        if (!module) return nullptr;
        const auto fn = reinterpret_cast<AcquireFn>(reinterpret_cast<void*>(::GetProcAddress(module, kRequestExportName)));
#else
        return nullptr;
#endif
        if (!fn) return nullptr;
        std::uint32_t actual{};
        auto* api = fn(version, &actual);
        if (outVersion) *outVersion = actual;
        if (!api || !Supports(actual, version)) return nullptr;
        return static_cast<IIdentity*>(api);
    }

    class Client
    {
    public:
        // Acquire at SFSE kPostPostLoad or later.
        bool Init(std::uint32_t version = kBaseVersion) noexcept
        {
            std::uint32_t actual{};
            auto* api = RequestInterface(version, &actual);
            return Attach(api, actual);
        }

        bool Attach(IIdentity* api, std::uint32_t version = kVersion) noexcept
        {
            m_api = api && Supports(version, kBaseVersion) ? api : nullptr;
            m_version = m_api ? version : 0;
            return m_api != nullptr;
        }

        [[nodiscard]] explicit operator bool() const noexcept { return m_api != nullptr; }
        [[nodiscard]] std::uint32_t Version() const noexcept { return m_version; }
        [[nodiscard]] bool Has(std::uint32_t version) const noexcept { return m_api && Supports(m_version, version); }
        [[nodiscard]] IIdentity* Raw() const noexcept { return m_api; }

        [[nodiscard]] bool IsOperational() const noexcept { return m_api && m_api->IsOperational(); }

        bool QueryNpcStatus(std::uint32_t configuredBaseId, NpcStatus& out) const noexcept
        {
            out = NpcStatus{};
            return m_api && m_api->QueryNpcStatus(configuredBaseId, &out);
        }

        bool BeginStudioEdit(std::uint32_t configuredBaseId, std::uint32_t liveCloneBaseId = 0) const noexcept
        {
            return m_api && m_api->BeginStudioEdit(configuredBaseId, liveCloneBaseId);
        }

        void SetStudioGeneratedFace(std::uint32_t targetBaseId, bool desired) const noexcept
        {
            if (m_api) m_api->SetStudioGeneratedFace(targetBaseId, desired);
        }

        bool CommitStudioPreset(
            const char* plugin,
            std::uint32_t localFormId,
            std::uint32_t liveCloneBaseId,
            const char* ckNpcJson,
            TextSink errorOut = {}) const noexcept
        {
            return m_api && m_api->CommitStudioPreset(plugin, localFormId, liveCloneBaseId, ckNpcJson, errorOut);
        }

        bool ClearStudioPreset(
            const char* plugin,
            std::uint32_t localFormId,
            std::uint32_t liveCloneBaseId,
            bool forceVanilla) const noexcept
        {
            return m_api && m_api->ClearStudioPreset(plugin, localFormId, liveCloneBaseId, forceVanilla);
        }

        void EndStudioEdit(
            std::uint32_t configuredBaseId,
            std::uint32_t liveCloneBaseId,
            bool committed) const noexcept
        {
            if (m_api) m_api->EndStudioEdit(configuredBaseId, liveCloneBaseId, committed);
        }

        void EnumerateStudioOverrides(OverrideVisitorFn visitor, void* context) const noexcept
        {
            if (m_api && visitor) m_api->EnumerateStudioOverrides(visitor, context);
        }

    private:
        IIdentity* m_api{};
        std::uint32_t m_version{};
    };
}

#ifdef OSFIDENTITY_API_HAS_REX_W32
#    undef OSFIDENTITY_API_HAS_REX_W32
#endif
