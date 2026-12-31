// Private test DLL. Never calls Identity or writes to a game object.
#include <glaze/glaze.hpp>
#include <map>
#include <Windows.h>

SFSE_PLUGIN_VERSION = []() noexcept {
    SFSE::PluginVersionData version{};
    version.PluginName("OSFIdentityObserver");
    version.PluginVersion({ 1, 0, 0 });
    version.AuthorName("OSF");
    version.UsesAddressLibrary(true);
    version.CompatibleVersions({ { 1, 16, 244, 0 } });
    return version;
}();

namespace IdentityObserver
{
    using Queue = RE::BSService::TaskQueue;
    using ID = std::uint32_t;

    // One request at a time from the handshaken process's runner. The mapping
    // contains no addresses. The writer publishes the state last in both directions.
    struct Mailbox
    {
        LONG state;  // 0 idle, 1 requested, 2 queued, 3 complete, -1 error
        DWORD templateOrLength;  // requested template on input, JSON length on completion
        ULONGLONG deadline;
        char data[1024 * 1024 - 32];
        volatile LONG loads, refusals, mainMenus, resets;
    };
    static_assert(offsetof(Mailbox, data) == 16);
    static_assert(sizeof(Mailbox) == 1024 * 1024);
    Mailbox* box{};

    struct Reset { bool fullReset; };
    class Events final : public RE::BSTEventSink<RE::TESLoadGameEvent>,
                         public RE::BSTEventSink<RE::SaveLoadEvent>,
                         public RE::BSTEventSink<RE::MenuOpenCloseEvent>,
                         public RE::BSTEventSink<Reset>
    {
        using Result = RE::BSEventNotifyControl;
    public:
        Result ProcessEvent(const RE::TESLoadGameEvent&, RE::BSTEventSource<RE::TESLoadGameEvent>*) noexcept override
        {
            InterlockedIncrement(&box->loads);
            return Result::kContinue;
        }
        Result ProcessEvent(const RE::SaveLoadEvent& event, RE::BSTEventSource<RE::SaveLoadEvent>*) noexcept override
        {
            using Status = RE::SaveLoadEvent::Status;
            if (event.opType == RE::SaveLoadEvent::OpType::kQuickload &&
                (event.status == Status::kFailed || event.status == Status::kLoadDispatchRefused))
                InterlockedIncrement(&box->refusals);
            return Result::kContinue;
        }
        Result ProcessEvent(const RE::MenuOpenCloseEvent& event, RE::BSTEventSource<RE::MenuOpenCloseEvent>*) noexcept override
        {
            if (event.opening && event.menuName == "MainMenu") InterlockedIncrement(&box->mainMenus);
            return Result::kContinue;
        }
        Result ProcessEvent(const Reset&, RE::BSTEventSource<Reset>*) noexcept override
        {
            InterlockedIncrement(&box->resets);
            return Result::kContinue;
        }
    };

    struct Layer
    {
        std::string category, name, texture;
        ID type, intensity;
        std::array<unsigned, 4> color;
    };

    struct Appearance
    {
        std::vector<ID> headParts;
        std::string hair, hairSource, eyes, hairColor, facialColor, brows, jewelry, teeth;
        unsigned skinTone{};
        std::array<float, 3> weights{};
        std::vector<float> body;
        std::map<std::string, float> shapes, bones;
        std::map<std::string, std::map<std::string, float>> groups;
        std::vector<Layer> layers;
        ID faceSource{};
        bool generatedFace{};
    };

    struct ActorSample
    {
        ID ref{}, base{}, scale{};
        bool loaded{};
        Appearance appearance;
    };

    struct Snapshot
    {
        ID cell{};
        std::uint64_t character{};
        bool timeoutBaseGenerated{};
        std::map<std::string, ActorSample> actors;
        std::vector<ActorSample> clones;
        std::map<std::string, ID> races;
    };

    std::string Text(const auto& value)
    {
        return value.c_str() ? value.c_str() : "";
    }

    // Identify the actual hair by owner and local ID. Two different plugins
    // can supply the same local ID, including in a light or medium slot.
    std::string HairSource(ID id)
    {
        auto* handler = RE::TESDataHandler::GetSingleton();
        if (!handler || !id) return {};
        const auto& files = handler->compiledFileCollection;
        const auto tier = id >> 24;
        const RE::TESFile* owner = nullptr;
        ID local = id & 0xFFFFFF;
        if (tier == 0xFE) {
            const auto index = (id >> 12) & 0xFFF;
            if (index < files.smallFiles.size()) owner = files.smallFiles[index];
            local &= 0xFFF;
        } else if (tier == 0xFD) {
            const auto index = (id >> 16) & 0xFF;
            if (index < files.mediumFiles.size()) owner = files.mediumFiles[index];
            local &= 0xFFFF;
        } else if (tier < 0xFD) {
            for (const auto* file : files.files) {
                if (file && file->compileIndex == tier) {
                    owner = file;
                    break;
                }
            }
        }
        return owner ? std::format("{}|{:X}", owner->fileName, local) : std::string{};
    }

