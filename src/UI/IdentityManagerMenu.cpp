#include "IdentityManagerMenu.h"

#include "ManagerViewModel.h"
#include "Integration/SettingsBridge.h"
#include "Runtime/IdentityService.h"
#include "Runtime/NpcPreviewStage.h"
#include "Runtime/OverlayRuntime.h"
#include "Util/Log.h"

#include "RE/B/BSInputDeviceManager.h"
#include "RE/C/ControlMap.h"
#include "RE/G/GameMenuBase.h"
#include "RE/I/IMenu.h"
#include "RE/U/UI.h"
#include "RE/U/UIMessageQueue.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <mutex>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>

namespace UI
{
    namespace
    {
        ManagerCallbacks MakeServiceCallbacks()
        {
            return ManagerCallbacks{
                .togglePack = [](std::string_view packID) {
                    return Runtime::GetIdentityService().TogglePackEnabled(packID);
                },
                .movePack = [](std::string_view packID, int delta) {
                    return Runtime::GetIdentityService().MovePack(packID, delta);
                },
                .resetPackOrder = []() {
                    return Runtime::GetIdentityService().ResetPackOrder();
                },
                .setNpcOverride = [](std::string_view key, const Config::NpcOverride& choice) {
                    return Runtime::GetIdentityService().SetNpcOverride(key, choice);
                },
                .refreshData = [] { return Runtime::GetIdentityService().Snapshot(); }
            };
        }

        // Names of the keyboard keys bound to the menu's native shortcut events, for its prompts.
        struct ShortcutKeyNames
        {
            std::string previousTab;
            std::string nextTab;
            std::string details;
        };

        // Game thread only. Empty when the player has unbound the event.
        std::string BoundKeyName(const char* a_event)
        {
            using Map = RE::ControlMap;
            const auto* map = Map::GetSingleton();
            const auto* devices = RE::BSInputDeviceManager::GetSingleton();
            const auto* keyboard = devices ? devices->GetKeyboard() : nullptr;
            if (!map || !keyboard) {
                return {};
            }
            std::string alternate;
            for (const auto& mapping : map->GetMappings(
                     Map::InputContextID::kVirtualController, RE::InputEvent::DeviceType::kKeyboard)) {
                if (mapping.bindingSlot == Map::BindingSlot::kUnbound || !(mapping.eventID == a_event)) {
                    continue;
                }
                RE::BSFixedStringCS name;
                if (!keyboard->GetKeyNameFromCode(mapping.keyCode, name) || name.empty()) {
                    continue;
                }
                if (mapping.bindingSlot == Map::BindingSlot::kMain) {
                    return name.c_str();
                }
                alternate = name.c_str();
            }
            return alternate;
        }

        class IdentityManagerMenu final : public RE::GameMenuBase
        {
        public:
            SF_MENU_NAME(kIdentityManagerMenuName);

            IdentityManagerMenu()
                : m_viewModel(MakeServiceCallbacks())
            {
                menuName = MENU_NAME.data();
                SetFlags(kUsesMenuMode | kPausesGame | kBlocksLowerMenuInput | ShowCursor | kModal);
            }

            ~IdentityManagerMenu() override
            {
                ReleaseSession();
            }

            const char* GetName() const override { return MENU_NAME.data(); }
            const char* GetRootPath() const override { return "root1"; }
            ScaleModeType GetViewScaleMode() override { return ScaleModeType::kShowAll; }

            RE::BSEventNotifyControl ProcessEvent(
                const RE::UpdateSceneRectEvent&,
                RE::BSTEventSource<RE::UpdateSceneRectEvent>*) override
            {
                return RE::BSEventNotifyControl::kContinue;
            }

            void PostCreate() override
            {
                depthPriority = 0x0B;
                AddInputContext(InputContextID::kBasicMenuNav);
                AddInputContext(InputContextID::kLeftThumbstick);
                AddInputContext(InputContextID::kRightThumbstick);
                // Supplies LShoulder/RShoulder (tabs) and YButton (details) on keyboard too.
                AddInputContext(InputContextID::kVirtualController);
            }

