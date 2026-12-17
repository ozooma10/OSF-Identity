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
- If the referenced preset is not installed on the player's PC, OSF Identity logs a `referenced_preset_missing` warning, skips that NPC, and lets any alphabetically later valid pack win as a fallback.
- When the player updates the original CharGenMenu preset mod, OSF Identity automatically loads the updated file on next launch.

In Pack Maker, drop a CharGenMenu preset archive (such as a Nexus ZIP containing `SFSE/Plugins/Chargen/Presets/*.json`) and check **Distribution Pack (reference CharGen presets)** to export `.ref` pointers, optional per-NPC FOMOD checkboxes, and pre-audited Nexus requirements BBCode without copying the source presets.

## Creating a pack

### Using Pack Maker (recommended)

Use the [OSF Identity Pack Maker](https://ozooma10.github.io/OSF-Identity/) or the offline `OSF-Identity-Pack-Maker.html` (from the optional Pack Maker release archive or [tools/pack-maker](../tools/pack-maker/OSF-Identity-Pack-Maker.html)). Everything runs locally on your PC.

Key authoring features:

- **Batch builds & round-trip edits:** Drop single presets, batches, or existing pack ZIPs/folders to reopen with NPCs already assigned. Duplicate any valid preset onto multiple NPCs in one click.
- **Preset inspector & 1-click fixes:** Inspect hair/eye/skin/body details, headparts, and face layers with RGB color swatches; repair UTF-8 BOMs, wrong `.json`/`.npc` extensions, missing or duplicate `Dependencies`, duplicate `HeadParts`, unquantized CharGenMenu tint intensities, and extra face sliders; tweak layer tints/intensities, remove unwanted layers or mod headparts, and adjust body weights/regions with per-preset Reset.
- **Preflight audit & Nexus BBCode:** Tracks required `.esm`/`.esp`/`.esl` plugins, extra face sliders, custom loose `.dds` textures, and missing body morphs with per-NPC attribution, 1-click sidebar filtering, editable Nexus URLs, and paste-ready BBCode/README output.
- **Optional FOMOD installer:** For packs with 2+ NPCs, optionally generate a FOMOD 5.0 installer (`fomod/info.xml` + `fomod/ModuleConfig.xml`) with per-NPC checkboxes grouped by category while remaining compatible with manual extraction and round-trip Pack Maker reopen.
- **Multi-Pack Mix & Conflict Resolver:** Drop 2+ packs together (or load active packs via the MO2 bridge) to compare overlapping NPCs side by side using OSF Identity's exact ordinal ASCII tie-breaking, pick your preferred look per NPC, and export a merged `00_` personal override or minimal conflict patch.
- **Log Inspector:** Parses `OSF Identity.log` to highlight active winners, alphabetically shadowed packs, runtime warnings, and exact fixes for skipped presets.

### Running Pack Maker inside Mod Organizer 2 (live load-order mode)

You can connect Pack Maker live to your active MO2 profile in two ways:

- **Native MO2 Tool Plugin (no MO2 lock, creates standalone MO2 mods):** Copy [osf_identity_pack_maker.py](../tools/pack-maker/mo2-plugin/osf_identity_pack_maker.py) into `<MO2>\plugins\` (alongside `OSF-Identity-Pack-Maker.html`, or select the HTML once when prompted), restart MO2, and click **Tools → OSF Identity Pack Maker**. MO2 stays unlocked while you work, and saving creates and enables a standalone mod folder in MO2 (preserving `meta.ini` on updates) instead of dumping files into Overwrite.
- **MO2 Executable (no plugin install):** Add [OSF-Identity-Pack-Maker.cmd](../tools/pack-maker/OSF-Identity-Pack-Maker.cmd) as an MO2 Executable (no arguments needed) and click **Run**. Under USVFS, the built-in PowerShell helper ([osf-pack-maker.ps1](../tools/pack-maker/osf-pack-maker.ps1)) starts a private `127.0.0.1` loopback bridge connected to your active MO2 profile (outside MO2, run `.\osf-pack-maker.ps1 -Serve` for Vortex or manual `Data\` installs). Click **Finish & Unlock MO2** in the browser bar when done.

Both modes expose the same live features inside Pack Maker:

- Verifies every required plugin against your active `Plugins.txt` + virtual `Data\` (`Enabled`, `Disabled in Plugins.txt`, or `Missing in MO2`) and checks custom `.dds` face textures against loose files in `Data\Textures\`.
- Flags active pack conflicts in `Data\SFSE\Plugins\OSF\Identity\Packs\` before launching Starfield, with a 1-click `Use 00_ priority` button and a drawer to load any or all active packs straight into the Conflict Resolver.
- Lets you browse exported CharGenMenu presets, scan enabled modded `.esm`/`.esp`/`.esl` plugins directly from `Data\`, auto-load `OSF Identity.log`, and save BOM-free packs straight into MO2 (as a standalone mod or into `Data\SFSE\Plugins\OSF\Identity\Packs\<PackName>\`, with overwrite confirmation).

The Windows helper also provides standalone CLI commands (`-FindPresets`, `-CheckLog`, `-CheckConflicts`, `-InstallZip`, `-ExtractArchive`, `-Menu`) and drag-and-drop shortcuts on `OSF-Identity-Pack-Maker.cmd`.

### Running Pack Maker from Vortex

1. Extract the Pack Maker ZIP to a folder outside the game. Don't install it as a mod.
2. On Vortex's Dashboard or Tools page, add a new tool.
3. Set **Target** to `OSF-Identity-Pack-Maker.cmd` and **Command Line** to `-Serve`.
4. Turn on **Run in shell** and save.
5. Deploy your mods, then run the tool. Click **Finish** in Pack Maker when you're done.

Download the pack and install the ZIP in Vortex. **Save Pack to MO2 / Data** writes straight into the game's `Data` folder, where Vortex can't manage or remove it.

If the tool's window says the Data folder wasn't found, add its path to **Command Line**, for example `-Serve -GameDataPath "D:\SteamLibrary\steamapps\common\Starfield\Data"`.

### Assembling a pack manually

1. Export either a supported `.npc` or CharGenMenu Version 2 `.json` preset.
2. Find the target's base NPC record. Use the plugin that owns that record and  plugin-local FormID.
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
- Each pack may contain only one preset for a target. `5983.npc`, `00005983.json`, and `00005983.ref` identify the same local FormID and therefore conflict.
- A preset replaces the target's complete face-and-body appearance. OSF Identity does not apply independent appearance layers.

The runtime validates forms referenced by the preset, including its race, headparts, morph data, colors, and AVM entries. 
CharGen JSON `Dependencies` must name every plugin used by its `Race` and `HeadParts` references, and every listed plugin must be loaded. 
If required forms cannot be resolved, that preset is skipped.

Use game-relative DDS paths such as `textures\actors\example.dds` in
`HeadPartData[].Texture`. Identity accepts matching FaceDB entries or files
it can open through the game's resource stream. For a custom race, export
sliders from that race. Numeric slider IDs can differ between races.

Omitting `BodyMorphRegionValues` or leaving it empty resets the target's
body regions to neutral. Include every accessory you want to keep in
`HeadParts`.

### Extra face sliders

Some mods, such as Facial Preset Settings, add face sliders to CharGenMenu.
If you export a preset while one is installed, the preset can include sliders
the base game doesn't have. Identity then skips the whole preset for any
player without that mod, even if those sliders are set to 0.

The preset's `Dependencies` list doesn't mention this. Pack Maker flags the
preset as **Needs extra face sliders**, distinguishes unused `0`-value extra
sliders from non-zero ones, and adds the requirement to the pack's README and
Nexus text. If all extra sliders are `0`, Pack Maker can strip them losslessly
in one click so players don't need the slider mod. If any extra sliders are
non-zero, either name the exact slider mod on your page, strip them in Pack
Maker (with a slight face-shape change), or remake and export the look without
the slider mod installed.

## Conflicts

If several valid packs target the same NPC, the alphabetically earliest pack folder name wins. Comparison is case-insensitive first and does not use mod-manager priority.

Choose a stable, distinctive pack folder name. The log identifies both the winner and any pack it shadows.

## Runtime and saves

OSF Identity applies selected presets to `TESNPC` forms in memory at startup and composites post-blend AVM face layers on first encounter. It avoids calling `TESNPC::AddChange`. During saving, Identity temporarily restores each original generated-face flag so Starfield can save changes to that NPC without recording Identity's temporary flag.

Removing a pack requires a full game restart. With the pack absent, another valid pack can win; otherwise plugin-owned NPCs load with their original appearance. Note that dynamically created leveled NPCs (`FFxxxxxx`) are serialized in full by Starfield itself once spawned into a save.

## Logs

```text
Documents/My Games/Starfield/SFSE/Logs/OSF Identity.log
```
