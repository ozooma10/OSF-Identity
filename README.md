![OSF Identity](packaging/branding/osf-identity-header.png)

# OSF Identity

[![CI](https://github.com/ozooma10/OSF-Identity/actions/workflows/ci.yml/badge.svg)](https://github.com/ozooma10/OSF-Identity/actions/workflows/ci.yml)

OSF Identity is an SFSE plugin that applies CharGenMenu and Creation Kit appearance presets to Starfield NPCs. It works on companions, crew, shopkeepers and NPCs added by other mods, and it doesn't need a patch plugin or console commands.

The mod doesn't include any presets. You'll need to install an appearance pack or make one yourself.

## Install

You need:

- Starfield on Steam, version 1.16.244.0
- [SFSE](https://sfse.silverlock.org/)
- [Address Library for SFSE Plugins](https://www.nexusmods.com/starfield/mods/3256)

1. Install OSF Identity with Mod Organizer 2 or Vortex.
2. Install an appearance pack the same way, as a separate mod.
3. Start Starfield through SFSE.

Packs are only read at startup, so fully restart the game after adding, changing or removing one.

## Make a pack

Pack Maker is an HTML tool that turns presets into an installable pack. It runs locally in your browser and lets you pick NPCs by name instead of looking up FormIDs.

1. Export a look from CharGenMenu (`.json`) or the Creation Kit (`.npc`), or download a preset.
2. Open [`OSF-Identity-Pack-Maker.html`](tools/pack-maker/OSF-Identity-Pack-Maker.html) from your copy of this repository (or use the [hosted copy](https://ozooma10.github.io/OSF-Identity/)).
3. Drop in the preset, choose the NPC and download the pack.
4. Install the ZIP with your mod manager.

Pack Maker can also inspect and fix common preset errors (including stripping unused extra face sliders), add a per-NPC FOMOD installer to multi-NPC packs, mix and resolve conflicts between multiple packs, generate Nexus requirements BBCode, and inspect `OSF Identity.log`.

If you use Mod Organizer 2, you can either copy [`osf_identity_pack_maker.py`](tools/pack-maker/mo2-plugin/osf_identity_pack_maker.py) into `MO2\plugins\` for a **Tools → OSF Identity Pack Maker** menu entry (keeps MO2 unlocked and saves packs straight as enabled MO2 mods), or add [`OSF-Identity-Pack-Maker.cmd`](tools/pack-maker/OSF-Identity-Pack-Maker.cmd) as an MO2 executable. Either way, Pack Maker checks required plugins, loose face textures and active pack conflicts directly against your active profile and lets you browse exported CharGenMenu presets and installed packs.

The preset must match the NPC's race and sex. If it uses hair, face sliders or other parts from a mod, that mod has to be installed too. Get permission from the preset's author before sharing a pack that copies their files—or enable **Distribution Pack** in Pack Maker to ship `.ref` pointers to `Data/SFSE/Plugins/Chargen/Presets/` so players install the original preset mod and updates carry forward automatically.

You can also build a pack by hand. It's a folder laid out like this:

```text
Data/SFSE/Plugins/OSFIdentity/Packs/
  YourName_Sarah/        # your pack
    Starfield.esm/       # plugin the NPC comes from
      00005983.json      # the NPC's FormID in that plugin
```

See the [Author Guide](docs/AUTHOR_GUIDE.md) for the full format.

## How it behaves

- Only appearance changes. Names, voices, dialogue, quests, gear and affinity are left alone.
- A preset replaces the NPC's whole face and body. You can't combine parts of two presets on one NPC.
- Many generic NPCs share a base record. A preset on that record changes all of them.
- If two packs change the same NPC, the one whose folder name comes first alphabetically wins. Mod manager order has no effect.
- If a preset needs a mod you don't have, Identity skips it and tries the next pack. If no pack works, the NPC keeps their original look.
- To remove a look, delete its preset file or disable the pack, then restart.
- Identity keeps its temporary face setting out of your saves. Generic NPCs that the game creates on the fly are the exception, because Starfield can save them in full.

If something isn't working, see [Troubleshooting](docs/TROUBLESHOOTING.md).

## Development

```powershell
git clone --recursive https://github.com/ozooma10/OSF-Identity.git
pwsh -NoProfile -File .\tools\verify.ps1
pwsh -NoProfile -File .\tools\build-release.ps1
```

- [Architecture](docs/ARCHITECTURE.md): how Identity applies a look at runtime
- [Runtime verification](docs/TESTING.md): offline tests and live game runs
- [Benchmarking](docs/PROFILING.md): performance measurements and traces

## License

[GPL-3.0](LICENSE). Built with [CommonLibSF](https://github.com/Starfield-Reverse-Engineering/CommonLibSF) and [SFSE](https://sfse.silverlock.org/).