            bool UseEventDispatcher() override { return true; }

            void MapCodeObjectFunctions() override
            {
                RegisterNativeFunction("pollState", 1);
                RegisterNativeFunction("command", 2);
                RegisterNativeFunction("orbit", 3);
                RegisterNativeFunction("close", 4);
            }

            void OnAddedToMenuStack() override
            {
                RE::GameMenuBase::OnAddedToMenuStack();
                BeginSession();
            }

            void Unk_0B() override
            {
                if (!m_sessionActive.load(std::memory_order_acquire)) {
                    return;
                }
                if (!IsSessionWorldCurrent()) {
                    m_stickYaw.store(0.0f, std::memory_order_relaxed);
                    m_stickPitch.store(0.0f, std::memory_order_relaxed);
                    Runtime::NpcPreviewStage::Get().DetachAndClear(*this);
                    if (!m_resetHideRequested.exchange(true, std::memory_order_acq_rel)) {
                        if (auto* queue = RE::UIMessageQueue::GetSingleton()) {
                            queue->AddMessage(RE::BSFixedString(MENU_NAME.data()), RE::UI_MESSAGE_TYPE::kHide);
                        }
                    }
                    return;
                }
                try {
                    if (m_retryPreview) SyncAndSelectPreview(m_retryPreview);
                    const auto now = std::chrono::steady_clock::now();
                    float dt = 1.0f / 60.0f;
                    if (m_hasLastTick) {
                        const auto elapsed = std::chrono::duration<float>(now - m_lastTick).count();
                        dt = std::clamp(elapsed, 0.0f, 0.1f);
                    }
                    m_lastTick = now;
                    m_hasLastTick = true;

                    const float rx = m_stickYaw.load(std::memory_order_relaxed);
                    const float ry = m_stickPitch.load(std::memory_order_relaxed);
                    if (std::abs(rx) > 0.18f || std::abs(ry) > 0.18f) {
                        Runtime::NpcPreviewStage::Get().ApplyOrbitDelta(rx * 2.7f * dt, ry * 1.5f * dt, 0.0f);
                    }
                    Runtime::NpcPreviewStage::Get().Tick(*this);

                    const auto stageState = Runtime::NpcPreviewStage::Get().State();
                    if (stageState != m_lastStageState.exchange(stageState, std::memory_order_acq_rel)) {
                        m_stageStateChanged.store(true, std::memory_order_release);
                    }
                } catch (...) {
                    REX::ERROR("[IdentityManagerMenu] exception during 3D preview tick");
                }
            }

            void OnMenuStackChanged(const RE::BSFixedString& a_topMenuName, const bool a_isTopMenu) override
            {
                RE::GameMenuBase::OnMenuStackChanged(a_topMenuName, a_isTopMenu);
                m_isTopMenu.store(a_isTopMenu, std::memory_order_release);
                if (!a_isTopMenu) {
                    m_stickYaw.store(0.0f, std::memory_order_relaxed);
                    m_stickPitch.store(0.0f, std::memory_order_relaxed);
                }
            }

            void OnRemovedFromMenuStack() override
            {
                ReleaseSession();
                RE::GameMenuBase::OnRemovedFromMenuStack();
            }

