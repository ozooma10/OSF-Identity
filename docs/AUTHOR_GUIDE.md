# NPC Appearance Replacer Pack Authoring Guide

OSF Identity uses a filesystem pack format. A pack is just a folder of `.npc` or `.json` presets arranged by target plugin and plugin-local FormID.

Two preset formats are accepted:

- `.npc`: Creation Kit or CharGenMenu export.
- `.json`: CharGenMenu export

## Pack layout

Install packs beneath:

```text
Data/SFSE/Plugins/OSFIdentity/Packs/
```

A complete pack looks like this:

```text
Data/SFSE/Plugins/OSFIdentity/Packs/
  Cool_Appearance_Pack/              # pack name
    Starfield.esm/                  # plugin that owns the target NPC
      00005983.npc                  # target's plugin-local FormID
    ExampleCompanion.esm/
      0000082A.json
```

All pack folders and preset files must be installed as loose files. OSF Identity does not discover packs from BA2 archives.

## Creating a pack

> **Tip:** Use the [OSF Identity Pack Maker](https://ozooma10.github.io/OSF-Identity/) (or the offline `OSF-Identity-Pack-Maker.html` from the optional Pack Maker release archive / [tools/pack-maker](../tools/pack-maker/OSF-Identity-Pack-Maker.html)) to batch-build, preflight-audit (`.esm` dependencies, extra face sliders & custom loose face textures), round-trip edit existing pack ZIPs, generate Nexus BBCode, or inspect `OSF Identity.log`. On Windows, `osf-pack-maker.ps1` (included in the Pack Maker archive and at [tools/pack-maker/osf-pack-maker.ps1](../tools/pack-maker/osf-pack-maker.ps1)) also finds exported CharGenMenu presets, audits installed MO2 packs for alphabetical conflicts, installs pack ZIPs, and unpacks Nexus `.7z`/`.rar` downloads.

To assemble a pack manually:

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
- Each pack may contain only one preset for a target. `5983.npc` and `00005983.json` identify the same local FormID and therefore conflict.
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
preset as **Needs extra face sliders** and adds the requirement to the pack's
README and Nexus text. Name the exact mod you used on your page. To avoid the
requirement, remake the look and export it without the slider mod installed.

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