    Appearance ReadAppearance(RE::TESNPC& npc)
    {
        Appearance result;
        ID hair{};
        {
            auto parts = npc.headParts.Lock();
            for (auto* part : *parts) {
                result.headParts.push_back(part ? part->GetFormID() : 0);
                if (part && part->type.get() == RE::BGSHeadPart::HeadPartType::kHair) {
                    result.hair = Text(part->formEditorID);
                    hair = part->GetFormID();
                }
            }
        }
        result.hairSource = HairSource(hair);
        result.eyes = Text(npc.eyeColor);
        result.hairColor = Text(npc.hairColor);
        result.facialColor = Text(npc.facialColor);
        result.brows = Text(npc.eyebrowColor);
        result.jewelry = Text(npc.jewelryColor);
        result.teeth = Text(npc.teeth);
        result.skinTone = npc.skinToneIndex;
        result.weights = { npc.morphWeight.thin, npc.morphWeight.muscular, npc.morphWeight.fat };
        if (npc.bodyMorphValues) {
            for (float value : *npc.bodyMorphValues) result.body.push_back(value);
        }
        if (npc.shapeBlendData) {
            for (const auto& e : *npc.shapeBlendData) result.shapes.emplace(Text(e.key), e.value);
        }
        if (npc.facialBoneValues) {
            for (const auto& e : *npc.facialBoneValues) result.bones.emplace(std::to_string(e.key), e.value);
        }
        if (npc.facialBoneGroupValues) {
            for (const auto& region : *npc.facialBoneGroupValues) {
                if (!region.value) continue;
                for (const auto& e : *region.value)
                    result.groups[std::to_string(region.key)].emplace(Text(e.key), e.value);
            }
        }
        for (const auto& avm : npc.tintAVMData) {
            const auto& entry = avm.unk10;
            const auto& color = entry.color;
            // Raw memory bytes [rough/a, b, g, r] of AVMData::Entry::color (CommonLibSF types it as RE::Color).
            result.layers.push_back({ Text(avm.category), Text(entry.name), Text(entry.texturePath),
                static_cast<ID>(avm.type), entry.intensity, { color.red, color.green, color.blue, color.alpha } });
        }
        result.faceSource = npc.faceNPC ? npc.faceNPC->GetFormID() : 0;
        result.generatedFace = (npc.actorData.actorBaseFlags.underlying() & 0x8000U) != 0;
        return result;
    }

    ActorSample Sample(RE::Actor& actor, RE::TESNPC& base)
    {
        bool loaded = false;
        {
            const auto data = actor.loadedData.LockRead();
            loaded = *data && (*data)->data3D;
        }
        // TESObjectREFR scale is in hundredths on .244. The pinned GetScale ID is zero.
        return { actor.GetFormID(), base.GetFormID(), actor.scale, loaded, ReadAppearance(base) };
    }

    // Release the cell lock before looking up extra data or taking actor locks.
    std::vector<ID> CreatedActors(RE::TESObjectCELL& cell)
    {
        std::vector<ID> refs;
        cell.ForEachReference([&](const auto& ref) {
            if (ref->IsCreated() && ref->template As<RE::Actor>()) refs.push_back(ref->GetFormID());
            return RE::BSContainer::ForEachResult::kContinue;
        });
        return refs;
    }

    // Portraits include direct NPCs and generated leveled bases. The runner lists
    // the templates. Identify a generated base by its template even with Identity absent.
    constexpr ID portraitRequest = 0x29A8EB;

    // Inspect the placed actor, including the mesh that actually attached.
    // Read the base even in a save where her cell is absent.
    constexpr ID kSophia = 0x147958;
    struct SophiaSample
    {
        ID cell{};
        ActorSample actor;
        bool head{}, updo{}, mohawk{}, sternBrows{}, simpleBrows{};
        float x{}, y{}, z{}, yaw{};
    };

