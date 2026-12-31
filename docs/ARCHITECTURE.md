# Architecture

OSF Identity applies `.npc` and CharGenMenu Version 2 `.json` presets directly to target `TESNPC` forms at startup without editing plugin files or calling `TESNPC::AddChange`. Starfield can still serialize the generated-face flag when it saves a base for another reason.

The complete flow is:

```text
SFSE plugin load
  -> SFSE refuses any game version other than the one this build targets

SFSE kPostPostDataLoad
  -> discover, parse, resolve, and select pack assignments
  -> install save protection before changing any NPC
  -> apply each selected preset directly onto its configured TESNPC
       - no AVM post-blend layers: enable runtime generated-face flag (0x8000) immediately -> ready
       - has AVM post-blend layers: leave 0x8000 clear until textures composite -> dormant
  -> register the ReferenceSet3d sink

Starfield ReferenceSet3d event
  -> if the actor's base is a dynamically created leveled TESNPC (FFxxxxxx),
     recover its configured plugin base via ExtraLeveledCreature and route it to that configured base
  -> coalesce pending events and rebind materials on returning layered actors
  -> record IDs and equality tokens, then post work to the native game queue
       - if the configured plugin base still needs AVM post-blend layers:
           -> submit the plugin-owned configured TESNPC to the engine CharGen face-texture compositor
           -> poll until all generated texture resources report ready
           -> finalize, yield, check the publication barrier and retain the four template textures
       - enable the configured base's generated-face bit without calling AddChange
       - re-resolve each actor and verify the current world, base, leveled source and loaded 3D
       - apply leveled presets with faceNPC = configured base and generated-face bit enabled
       - refresh waiting loaded actor references once via Actor::RefreshAppearance(false, 0x28, false)
       - for AVM layers, wait for stable face geometry and queue the native material update
       - record dispatch success separately from visual verification
```

## Game integration points

| Integration point | API | Purpose |
| --- | --- | --- |
| Startup application | `SFSE::MessagingInterface::kPostPostDataLoad` | Scans packs, resolves dependencies, and applies presets directly to plugin-owned `TESNPC` records before any save loads or actor 3D is built. |
| Actor 3D lifecycle | `RuntimeComponentDBFactory::ReferenceSet3d` event source | Triggers lazy AVM texture compositing on first encounter and inherits configured assignments onto dynamically created leveled `TESNPC`s via `ExtraLeveledCreature` (`REL::ID(44957)`). |
| Retry scheduling | `SFSE::TaskInterface::AddPermanentTask` | Advances single-flight compositor polling and retries pending bases when the native queue is temporarily unavailable during loading. |
| Game-thread execution | `RE::BSService::TaskQueue::QueueTask` | Runs leveled-base preset application, face-texture composition, finalization, publication-barrier polling, and catch-up actor refreshes inside the verified native main-thread drain. |
| Post-blend texture generation | Engine CharGen face compositor | Produces the four texture handles from `TESNPC::tintAVMData` before enabling `0x8000` and refreshing waiting actors. |
| Face material | CharGen geometry lookup and native task `40881` | Binds the retained template textures to the actor's live face after refresh. |
| Save dispatch | `REL::THook` at `98622+0xCD` | Exposes the original generated-face bit for the duration of the synchronous save call. |
| World replacement | `SaveLoadEvent`, `TESLoadGameEvent`, `GameResetEvent` | Fences posted callbacks on load begin, resumes on refusal, and retires old bindings and generated flag records on reset or successful load. |

## Startup preparation

`Config::RunScan` performs all filesystem and data resolution before runtime events are accepted:

1. `PackDiscovery` reads loose `.npc`, `.json`, and `.ref` files from `Data/SFSE/Plugins/OSF/Identity/Packs/<Pack>/<OwningPlugin>/<LocalFormID>.<format>` (reserving the pack name `CharUI Studio` so loose packs cannot shadow Studio saves). Each `.ref` file contains a single relative path resolved and sandboxed beneath `Data/SFSE/Plugins/Chargen/Presets/` to a target `.json` or `.npc` file. `StudioStore` separately scans user-saved `.npc` overrides under `Documents/My Games/Starfield/SFSE/OSFIdentity/Studio/<OwningPlugin>/<LocalFormID>.npc` into the built-in `CharUI Studio` pack.
2. `PackScanner` resolves the owning plugin and plugin-local FormID to the loaded runtime `TESNPC` (retaining canonical `TESFile::fileName` casing). Full, medium, and small plugins are handled separately. Both unique and non-unique NPCs and any race with matching preset/chargen data are accepted.
3. `Preset` dispatches by extension and normalizes either the CK-compatible `.npc` contract or CharGenMenu Version 2 `.json` contract. Body morph regions accept `[-1.0, 1.0]` matching `TESNPC::SetBodyMorph` (`ID 68208`).
   `Resolver` resolves EditorID references from `.npc` files and plugin-local form references from `.json` files, verifies race and sex match the target, and resolves headparts, morphs, colors, and AVM data.
