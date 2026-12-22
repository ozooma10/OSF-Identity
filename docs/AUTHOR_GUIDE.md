# NPC Appearance Replacer Pack Authoring Guide

OSF Identity uses a filesystem pack format. A pack is a folder of `.npc`, `.json`, or `.ref` files arranged by target plugin and plugin-local FormID.

Three entry types are accepted:

- `.npc`: Creation Kit or CharGenMenu export.
- `.json`: CharGenMenu Version 2 export.
- `.ref`: Distribution pointer to an installed preset under `Data/SFSE/Plugins/Chargen/Presets/` (no copying required; updates to the source preset mod carry forward automatically).

## Pack layout

Install packs beneath:

```text
Data/SFSE/Plugins/OSF/Identity/Packs/
```

A complete pack looks like this:

```text
Data/SFSE/Plugins/OSF/Identity/Packs/
  Cool_Appearance_Pack/              # pack name
    Starfield.esm/                  # plugin that owns the target NPC
      00005983.npc                  # target's plugin-local FormID
    ExampleCompanion.esm/
      0000082A.json
  Example_Companions_Distribution/  # distribution pack using .ref pointers
    Starfield.esm/
      00005983.ref                  # contains: Example_Sarah.json
```

All pack folders and preset files must be installed as loose files. OSF Identity does not discover packs from BA2 archives.

### Distribution packs (`.ref` pointers)

To distribute an existing CharGenMenu preset mod without copying or redistributing the original author's preset files, place a plain UTF-8 `.ref` file at `<Pack>/<OwningPlugin>/<LocalFormID>.ref` containing a single relative path under `Data/SFSE/Plugins/Chargen/Presets/`, for example:

```text
Example_Sarah.json
```

Subfolders under `Data/SFSE/Plugins/Chargen/Presets/` are supported (`Subfolder/Example_Sarah.json` or `Subfolder\Example_Sarah.json`). Rules:

- Must be a single line (no control characters, drive letters, leading slashes, or `..` segments) ending in `.json` or `.npc`. Chaining `.ref` to `.ref` is rejected.
- Must resolve inside `Data/SFSE/Plugins/Chargen/Presets/` (symlinks escaping that directory are rejected).
- If the referenced preset is not installed on the player's PC, OSF Identity logs a `referenced_preset_missing` warning, skips that NPC, and tries the next eligible pack.
- When the player updates the original CharGenMenu preset mod, OSF Identity automatically loads the updated file on next launch.

In Pack Maker, click **Release** and choose **Reference presets from other mods**. Those presets go in the ZIP as `.ref` files instead of copies, and the Nexus description lists the original mods. In the web version, drop in the preset mod's ZIP and check **Distribution Pack (reference CharGen presets)**.

## Creating a pack

### Using Pack Maker (recommended)

Pack Maker is a Windows app that works with Mod Organizer 2 and Vortex. It's in the optional Pack Maker ZIP.

**Mod Organizer 2:**

1. Install the ZIP as a mod in MO2 and enable it.
2. In MO2's right pane, open the **Data** tab and expand `Tools` → `OSF Identity Pack Maker`.
3. Right-click `OSF Identity Pack Maker.exe` and choose **Add as executable**.
4. Click **OK**, choose it in the launch dropdown, and click **Run**.

**Vortex:**

1. Install the ZIP in Vortex and click **Deploy Mods**.
2. Run `Tools\OSF Identity Pack Maker\OSF Identity Pack Maker.exe` from your Starfield folder, or add it as a tool on Vortex's **Dashboard**.

In Pack Maker:

- **Add looks** lists the CharGenMenu presets in your active profile and guesses who each one is for. You can also open or drop in preset files. For an NPC that isn't in the list, type its plugin and FormID, such as `Starfield.esm|5983`.
- Each person shows which mods players need for that look, and anything to fix. Pack Maker also corrects mistakes that Identity would reject, such as missing `Dependencies`.
- **Save to MO2** makes the pack its own MO2 mod (the first time, close Pack Maker, press **F5** in MO2, and tick the new mod). **Save to Starfield** in Vortex writes the pack straight to `Data/SFSE/Plugins/OSF/Identity/Packs/`.
- **Release** makes a ZIP in `Documents\Identity Packs`, with an installer that lets players choose who to change, and a Nexus description you can paste.

### Web version