            bool ShouldHandleEvent(const RE::InputEvent* a_event) override
            {
                if (a_event && m_isTopMenu.load(std::memory_order_acquire)) {
                    using Device = RE::InputEvent::DeviceType;
                    using Type = RE::InputEvent::EventType;
                    if (a_event->deviceType == Device::kGamepad) {
                        if (!m_gamepad.exchange(true, std::memory_order_acq_rel)) {
                            m_deviceChanged.store(true, std::memory_order_release);
                        }
                        if (a_event->eventType == Type::kThumbstick) {
                            const auto& stick = static_cast<const RE::ThumbstickEvent&>(*a_event);
                            if (stick.idCode == 0x0C) { // Right thumbstick orbits the 3D portrait
                                m_stickYaw.store(stick.x, std::memory_order_relaxed);
                                m_stickPitch.store(stick.y, std::memory_order_relaxed);
                            }
                        }
                    } else if (a_event->deviceType == Device::kKeyboard || a_event->deviceType == Device::kMouse) {
                        m_stickYaw.store(0.0f, std::memory_order_relaxed);
                        m_stickPitch.store(0.0f, std::memory_order_relaxed);
                        if (m_gamepad.exchange(false, std::memory_order_acq_rel)) {
                            m_deviceChanged.store(true, std::memory_order_release);
                        }
                    }
                }
                return RE::GameMenuBase::ShouldHandleEvent(a_event);
            }