    SophiaSample ObserveSophia()
    {
        SophiaSample result;
        auto* player = RE::PlayerCharacter::GetSingleton();
        auto* cell = player ? player->parentCell : nullptr;
        auto* npc = RE::TESForm::LookupByID<RE::TESNPC>(kSophia);
        if (!cell || !cell->IsAttached() || !npc) return result;
        result.cell = cell->GetFormID();
        auto* actor = RE::TESForm::LookupByID<RE::Actor>(0x147954);
        if (!actor || actor->parentCell != cell || actor->GetBaseObject().get() != npc) {
            result.actor = { 0, kSophia, 0, false, ReadAppearance(*npc) };
            return result;
        }
        result.actor = Sample(*actor, *npc);
        const auto position = actor->GetPosition();
        result.x = position.x;
        result.y = position.y;
        result.z = position.z;
        result.yaw = actor->GetAngleZ();
        RE::NiPointer<RE::NiAVObject> root;
        {
            auto data = actor->loadedData.LockRead();
            if (*data) root = (*data)->data3D;
        }
        if (root) {
            const auto has = [&](const char* name) {
                return root->GetObjectByName(RE::BSFixedString{ name }) != nullptr;
            };
            result.head = has("Human_Female_Head");
            result.updo = has("Human_Female_Hair_Messy_Updo");
            result.mohawk = has("Human_Female_Hair_Coily_Mohawk");
            result.sternBrows = has("Human_Female_Eyebrow_Stern");
            result.simpleBrows = has("Human_Female_Eyebrow_Simple");
        }
        return result;
    }

    Snapshot Observe(ID templateID)
    {
        Snapshot snapshot;
        auto* player = RE::PlayerCharacter::GetSingleton();
        auto* cell = player ? player->parentCell : nullptr;
        if (!cell || !cell->IsAttached()) return snapshot;
        snapshot.cell = cell->GetFormID();
        if (auto* manager = RE::BGSSaveLoadManager::GetSingleton()) snapshot.character = manager->currentPlayerID;
        if (templateID == 0x5638) {
            const auto capture = [&](const char* key, ID form) {
                auto* npc = RE::TESForm::LookupByID<RE::TESNPC>(form);
                if (!npc) return;
                auto* race = npc->GetRace();
                snapshot.actors.emplace(key, ActorSample{ 0, npc->GetFormID(), 0, false, ReadAppearance(*npc) });
                if (race) snapshot.races.emplace(key, race->GetFormID());
            };
            capture("lin", templateID);
            if (auto* handler = RE::TESDataHandler::GetSingleton()) {
                const auto& files = handler->compiledFileCollection;
                for (ID i = 0; i < files.mediumFiles.size(); ++i) {
                    auto* file = files.mediumFiles[i];
                    if (file && !::_stricmp(file->fileName, "IdentityMedium.esm"))
                        capture("medium", 0xFD001280U | (i << 16));
                }
                for (ID i = 0; i < files.smallFiles.size(); ++i) {
                    auto* file = files.smallFiles[i];
                    if (file && !::_stricmp(file->fileName, "IdentitySmall.esm"))
                        capture("small", 0xFE000801U | (i << 12));
                }
            }
            for (auto id : CreatedActors(*cell)) {
                auto* actor = RE::TESForm::LookupByID<RE::Actor>(id);
                if (!actor || actor->parentCell != cell) continue;
                const auto object = actor->GetBaseObject();
                auto* npc = object ? object->As<RE::TESNPC>() : nullptr;
                if (!npc) continue;
                for (auto& [key, row] : snapshot.actors) {
                    if (row.base != npc->GetFormID()) continue;
                    if (row.ref) return {};  // Ambiguous spawn.
                    row = Sample(*actor, *npc);
                }
            }
            return snapshot;
        }
        using Original = RE::TESBoundObject* (*)(RE::ExtraDataList*);
        static REL::Relocation<Original> original{ REL::ID(44957) };
        std::array<ID, 16> targets{};
        if (!templateID || templateID == portraitRequest) std::memcpy(targets.data(), box->data, sizeof(targets));
        if (templateID == portraitRequest) {
            for (auto id : CreatedActors(*cell)) {
                auto* actor = RE::TESForm::LookupByID<RE::Actor>(id);
                if (!actor || actor->parentCell != cell) continue;
                const auto object = actor->GetBaseObject();
                auto* npc = object ? object->As<RE::TESNPC>() : nullptr;
                if (!npc) continue;
                auto source = npc->GetFormID();
                if (npc->IsCreated()) {
                    if (!actor->extraDataList) continue;
                    auto* form = original(actor->extraDataList.get());
                    if (!form) continue;
                    source = form->GetFormID();
                }
                if (std::ranges::find(targets, source) == targets.end()) continue;
                if (snapshot.actors.size() >= targets.size()) throw std::runtime_error("Too many portrait actors");
                snapshot.actors.emplace(std::format("{:08X}/{:08X}", source, id), Sample(*actor, *npc));
            }
            return snapshot;
        }
        if (auto* fault = RE::TESForm::LookupByID<RE::TESNPC>(0x124A4))
            snapshot.timeoutBaseGenerated = (fault->actorData.actorBaseFlags.underlying() & 0x8000U) != 0;
        for (const auto& [name, id] : { std::pair{ "sarah", 0x5986U }, { "andreja", 0x59A9U } }) {
            auto* actor = RE::TESForm::LookupByID<RE::Actor>(id);
            if (!actor || actor->parentCell != cell) continue;
            const auto object = actor->GetBaseObject();
            if (auto* npc = object ? object->As<RE::TESNPC>() : nullptr)
                snapshot.actors.emplace(name, Sample(*actor, *npc));
        }
        for (const auto& [name, id] : { std::pair{ "template", templateID }, { "json", 0x143A0U }, { "noLayers", 0x5638U } }) {
            if (!id) continue;
            if (auto* npc = RE::TESForm::LookupByID<RE::TESNPC>(id))
                snapshot.actors.emplace(name, ActorSample{ 0, id, 0, false, ReadAppearance(*npc) });
        }

        for (auto id : CreatedActors(*cell)) {
            auto* actor = RE::TESForm::LookupByID<RE::Actor>(id);
            if (!actor || actor->parentCell != cell || !actor->extraDataList) continue;
            const auto object = actor->GetBaseObject();
            auto* npc = object ? object->As<RE::TESNPC>() : nullptr;
            if (!npc || !npc->IsCreated()) continue;
            auto* source = original(actor->extraDataList.get());
            // Zero requests the mixed-template Neon crowd. Bound the response and
            // retain the original template independently of the observed face.
            if (source && !templateID && snapshot.cell == 0x71D5A) {
                if (std::ranges::find(targets, source->GetFormID()) == targets.end()) continue;
                if (snapshot.actors.size() >= 64) throw std::runtime_error("Too many Neon actors");
                snapshot.actors.emplace(std::format("{:08X}/{:08X}", source->GetFormID(), id), Sample(*actor, *npc));
            } else if (source && source->GetFormID() == templateID) {
                snapshot.clones.push_back(Sample(*actor, *npc));
            }
        }
        return snapshot;
    }