4. Each scan resolves each canonical plugin and local ID once, including misses. Targets resolving to the same NPC base share one candidate list. Startup and the manager use `RecomputeCatalogState` to try an enabled pin, then default-priority `CharUI Studio` (when not explicitly ordered), then configured `packOrder`, and finally unlisted packs alphabetically. A failed candidate falls through for that NPC only. An explicit original look bypasses all packs. Shadowed candidates remain unevaluated at startup.
5. `OverlayRuntime::Arm` runs unconditionally when save protection installs (even with zero active assignments, so CharUI Studio and Identity Manager can apply looks live during the session) and applies each winning assignment directly onto its configured `TESNPC`.

## Direct preset application and AVM compositing

`ApplyPresetToNPC` operates directly on the target `TESNPC`:

1. Clears inherited facial-morph containers (`shapeBlendData`, `facialBoneValues`, `facialBoneGroupValues`) so vanilla morphs do not blend with the preset.
2. Applies body weights, body morph regions (`TESNPC::SetBodyMorph`), facial morph sliders (`SetShapeBlend`), and facial bone regions (`SetFacialBone` / `EnsureFacialBoneGroup`).
3. Replaces mismatched headpart slots (`1..kEyelashes`), adds requested headparts (`ChangeHeadPart`), sets skin tone and color atoms, replaces `tintAVMData` categories (`RemoveAVMData` / `SetAVMData`), and clears `faceNPC`.
4. Sets `actorBaseFlags |= 0x8000` (the runtime-generated-face bit tested by FaceDB) directly without calling `TESNPC::AddChange`. For AVM-bearing presets, `0x8000` is held clear until the FaceDB compositor finishes publishing so initial 3D builds do not request and cache an ungenerated face texture path prematurely.

Because Starfield's normal actor 3D rebuild does not composite `TESNPC::tintAVMData`, `FaceTextureCompositor` invokes the engine's CharGen compositor on the real `TESNPC`. Only one template can use the shared CharGen resources at a time. Before calling `Submit`, Identity checks that no prior Identity finalization is still uncommitted in the renderer, `PublicationBusy` (`1141378`) is zero, and `BSFaceGenManager` (`937826`) is idle with empty pending queues. After all requests report ready, Identity finalizes and yields. It enables `0x8000` and refreshes waiting actors only after a later native callback observes the finalized frame committed and `PublicationBusy` idle.