            void Call(const RE::Scaleform::GFx::FunctionHandler::Params& a_params) noexcept override
            {
                using Value = RE::Scaleform::GFx::Value;
                try {
                    if (!a_params.ret || !a_params.movie || !a_params.movie->asMovieRoot) {
                        return;
                    }
                    const auto id = reinterpret_cast<std::uintptr_t>(a_params.userData);

                    if (id == 4) { // close
                        if (a_params.argCount > 0 && a_params.args && a_params.args[0].IsString()) {
                            const char* msg = a_params.args[0].GetString();
                            REX::ERROR("[IdentityManagerMenu] movie failed: {}", msg ? msg : "<null>");
                        }
                        if (auto* queue = RE::UIMessageQueue::GetSingleton()) {
                            queue->AddMessage(RE::BSFixedString(MENU_NAME.data()), RE::UI_MESSAGE_TYPE::kHide);
                        }
                        return;
                    }

                    if (id == 3) { // orbit(dyaw, dpitch, dzoom)
                        if (!IsSessionWorldCurrent()) {
                            *a_params.ret = Value(false);
                            return;
                        }
                        const auto readFloat = [&](unsigned a_idx) -> float {
                            if (a_idx >= a_params.argCount || !a_params.args) return 0.0f;
                            const auto& arg = a_params.args[a_idx];
                            const double v = arg.IsNumber() ? arg.GetNumber()
                                : arg.IsInt() ? double(arg.GetInt())
                                : arg.IsUInt() ? double(arg.GetUInt()) : 0.0;
                            return std::isfinite(v) ? static_cast<float>(std::clamp(v, -4.0, 4.0)) : 0.0f;
                        };
                        Runtime::NpcPreviewStage::Get().ApplyOrbitDelta(readFloat(0), readFloat(1), readFloat(2));
                        *a_params.ret = Value(true);
                        return;
                    }

                    if (id == 2) { // command(cmd, arg)
                        if (!IsSessionWorldCurrent() ||
                            a_params.argCount < 1 || !a_params.args || !a_params.args[0].IsString()) {
                            *a_params.ret = Value(false);
                            return;
                        }
                        const char* cmd = a_params.args[0].GetString();
                        const char* arg = (a_params.argCount >= 2 && a_params.args[1].IsString())
                            ? a_params.args[1].GetString()
                            : "";
                        bool handled = false;
                        std::optional<std::uint32_t> previewID;
                        {
                            const std::scoped_lock lock{ m_lock };
                            const auto revision = m_viewModel.DataRevision();
                            handled = m_viewModel.HandleCommand(cmd ? cmd : "", arg ? arg : "");
                            const auto selected = m_viewModel.PreviewNpcFormID();
                            if (selected != (m_retryPreview ? m_retryPreview : m_lastSelectedPreviewID) ||
                                revision != m_viewModel.DataRevision()) {
                                previewID = selected;
                            }
                        }
                        if (previewID) SyncAndSelectPreview(*previewID);
                        *a_params.ret = Value(handled);
                        return;
                    }

                    if (id != 1) { // pollState(force)
                        return;
                    }

                    auto* root = a_params.movie->asMovieRoot.get();
                    root->CreateObject(a_params.ret);
                    if (!a_params.ret->IsObject()) {
                        return;
                    }

                    const bool forceAll = (a_params.argCount >= 1 && a_params.args &&
                        a_params.args[0].IsBoolean() && a_params.args[0].GetBoolean());
                    bool dirty = false;
                    Integration::SettingsHandoff::Invocation invocation{};
                    ManagerViewSnapshot snap{};
                    ShortcutKeyNames keyNames;
                    {
                        const std::scoped_lock lock{ m_lock };
                        const bool devChanged = m_deviceChanged.exchange(false, std::memory_order_acq_rel);
                        const bool stgChanged = m_stageStateChanged.exchange(false, std::memory_order_acq_rel);
                        const bool vmChanged = m_viewModel.ConsumeChanged();
                        dirty = forceAll || devChanged || stgChanged || vmChanged;
                        if (dirty) {
                            snap = m_viewModel.BuildSnapshot();
                            keyNames = m_keyNames;
                            invocation = std::exchange(m_settingsInvocation, 0);
                        }
                    }

                    auto& out = *a_params.ret;
                    out.SetMember("changed", Value(dirty));
                    out.SetMember("gamepad", Value(m_gamepad.load(std::memory_order_acquire)));
                    if (!dirty) {
                        return;
                    }

                    const auto setText = [](Value& a_obj, const char* a_key, const std::string& a_val) {
                        a_obj.SetMember(a_key, Value(a_val.c_str()));
                    };

                    setText(out, "previousTabKey", keyNames.previousTab);
                    setText(out, "nextTabKey", keyNames.nextTab);
                    setText(out, "detailsKey", keyNames.details);

                    out.SetMember("tab", Value(double(static_cast<std::uint8_t>(snap.tab))));
                    out.SetMember("mode", Value(double(static_cast<std::uint8_t>(snap.mode))));
                    setText(out, "packFilter", snap.packFilter);
                    setText(out, "packFilterFriendly", snap.packFilterFriendly);
                    out.SetMember("pendingChanges", Value(double(snap.pendingLiveChanges)));
                    out.SetMember("peopleCount", Value(double(snap.peopleCount)));
                    out.SetMember("packCount", Value(double(snap.packCount)));
                    out.SetMember("attentionCount", Value(double(snap.attentionCount)));

                    out.SetMember("flatTotal", Value(double(snap.flatTotal)));
                    out.SetMember("flatOffset", Value(double(snap.flatOffset)));
                    out.SetMember("selectableCount", Value(double(snap.selectableCount)));
                    out.SetMember("selectedItem", Value(double(snap.selectedItem)));
                    setText(out, "emptyTitle", snap.emptyTitle);
                    setText(out, "emptySubtitle", snap.emptySubtitle);

                    Value rowsArr;
                    root->CreateArray(&rowsArr);
                    for (const auto& r : snap.rows) {
                        Value item;
                        root->CreateObject(&item);
                        item.SetMember("isHeader", Value(r.isHeader));
                        item.SetMember("itemIndex", Value(double(r.itemIndex)));
                        setText(item, "title", r.title);
                        setText(item, "subtitle", r.subtitle);
                        setText(item, "rightTag", r.rightTag);
                        item.SetMember("subtitleKind", Value(double(static_cast<std::uint8_t>(r.subtitleKind))));
                        item.SetMember("rightTagKind", Value(double(static_cast<std::uint8_t>(r.rightTagKind))));
                        item.SetMember("selected", Value(r.selected));
                        item.SetMember("active", Value(r.active));
                        item.SetMember("needsAttention", Value(r.needsAttention));
                        rowsArr.PushBack(item);
                    }
                    out.SetMember("rows", rowsArr);

                    setText(out, "backLabel", snap.backLabel);
                    setText(out, "detailTitle", snap.detailTitle);
                    setText(out, "detailSubtitle", snap.detailSubtitle);
                    setText(out, "attentionBanner", snap.attentionBanner);
                    setText(out, "feedbackBanner", snap.feedbackBanner);
                    out.SetMember("feedbackError", Value(snap.feedbackIsError));
                    setText(out, "choicesHeading", snap.choicesHeading);
                    out.SetMember("choiceTotal", Value(double(snap.choiceTotal)));

                    Value choicesArr;
                    root->CreateArray(&choicesArr);
                    for (const auto& c : snap.choices) {
                        Value item;
                        root->CreateObject(&item);
                        item.SetMember("index", Value(double(c.index)));
                        setText(item, "label", c.label);
                        setText(item, "sublabel", c.sublabel);
                        setText(item, "rightTag", c.rightTag);
                        item.SetMember("kind", Value(double(static_cast<std::uint8_t>(c.kind))));
                        item.SetMember("active", Value(c.active));
                        item.SetMember("enabled", Value(c.enabled));
                        item.SetMember("selected", Value(c.selected));
                        item.SetMember("isTechnical", Value(c.isTechnical));
                        choicesArr.PushBack(item);
                    }
                    out.SetMember("choices", choicesArr);

                    out.SetMember("showTechnical", Value(snap.showTechnical));
                    out.SetMember("hasTechnical", Value(snap.hasTechnical));
                    Value techArr;
                    root->CreateArray(&techArr);
                    for (const auto& t : snap.technicalRows) {
                        Value item;
                        root->CreateObject(&item);
                        setText(item, "label", t.label);
                        setText(item, "value", t.value);
                        techArr.PushBack(item);
                    }
                    out.SetMember("technicalRows", techArr);

                    out.SetMember("previewState", Value(double(static_cast<std::uint8_t>(Runtime::NpcPreviewStage::Get().State()))));
                    out.SetMember("previewHasNpc", Value(snap.previewNpcFormID != 0));
                    setText(out, "previewNpcName", snap.previewNpcName);
                    setText(out, "previewLookName", snap.previewLookName);
                    out.SetMember("previewAvmPending", Value(snap.previewHasAvmPending));

                    // A full response proves the movie loaded and reached its native bridge.
                    if (invocation && IsSessionWorldCurrent()) Integration::ManagerResponded(invocation);
                } catch (...) {
                    REX::ERROR("[IdentityManagerMenu] exception in native Call()");
                }
            }