    void Capture() noexcept
    {
        try {
            if (GetTickCount64() < box->deadline && Queue::IsQueueEnabled() &&
                Queue::GetDrainOwnerThreadID() == GetCurrentThreadId()) {
                const auto requested = box->templateOrLength;
                if (requested != 0 && requested != 0x124AD && requested != 0x124A4 && requested != 0x5638 &&
                    requested != portraitRequest && requested != kSophia) {
                    InterlockedExchange(&box->state, -1);
                    return;
                }
                auto json = requested == kSophia ? glz::write_json(ObserveSophia()) : glz::write_json(Observe(requested));
                if (json && json->size() <= sizeof(box->data)) {
                    std::memcpy(box->data, json->data(), json->size());
                    box->templateOrLength = static_cast<DWORD>(json->size());
                    InterlockedExchange(&box->state, 3);
                    return;
                }
            }
        } catch (...) {}
        InterlockedExchange(&box->state, -1);
    }

    void Pump() noexcept
    {
        if (InterlockedCompareExchange(&box->state, 2, 1) != 1) return;
        try {
            auto* queue = Queue::GetSingleton();
            if (GetTickCount64() < box->deadline && queue && Queue::IsQueueEnabled() &&
                Queue::GetDrainOwnerThreadID() != GetCurrentThreadId()) {
                queue->AddTask([]() noexcept { Capture(); });
                return;
            }
        } catch (...) {}
        InterlockedExchange(&box->state, -1);
    }
}

SFSE_PLUGIN_LOAD(const SFSE::LoadInterface* sfse)
{
    using namespace IdentityObserver;
    try {
        SFSE::Init(sfse, SFSE::InitInfo{ .hook = false });
        const auto name = L"Local\\OSFIdentityObserver-" + std::to_wstring(GetCurrentProcessId());
        // Keep the mapping name open for later samples in this one test process.
        static const auto file = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Mailbox), name.c_str());
        if (!file || GetLastError() == ERROR_ALREADY_EXISTS) return false;
        box = static_cast<Mailbox*>(MapViewOfFile(file, FILE_MAP_WRITE, 0, 0, sizeof(Mailbox)));
        if (!box) return false;
        auto* messaging = SFSE::GetMessagingInterface();
        if (!messaging || !SFSE::GetTaskInterface()) return false;
        return messaging->RegisterListener([](SFSE::MessagingInterface::Message* msg) noexcept {
            try {
                if (msg && msg->type == SFSE::MessagingInterface::kPostPostDataLoad) {
                    static IdentityObserver::Events listener;
                    REL::Relocation<RE::BSTEventSource<IdentityObserver::Reset>* (*)()> reset{ REL::ID(99638) };
                    RE::TESLoadGameEvent::GetEventSource()->RegisterSink(&listener);
                    RE::SaveLoadEvent::GetEventSource()->RegisterSink(&listener);
                    RE::UI::GetSingleton()->RegisterSink<RE::MenuOpenCloseEvent>(&listener);
                    reset()->RegisterSink(&listener);
                    SFSE::GetTaskInterface()->AddPermanentTask(Pump);
                }
            } catch (...) {}
        });
    } catch (...) { return false; }
}
