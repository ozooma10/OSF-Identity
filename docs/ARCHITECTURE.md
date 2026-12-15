# Architecture

OSF Identity applies `.npc` and CharGenMenu Version 2 `.json` presets directly to target `TESNPC` forms at startup without editing plugin files or calling `TESNPC::AddChange`. Starfield can still serialize the generated-face flag when it saves a base for another reason.

The complete flow is:

```text
SFSE plugin load
  -> byte-gate the 7 CharGen face-texture compositor sites (fail closed on mismatch)

SFSE kPostPostDataLoad
  -> discover, parse, resolve, and select pack assignments
  -> verify and install save protection before changing any NPC
  -> apply each selected preset directly onto its configured TESNPC
       - no AVM post-blend layers: enable runtime generated-face flag (0x8000) immediately -> ready
       - has AVM post-blend layers: leave 0x8000 clear until textures composite -> dormant
  -> register the ReferenceSet3d sink

Starfield ReferenceSet3d event
  -> if the actor's base is a dynamically created leveled TESNPC (FFxxxxxx),
     recover its configured plugin base via ExtraLeveledCreature and route it to that configured base
  -> if the base (and any leveled runtime base) is already ready, do nothing
  -> otherwise record the actor reference and queue single-flight work on the native main-thread queue:
       - for newly encountered leveled FFxxxxxx bases, apply preset with faceNPC = configured plugin base
       - if the configured plugin base still needs AVM post-blend layers:
           -> submit the plugin-owned configured TESNPC to the engine CharGen face-texture compositor
           -> poll until all generated texture resources report ready
           -> finalize into FaceDB, advance one native drain tick, and wait for the publication barrier
       - enable actorBaseFlags |= 0x8000 (without calling AddChange)
       - refresh waiting loaded actor references once via Actor::RefreshAppearance(false, 0x28, false)
```

## Game integration points

| Integration point | API | Purpose |
| --- | --- | --- |
| Startup application | `SFSE::MessagingInterface::kPostPostDataLoad` | Scans packs, resolves dependencies, and applies presets directly to plugin-owned `TESNPC` records before any save loads or actor 3D is built. |
| Actor 3D lifecycle | `RuntimeComponentDBFactory::ReferenceSet3d` event source | Triggers lazy AVM texture compositing on first encounter and inherits configured assignments onto dynamically created leveled `TESNPC`s via `ExtraLeveledCreature` (`REL::ID(44957)`). |
| Retry scheduling | `SFSE::TaskInterface::AddPermanentTask` | Advances single-flight compositor polling and retries pending bases when the native queue is temporarily unavailable during loading. |
| Game-thread execution | `RE::BSService::TaskQueue::QueueTask` | Runs leveled-base preset application, face-texture composition, finalization, publication-barrier polling, and catch-up actor refreshes inside the verified native main-thread drain. |
| Post-blend texture generation | Engine CharGen face compositor (7 byte-gated sites) | Composites `TESNPC::tintAVMData` layers (freckles, makeup, scars, wrinkles, complexion) into FaceDB before enabling `0x8000` and refreshing waiting actors. |
| Save dispatch | `REL::THook` at `98622+0xCD` | Exposes the original generated-face bit for the duration of the synchronous save call. |
| World reset | `GameResetEvent` | Retires generated-base flag records before their IDs can be reused. |

## Startup preparation

`Config::RunScan` performs all filesystem and data resolution before runtime events are accepted:

1. `PackDiscovery` reads loose `.npc` and `.json` files from `Data/SFSE/Plugins/OSFIdentity/Packs/<Pack>/<OwningPlugin>/<LocalFormID>.<format>`.
2. `PackScanner` resolves the owning plugin and plugin-local FormID to the loaded runtime `TESNPC`. Full, medium, and small plugins are handled separately. Both unique and non-unique NPCs and any race with matching preset/chargen data are accepted.
3. `Preset` dispatches by extension and normalizes either the CK-compatible `.npc` contract or CharGenMenu Version 2 `.json` contract.
   `Resolver` resolves EditorID references from `.npc` files and plugin-local form references from `.json` files, verifies race and sex match the target, and resolves headparts, morphs, colors, and AVM data.