        private:
            [[nodiscard]] bool IsSessionWorldCurrent() const noexcept
            {
                return m_sessionActive.load(std::memory_order_acquire) &&
                    Runtime::GetOverlayRuntime().WorldGeneration() == m_sessionWorldGen.load(std::memory_order_acquire);
            }

            void SyncAndSelectPreview(std::uint32_t id)
            {
                m_retryPreview = 0;
                bool mutated = false;
                if (id) {
                    const auto result = Runtime::GetIdentityService().SyncLivePreviewForBase(m_sessionWorldGen.load(), id);
                    if (!IsSessionWorldCurrent()) return;
                    if (!result && result.error() == Runtime::AppearanceError::kRetryLater) {
                        m_retryPreview = id;
                        return;
                    }
                    mutated = result.value_or(false);
                    if (!result || mutated) {
                        const std::scoped_lock lock{ m_lock };
                        if (!result) m_viewModel.PreviewFailed(id, result.error());
                        else m_viewModel.Refresh();
                    }
                }
                if (id != m_lastSelectedPreviewID || mutated) {
                    Runtime::NpcPreviewStage::Get().SelectNpc(id, mutated && id == m_lastSelectedPreviewID);
                    m_lastSelectedPreviewID = id;
                }
            }

            void BeginSession()
            {
                if (m_sessionActive.exchange(true, std::memory_order_acq_rel)) {
                    return;
                }
                m_isTopMenu.store(true, std::memory_order_release);
                m_resetHideRequested.store(false, std::memory_order_release);
                m_sessionWorldGen.store(Runtime::GetOverlayRuntime().WorldGeneration(), std::memory_order_release);
                m_lastSelectedPreviewID = 0;
                m_hasLastTick = false;
                Runtime::GetOverlayRuntime().SetMenuSuspended(true);
                const auto invocation = Integration::ManagerOpening();
                std::uint32_t initialPreview = 0;
                {
                    const std::scoped_lock lock{ m_lock };
                    m_keyNames = {
                        .previousTab = BoundKeyName("LShoulder"),
                        .nextTab = BoundKeyName("RShoulder"),
                        .details = BoundKeyName("YButton")
                    };
                    m_viewModel.Refresh();
                    m_settingsInvocation = invocation;
                    initialPreview = m_viewModel.PreviewNpcFormID();
                }
                SyncAndSelectPreview(initialPreview);
            }