The [web version](https://ozooma10.github.io/OSF-Identity/) runs in your browser and doesn't connect to your mod manager. Everything runs locally on your PC. Download the pack and install the ZIP like any other mod.

Its main features:

- **Batch builds & round-trip edits:** Drop single presets, batches, or existing pack ZIPs/folders to reopen with NPCs already assigned. Duplicate any valid preset onto multiple NPCs in one click.
- **Preset inspector & 1-click fixes:** Inspect hair/eye/skin/body details, headparts, and face layers with RGB color swatches; repair UTF-8 BOMs, wrong `.json`/`.npc` extensions, missing or duplicate `Dependencies`, duplicate `HeadParts`, unquantized CharGenMenu tint intensities, and extra face sliders; tweak layer tints/intensities, remove unwanted layers or mod headparts, and adjust body weights/regions with per-preset Reset.
- **Preflight audit & Nexus BBCode:** Tracks required `.esm`/`.esp`/`.esl` plugins, extra face sliders, custom loose `.dds` textures, and missing body morphs with per-NPC attribution, 1-click sidebar filtering, editable Nexus URLs, and paste-ready BBCode/README output.
- **Optional FOMOD installer:** For packs with 2+ NPCs, optionally generate a FOMOD 5.0 installer (`fomod/info.xml` + `fomod/ModuleConfig.xml`) with per-NPC checkboxes grouped by category while remaining compatible with manual extraction and round-trip Pack Maker reopen.
- **Multi-Pack Mix & Conflict Resolver:** Drop 2+ packs together to compare overlapping NPCs side by side using OSF Identity's exact ordinal ASCII tie-breaking, pick your preferred look per NPC, and export a merged `00_` personal override or minimal conflict patch.
- **Log Inspector:** Parses `OSF Identity.log` to show winners, selection reasons, runtime warnings and fixes for skipped presets.

### Assembling a pack manually

1. Export either a supported `.npc` or CharGenMenu Version 2 `.json` preset.
2. Find the target's base NPC record. Use the plugin that owns that record and its plugin-local FormID.
3. Create a directory named exactly like the owning plugin, including its `.esm`, `.esp`, or `.esl` extension.
4. Name the preset with the hexadecimal local FormID while preserving its `.npc` or `.json` extension.
5. Put the plugin directory inside a uniquely named pack folder under `Packs/`.
6. Fully restart Starfield through SFSE. Packs are scanned once during startup.

For example, Sarah Morgan's base NPC is `Starfield.esm:00005983`, so her preset belongs at:

```text
Cool_Appearance_Pack/Starfield.esm/00005983.json
```

## Target rules

- FormIDs must contain one to eight hexadecimal digits without `0x`.
- The numeric local FormID cannot exceed `00FFFFFF`.
- Full, medium, and small plugins are supported.
- Targets must resolve to a loaded `TESNPC` base record. Both unique and non-unique NPCs, as well as custom races with valid chargen data, are supported.
- The preset must use the same race and sex as the target. Race and sex conversion are not supported.
- Each pack may contain only one preset for a target. `5983.npc`, `00005983.json`, and `00005983.ref` identify the same local FormID and therefore conflict. The scanner rejects all conflicting files in that pack, even when one file is empty or a referenced preset is missing. A different pack can still supply that NPC.
- A preset replaces the target's complete face-and-body appearance. OSF Identity does not apply independent appearance layers.

The runtime validates forms referenced by the preset, including its race, headparts, morph data, colors, and AVM entries.
CharGen JSON `Dependencies` must name every plugin used by its `Race` and `HeadParts` references, and every listed plugin must be loaded.
If required forms cannot be resolved, that preset is skipped.

Use game-relative DDS paths such as `textures\actors\example.dds` in
`HeadPartData[].Texture`. Identity accepts matching FaceDB entries or files
it can open through the game's resource stream. For a custom race, export
sliders from that race. Numeric slider IDs can differ between races.

Omitting `BodyMorphRegionValues` or leaving it empty resets the target's
body regions to neutral. When provided, the five region values accept the
signed engine range `[-1.0, 1.0]`. Include every accessory you want to keep in
`HeadParts`.

In CK presets, a slider with ID zero needs a group name. In CharGenMenu JSON,
use one spelling per numeric ID in each of `Morphs` and `AdditionalSliders`.
A padded key such as `0108` is fine on its own. Including both `0108` and `108`
in the same object makes the preset invalid. Repeating the exact same key
replaces the entire earlier value, including all groups in a morph region.

### Extra face sliders

Some mods, such as Facial Preset Settings, add face sliders to CharGenMenu.
If you export a preset while one is installed, the preset can include sliders
the base game doesn't have. Identity then skips the whole preset for any
player without that mod, even if those sliders are set to 0.

The preset's `Dependencies` list doesn't mention this. Pack Maker points it
out and adds the requirement to the pack's README and Nexus text. If all extra
sliders are `0`, it can remove them without changing the face, so players don't
need the slider mod. If any extra sliders are non-zero, either name the exact
slider mod on your page, remove them in Pack Maker (which changes the face), or
remake and export the look without
the slider mod installed.

## Conflicts

The manager tries an enabled NPC pin first, then built-in **CharUI Studio** edits (unless explicitly moved lower in **Packs**), then the order in **Packs**, then unlisted folders alphabetically (case-insensitive first). **Original look** skips every pack for that NPC. If a preset fails, the scanner continues with the next eligible pack. It stops at the first usable preset, so a shadowed file may still have errors.

Choose a stable, distinctive pack folder name (the name `CharUI Studio` is reserved for built-in Studio saves and skipped under `Packs/`). The log identifies both the winner and any pack it shadows.

## Runtime and saves

OSF Identity applies selected presets to `TESNPC` forms in memory at startup and composites post-blend AVM face layers on first encounter. It avoids calling `TESNPC::AddChange`. During saving, Identity temporarily restores each original generated-face flag so Starfield can save changes to that NPC without recording Identity's temporary flag.

Removing a pack requires a full game restart. With the pack absent, another valid pack can win; otherwise plugin-owned NPCs load with their original appearance. Note that dynamically created leveled NPCs (`FFxxxxxx`) are serialized in full by Starfield itself once spawned into a save.

## Logs

```text
Documents/My Games/Starfield/SFSE/Logs/OSF Identity.log
```