On Steam 1.16.244.0, finalization (`69634`) writes `CustomizationLayerTextures` and `FaceCustomizationRequest` under the StorageTable schedule lock and calls `54145`, advancing `PublishedCursor` (`821725`). On the next `Main_RenderSubmit`, `54146` consumes the packet and advances `ConsumedCursor` (`821728`), and `AppWriterSchedule::Commit` (`937240`, `+0x220`) commits every StorageTable column (bumping each column's CoW write epoch) before atomically incrementing `writeFrame`. `PublicationTicket` records both the post-finalize cursor and `writeFrame`, and `Stage::Publish` waits unconditionally (bounded by the 30-second deadline) until `ConsumedCursor` reaches the captured cursor, `writeFrame` advances past the captured frame, and `PublicationBusy` (`1141378`) is zero.

`FaceTextureCompositor` also retains the latest `PublicationTicket` globally across detached, replaced, reset, or disabled slots so a new `Submit` can never overwrite `CustomizationLayerConstants` inside an uncommitted StorageTable write epoch. If an external compositor user (such as `BSFaceGenManager` or CharGen) replaces the four shared texture handles at `910760` before finalization or retention, Identity declines to finalize or retain the superseded handles and requeues the base to `Submit` (up to `maxAttempts` retries) once the compositor is idle again.

A blocked `Submit` waits without a deadline because another compositor user can legitimately hold the shared resources. After 30 seconds, and at most once a minute, the log names the blocking condition. If finalization cannot record a usable ticket, Identity waits for everything published by the next check instead, so the compositor cannot stay blocked on an unusable record.

Keep submissions serialized through full StorageTable commit. On Steam 1.16.244.0, `69597` writes `CustomizationLayerConstants` in place while the current StorageTable write epoch is still open. Starting a second `Submit` before `Main_RenderSubmit` consumes the first job's `54145` update and commits `AppWriterSchedule` overwrites layer constant bitmasks for the in-flight frame, causing `CreationRendererPrivate::FaceCustomizationRenderPass` (`Starfield.exe+2B36E30`) to dereference a null texture column slot. Do not bypass the commit check on a second drain or use enqueue alone as a substitute for the publication barrier.

## Face material binding

Enabling the generated-face bit and refreshing the actor can leave the original material visible. On Steam 1.16.244.0 CharGen follows composition with a separate traversal (`69553+0x3D4` → `69552` → `69662` → `1015376`). Identity retains one set of four renderer references per configured base in the native drain. It checks that the shared outputs still match the submitted handles before finalizing and retaining them. A later composition for that base replaces the references and releases the old set. The cache contains no actor or geometry pointers. After a world reset the plan requires a fresh composition before binding.

The drain resolves the current face head part through `68105` and searches loaded 3D for its named geometry. The scheduler tracks only a mesh equality token across callbacks. Dispatching at first sight of the replacement mesh (about 60 ms after refresh) can still leave facial tint layers unchanged, so Identity samples at 50 ms intervals and requires the same mesh for 400 ms, with a 30 s deadline. This timing is an empirical safeguard. A new 3D event for a completed layered actor queues another material update without repeating the preset writes.

Identity supplies the template's own handles to the native task constructor (`40881`) and uses the same allocator, queue and wake sequence as `1015376`. The task owns references to the geometry and textures, retries pending materials (`1015375`), accepts a null CharGen completion flag and releases its references (`40882`). This avoids replacing shared CharGen slots to display a previously composed face. A queued task establishes dispatch only; use paired screenshots (e.g., via `-PackPortraits`) to verify rendering.

## Generated-face flag during saves

`FaceSaveGuard` records the value of `actorBaseFlags & 0x8000` before Identity changes a base. It tracks only differences, including the temporary clear while a preset waits for AVM textures. Repeated refreshes preserve the first value. Each write masks only that bit on a freshly resolved base with the expected identity and bit value. A mismatch retires the entry. The reset sink drops generated IDs using plugin-owned data only.

On Steam 1.16.244.0, the save manager calls `98623` at `98622+0xCD` after accepting a save and before closing the file. This includes requests that can skip the save-begin event. Startup installs the hook before applying any packs. The hook calls the current target so compatible earlier hooks remain in the chain.

At the outermost save, the guard pauses queued appearance work and exposes the original bits. It releases the tracking mutex before calling the engine. The guard restores the live overrides when the call returns, whether or not the save succeeded, including after a nested save. The guard writes no persistent metadata and makes no attempt to infer ownership of bits already stored in older saves.

The default scenario uses a named console save. The `-AllSaveTypes` scenario also issues `qsave` and calls `Game.RequestAutoSave()`. It compares the six live appearances after each write, then loads each file in three fresh processes for fallback, pack removal and framework removal. The release lifecycle option `-ExitSave` also archives the `savequit` file for the three reloads. The runner requests autosaves directly and does not test individual gameplay triggers.

## Leveled / dynamically created NPCs

Dynamic `FFxxxxxx` forms lack a plugin file for FaceDB texture paths. Identity reads `ExtraLeveledCreature` to find the configured template and composites once on that plugin-owned base. Each loaded clone receives the preset only after publication. Its `faceNPC` points to the template so `GetRootFaceNPC()` finds the shared textures. A clone that leaves during composition can finish on its next 3D event. If that event arrives during the unload check, the scheduler retains it for another check.

## Recovery and world lifetime

`OverlayPlan` owns queues, deadlines and completion records. Rebinds, ready actors and pending submissions have separate FIFO lists linked by configured form ID. A template occupies at most one list. Selecting work and checking for pending work take constant time regardless of the number of dormant templates. A ready template with more actors moves to the back after service. Rebinds take priority, and ready actors alternate with compositor work.

On an accepted load, Identity orders the templates awaiting their first composition once, after replaying deferred 3D events. More AVM layers go first, with lower configured form IDs breaking ties. The first readiness check can arrive late after loading, so a larger job gets that interval. Layer count is only an estimate of work. This makes the opening order predictable and can delay smaller templates. Later arrivals and retries follow the normal queues. A refused load preserves the existing order.

The SFSE worker posts one step and skips further dispatch while the plan has a reservation. The native drain checks ownership and resolves references from IDs for each step. The actor and base tokens are compared for equality and never dereferenced. Each step has its own serial, including continuations claimed under the state lock. Late results and drops cannot release a newer step.

After successful publication the drain can submit the next waiting template before refreshing the published actor. Only ready actors can share that asynchronous wait. The first poll always requires a later dispatch. If a ready actor leads that later dispatch, one poll may follow its refresh. Finalization, waits, failures and retries yield. A batch runs at most four steps and starts no additional step once 500 µs have elapsed. The budget cannot interrupt a step already in progress. A drop makes the reserved work available to the pump again.

Load begin suspends dispatch and invalidates queued callbacks while keeping pending work. A failed or refused request resumes that work. A reset or accepted replacement retires old actor bindings, pending composition and generated form records even if the engine reuses both IDs and addresses. A reset during loading keeps dispatch paused. The first completion replays events collected for the incoming world. Duplicate completion notifications have no effect.

Loading another save can restore a plugin-owned NPC's original head parts, morphs and tints even when the generated-face bit stays set. After a successful load the drain re-resolves each ready base, checks its identity and reapplies its selected preset, including the flag. This runs even when the NPC is in another cell and sends no 3D event. Layered presets reuse their published textures. Presets without AVM layers also rebind.

Returning to the main menu can replace the entire form table. A reset invalidates every template token. On the next load Identity resolves the original plugin and local ID, checks the runtime ID, resolves dependencies again from the parsed preset and applies it to the current NPC. Only observed templates queue new AVM work. An expired callback cannot install replacement dependencies.

Validation failures skip the assignment before mutation. An incompatible clone is rejected for that binding. A transient application or refresh failure allows up to three attempts. A composition or publication timeout after 30 seconds disables only that configured base until the next full reset or restart. Already-ready actors can run between polls. New compositions still require the global publication barrier to be idle. Submitted renderer carriers remain allocated for the process lifetime, including abandoned results. An exception during a world transition stops the runtime.

There is no rollback of native headpart, morph or tint writes after a partial failure. The affected NPC may retain incomplete changes until restart. The save guard covers the generated-face bit only.

## In-game manager, live switching and 3D preview

- **Catalog & persistence**: `PackScanner::RunScanWithCatalog` retains all discovered packs, per-NPC candidates, and structured issues in `Config::IdentityCatalog`. User overrides (pack order, disabled packs, per-NPC pack pins or forced-vanilla overrides) live in `Documents/My Games/Starfield/SFSE/OSFIdentity/manager.json` (`Config::ManagerConfig`), written atomically via a coalesced background writer (`AsyncManagerConfigWriter`) with schema-version preservation.
- **Live appearance changes.** The catalog records the selection. Only successful writes update runtime assignments. The menu suspends dispatch and tracks each preview until the native queue reconciles the latest selection on close. A restore resolves saved head parts and the face source before changing the NPC. Rejections retain the prior assignment. An interrupted write stops automatic changes for that NPC and asks the player to restart. Clone recovery is tracked separately. Restoration of a generated clone's missing race is still unverified.
- **Face textures.** A successful vanilla or unlayered write releases the old textures. A layered switch retains the old set until the renderer publishes its replacement. Only a ready slot can bind the result.
- **Native Scaleform UI and 3D portraits** `OSFIdentityManagerMenu` (`RE::GameMenuBase`, `Interface/OSFIdentityManagerMenu{,_LRG}.swf`) displays People and Packs beside a live portrait. `NpcPreviewStage` installs the CommonLibSF entry hooks for `CreateMenuActor`, `CopyPlayerInventory`, `InitFromNPC` and `ShouldAttachRef` together at `kPostLoad` and chains earlier hooks such as OSF Bestiary's. The sidebar remains usable at the main menu.
- **Portrait loading** Each new `MenuPaperDoll` phase gets six seconds to progress, even without an actor. Attachment needs the framing phase, actor 3D, scene and camera. Apparel may take another 500 ms. A timeout fails only the current selection. Each doll starts with default framing until a head or bounds sample arrives. Zoom moves from full body to face. After 300 ms the preview checks once for missing hair and requests a rebuild only when needed.
- **Optional OSF Settings bridge** — Identity registers the Settings page action at `kPostLoad`. The Home card and hotkey use the native menu, which becomes available after the scan and service initialization succeed, even with no packs. The page action closes Settings and queues Identity when Settings closes. It succeeds on the manager movie’s first full state response. Dispatch failure, reopening Settings, closing the manager, a load or reset, or a five-second timeout ends a pending request. Mod Issues reports configuration, pack (excluding disabled packs), and appearance runtime problems independently.
- **CharUI Studio integration ABI (`sdk/OSFIdentityAPI.h`)** — `OSFIdentity_RequestAPI` exports a versioned `v1.0` C ABI for live NPC editing plugins (such as `CharUI Next`). Game-drain-only calls enforce `RE::BSService::TaskQueue::GetDrainOwnerThreadID()` ownership, suspend background overlay dispatch during active Studio edit sessions, capture vanilla snapshots before mutation, write/delete `.npc` overrides atomically via `AsyncStudioPresetWriter` under `Documents/My Games/Starfield/SFSE/OSFIdentity/Studio/`, and flush pending disk writes when a committed Studio session ends.