            void ReleaseSession()
            {
                if (!m_sessionActive.exchange(false, std::memory_order_acq_rel)) {
                    return;
                }
                const REX::TScopeExit resumeOverlay{ []() noexcept {
                    Runtime::GetOverlayRuntime().SetMenuSuspended(false);
                } };
                m_isTopMenu.store(false, std::memory_order_release);
                m_stickYaw.store(0.0f, std::memory_order_relaxed);
                m_stickPitch.store(0.0f, std::memory_order_relaxed);
                m_hasLastTick = false;
                m_retryPreview = 0;
                try {
                    Runtime::NpcPreviewStage::Get().DetachAndClear(*this);
                } catch (...) {
                    REX::ERROR("[IdentityManagerMenu] failed to clear 3D preview on close");
                }
                try {
                    Runtime::GetIdentityService().CommitPendingLiveChanges(m_sessionWorldGen.load());
                } catch (const std::exception& e) {
                    REX::ERROR("[IdentityManagerMenu] failed to commit live changes: {}", e.what());
                } catch (...) {
                    REX::ERROR("[IdentityManagerMenu] unknown error committing live changes on close");
                }
                try {
                    Runtime::GetIdentityService().FlushConfig();
                } catch (...) {
                    REX::ERROR("[IdentityManagerMenu] failed to flush manager.json on close");
                }
            }

            std::mutex m_lock;
            ManagerViewModel m_viewModel;
            ShortcutKeyNames m_keyNames;
            Integration::SettingsHandoff::Invocation m_settingsInvocation{};
            std::uint32_t m_retryPreview{};
            std::uint32_t m_lastSelectedPreviewID{ 0 };
            std::chrono::steady_clock::time_point m_lastTick{};
            bool m_hasLastTick{ false };
            std::atomic<std::uint64_t> m_sessionWorldGen{ 0 };
            std::atomic<bool> m_resetHideRequested{ false };
            std::atomic<bool> m_gamepad{ false };
            std::atomic<bool> m_deviceChanged{ true };
            std::atomic<bool> m_stageStateChanged{ true };
            std::atomic<Runtime::PreviewStageState> m_lastStageState{ Runtime::PreviewStageState::kIdle };
            std::atomic<float> m_stickYaw{ 0.0f };
            std::atomic<float> m_stickPitch{ 0.0f };
            std::atomic<bool> m_isTopMenu{ false };
            std::atomic<bool> m_sessionActive{ false };
        };
    }

    bool RegisterIdentityManagerMenu()
    {
        auto* ui = RE::UI::GetSingleton();
        if (!ui) {
            REX::ERROR("[IdentityManagerMenu] RE::UI unavailable, cannot register menu");
            return false;
        }
        const RE::BSFixedString name(kIdentityManagerMenuName);
        if (ui->IsMenuRegistered(name)) return true;

        static_assert(std::is_same_v<RE::UI::UIMenuEntry::Create_t, RE::Scaleform::Ptr<RE::IMenu>()>);
        ui->RegisterMenu(kIdentityManagerMenuName, +[]() -> RE::Scaleform::Ptr<RE::IMenu> {
            return RE::Scaleform::Ptr<RE::IMenu>{ new IdentityManagerMenu() };
        }, true);

        const bool registered = ui->IsMenuRegistered(name);
        if (!registered) REX::ERROR("[IdentityManagerMenu] menu registration failed");
        return registered;
    }
}
