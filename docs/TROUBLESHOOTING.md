# Troubleshooting

Start by checking the in-game Identity Manager (**Needs attention** group → open the character → expand **Technical details**) or the OSF Identity log:

```text
Documents/My Games/Starfield/SFSE/Logs/OSF Identity.log
```

User pack order, disabled packs, per-NPC look overrides, and CharUI Studio saves are stored separately from your mod folders under:

```text
Documents/My Games/Starfield/SFSE/OSFIdentity/manager.json
Documents/My Games/Starfield/SFSE/OSFIdentity/Studio/
```

OSF Settings lists problems with `manager.json` separately from pack problems in **Mod Issues**. Both can appear alongside a startup error.

If the manager says **Session only**, you can still switch looks. Identity leaves the file untouched. Check the warning in the log, then exit Starfield and back up the file before repairing it. For an unsupported version, use a compatible build. For a read error, check file permissions and close any app locking the file. Restart Starfield to load the settings again.

You can also drop `OSF Identity.log` into the **Log Inspector** tab of the [web Pack Maker](https://ozooma10.github.io/OSF-Identity/). It explains which presets were skipped and how to fix them.

Packs are scanned once during startup. Fully exit and restart Starfield after installing, removing, renaming, or changing a pack.

## No log file

OSF Identity did not load. Check that:

- Starfield was launched through SFSE.
- `OSF Identity.dll` is enabled and appears at `Data/SFSE/Plugins/OSF Identity.dll` in the mod manager's virtual filesystem.
- Address Library for SFSE is installed and enabled.
- The installed plugin and Address Library support the current Starfield version.

Check the SFSE loader log for a plugin-loading error if `OSF Identity.log` is still absent.

## No active assignments

Means the plugin loaded and armed the runtime for Identity Manager and CharUI Studio, but no installed pack preset was active at startup:

```text
[PackScanner] startup scan found no active assignments; overlay runtime armed for Studio/Manager
```

The preceding warnings explain why. A valid pack uses this exact loose-file
layout:

```text
Data/SFSE/Plugins/OSF/Identity/Packs/
  My_Pack/
    Starfield.esm/
      00005983.npc
```

Common discovery messages:

- `package_root_missing` - the `Packs` directory is missing or installed at
  the wrong path.
- `stray_package_root_file` - a file was placed directly inside `Packs/`;
  every pack needs its own folder.
- `invalid_convention_layout` - a preset is at the pack root, a directory is
  nested too deeply, or another unsupported entry was found.
- `invalid_convention_plugin` - the owning-plugin folder is not a valid
  `.esm`, `.esp`, or `.esl` filename.
- `invalid_convention_form_id` - the filename is not a one-to-eight-digit
  plugin-local hexadecimal FormID, contains `0x`, or exceeds `00FFFFFF`.
- `invalid_preset` - the `.npc` or `.json` file is empty, too large,
  inaccessible, or resolves outside its pack folder.
- `invalid_reference` - a `.ref` file is empty, malformed, chains to another
  `.ref`, uses an absolute/traversal path, or resolves outside
  `Data/SFSE/Plugins/Chargen/Presets/`.
- `referenced_preset_missing` - a `.ref` file points to a CharGenMenu preset
  that is not installed under `Data/SFSE/Plugins/Chargen/Presets/`. Install the
  required preset mod and restart Starfield.
- `duplicate_convention_filename` or `duplicate_target` - the pack contains
  more than one filename for the same target.
- `reserved_pack_name` - a folder inside `Packs/` was named `CharUI Studio`,
  which is reserved for built-in CharUI Studio edits. Rename the pack folder.

The pack folders and preset files must be loose files.

## A target or preset was skipped

Look for one of these messages:

- `plugin not loaded` - the owning-plugin folder does not exactly identify an enabled plugin, or that required plugin is missing.
- `formID out of range for plugin tier` - the local FormID does not fit the owning plugin's full, medium, or small tier.
- `did not resolve to TESNPC` - the ID is wrong or refers to a non-NPC form (such as a placed actor reference instead of the base NPC).
- `preset issue` - the file is malformed or does not satisfy the contract selected by its extension (for example, `missing_slider_group` for a `.npc` bone slider with `ID: 0` and empty `GroupName`, or `duplicate_numeric_id` for aliased numeric keys such as `0108` and `108`). Use a real Creation Kit/CK-compatible `.npc` or CharGenMenu Version 2 `.json` export.
- `dependency issue` - a race, headpart, morph, color, or AVM entry referenced by the preset could not be resolved or is incompatible with the target. The issue code and field printed on the same line identify the failed value.
- `bone_slider_not_found` means the preset uses a face slider your game doesn't have. Install the face slider mod it was made with, such as Facial Preset Settings, and fully restart Starfield. The log has one line for each missing slider. If the extra sliders in the preset are all `0` (unused), Pack Maker can remove them without changing the face, so the slider mod is no longer needed.
- `texture_not_found` means the texture did not match that layer in FaceDB and the game could not open it as a resource stream. Check the path and installed assets. For a custom texture stored only in a DX10 archive, try a loose DDS at the same path. A FaceDB match alone cannot verify the contents of the DDS.
- A shadowed preset was skipped once another look won. The scanner did not validate it. For `reason=pin`, change the selected look in **People**. For `reason=priority`, move the preferred pack higher in **Packs**. For `reason=alphabetical`, set a pack order or choose a look for this NPC. Older logs always said “alphabetically earlier” even when the manager overrode that order.

The preset and target must have the same race and sex. Race conversion and sex conversion are not supported.

## The actor still looks vanilla (or missing makeup / scars / freckles)

Search the log for startup summaries (and per-NPC debug traces in debug builds):

```text
[PackScanner] preset selection overview: ...
[OverlayRuntime] startup apply complete: ready=... awaitingAVM=... failed=...
```

In debug builds, per-NPC startup application and first-encounter AVM compositing also log:

```text
[NPCPresetApplicator] applied preset directly to base=...
[FaceTextureCompositor] submitted ... generated face-texture requests ...
[FaceTextureCompositor] finalized generated face textures ...
[OverlayRuntime] face-texture publication barrier cleared ...
[OverlayRuntime] refreshed actor ref=... base=...
```

Other relevant messages:

- `leveled actor inherited preset` - the placed actor uses a dynamically created `FFxxxxxx` NPC rather than the configured pack target. The runtime applies the preset with `faceNPC` pointing to the configured plugin base and reuses its composited face textures.
- `changed or unloaded, refresh skipped` means the actor left before refresh or the reference changed. A returning leveled actor can retry on its next 3D event.
- `clone application retry` indicates a transient failure. After three attempts, or an incompatible race, the runtime rejects that actor binding for this world.
- A composition or publication timeout after 30 seconds disables that configured base for this session. Other assignments remain eligible. New texture submissions wait for the engine publication barrier to clear. Affected NPCs can show partial changes until restart.
- `face-texture submission for base=... has waited ...s because ...` - another user of the game's face compositor, such as the character creator, still holds it. The NPC keeps its previous face until the named condition clears, then continues without a restart. Report repeated messages during normal play with the complete log.
- `superseded ... retrying` means another compositor user replaced the shared textures. After three attempts the message ends in `disabling base` and that configured base stays disabled for this session.
- If SFSE reports OSF Identity as `disabled, incompatible with current version of the game`, the DLL targets a different Starfield version. Use a matching OSF Identity build.
- `save protection unavailable` - Identity could not hook the save call, so it skipped all assignments. Another plugin may have replaced that call.

## Native queue drop

This critical message means a guarded main-thread task did not run because it reached the wrong drain thread:

```text
[NativeMainThreadQueue] DROP
```

The rejected base remains pending and retries on the next tick. Repeated drops without a later completion indicate a queue compatibility problem; preserve the complete log and report it.

## A removed pack still applies

Fully exit Starfield before testing pack removal. Then confirm the old pack is absent from the mod manager's virtual path:

```text
Data/SFSE/Plugins/OSF/Identity/Packs/
```

Also check for duplicate OSF Identity framework installations or another pack targeting the same NPC.
For a save made with an older build, compare against a save from before the affected pack was active. The current build protects new writes. It cannot tell whether a previously stored generated-face flag came from Identity, the game or another mod. Starfield can also serialize dynamically spawned leveled NPCs (`FFxxxxxx`) in full.