4. If several valid packs resolve to the same NPC base, the alphabetically earliest pack folder wins.
5. `OverlayRuntime::Arm` applies each winning assignment directly onto its configured `TESNPC`.

## Direct preset application and AVM compositing

`ApplyPresetToNPC` operates directly on the target `TESNPC`:

1. Clears inherited facial-morph containers (`shapeBlendData`, `facialBoneValues`, `facialBoneGroupValues`) so vanilla morphs do not blend with the preset.
2. Applies body weights, body morph regions (`TESNPC::SetBodyMorph`), facial morph sliders (`SetShapeBlend`), and facial bone regions (`SetFacialBone` / `EnsureFacialBoneGroup`).
3. Replaces mismatched headpart slots (`1..kEyelashes`), adds requested headparts (`ChangeHeadPart`), sets skin tone and color atoms, replaces `tintAVMData` categories (`RemoveAVMData` / `SetAVMData`), and clears `faceNPC`.
4. Sets `actorBaseFlags |= 0x8000` (the runtime-generated-face bit tested by FaceDB) directly without calling `TESNPC::AddChange`. For AVM-bearing presets, `0x8000` is held clear until the FaceDB compositor finishes publishing so initial 3D builds do not request and cache an ungenerated face texture path prematurely.

Because Starfield's normal actor 3D rebuild does not composite `TESNPC::tintAVMData`, `FaceTextureCompositor` invokes the engine's CharGen compositor on the real `TESNPC`. `OverlayRuntime` serializes compositing single-flight across bases (one active base at a time) to avoid concurrent contention on CharGen's shared render resources. Once `IsFaceTextureCompositeReady` succeeds, it finalizes the output, advances one native drain tick, waits for `IsFaceTexturePublicationIdle`, enables `0x8000`, marks the base `kReady`, and refreshes loaded waiting references once.

## Generated-face flag during saves

`FaceSaveGuard` records the value of `actorBaseFlags & 0x8000` before Identity changes a base. It tracks only differences, including the temporary clear while a preset waits for AVM textures. Repeated refreshes preserve the first value. Each write masks only that bit on a freshly resolved base with the expected identity and bit value. A mismatch retires the entry. The reset sink drops generated IDs using plugin-owned data only.

On Steam 1.16.244.0, the save manager calls `98623` at `98622+0xCD` after accepting a save and before closing the file. This includes requests that can skip the save-begin event. Startup verifies the Address Library mappings, call argument setup and reset event source before applying any packs. The hook calls the current target so compatible earlier hooks remain in the chain.

At the outermost save, the guard pauses queued appearance work and exposes the original bits. It releases the tracking mutex before calling the engine. Scope exit restores the live overrides on success or failure, including after a nested save. The guard writes no persistent metadata and makes no attempt to infer ownership of bits already stored in older saves.

The default scenario uses a named console save. The `-AllSaveTypes` scenario also issues `qsave` and calls `Game.RequestAutoSave()`. It compares the six live appearances after each write, then loads each file in three fresh processes for fallback, pack removal and framework removal. It does not exercise exit saves or the gameplay triggers for an autosave.

## Leveled / dynamically created NPCs

When an actor spawns with a dynamically created `FFxxxxxx` `TESNPC` (`base->IsCreated()`), `OverlayRuntime::OnReferenceSet3d` queries `ExtraLeveledCreature` for its configured plugin base. Dynamic `FFxxxxxx` forms have no owning plugin file (`loadOrderIndex = 0xFFFF`), so generated FaceDB texture paths do not resolve if composited directly on the `FFxxxxxx` base. Instead, `OverlayRuntime` applies the preset to the runtime `FFxxxxxx` `TESNPC` with `faceNPC` set to the plugin-owned configured `TESNPC` and composites generated face textures once on that configured base. Starfield's native `GetRootFaceNPC()` resolution then loads the composited AVM face textures onto every leveled clone without hooks and without re-compositing per clone. Tracking the handled `TESNPC*` pointer alongside each runtime FormID ensures a newly loaded save's regenerated `FFxxxxxx` NPC is handled cleanly without stale bindings.
