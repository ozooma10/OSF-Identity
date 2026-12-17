![OSF Identity](packaging/branding/osf-identity-header.png)

# OSF Identity

OSF Identity applies CharGenMenu and Creation Kit appearance presets to Starfield NPCs. It works on companions, crew, shopkeepers and NPCs added by other mods, and it doesn't need a patch plugin or console commands.

## Install

You need:

- [SFSE](https://sfse.silverlock.org/)
- [Address Library for SFSE Plugins](https://www.nexusmods.com/starfield/mods/3256)
- Optional: [OSF Settings](https://www.nexusmods.com/starfield/mods/18326) 1.3.1 or newer, to open the in-game manager

1. Install OSF Identity with Mod Organizer 2 or Vortex.
2. Install an appearance pack the same way, as a separate mod.
3. Start Starfield through SFSE.

Packs are only read at startup, so fully restart the game after adding, changing or removing one.

## How packs work

A pack is a folder of presets, with one file for each NPC. The path tells Identity which NPC each preset is for:

```text
Data/SFSE/Plugins/OSF/Identity/Packs/
  YourName_Companions/     pack name
    Starfield.esm/         plugin the NPC comes from
      00005983.json        Sarah Morgan's FormID in that plugin
```

When the game starts, Identity reads every installed pack and applies each preset to its NPC. A preset file can be:

- `.json`: a CharGenMenu export
- `.npc`: a Creation Kit or CharGenMenu export
- `.ref`: a text file that points to a preset in `Data/SFSE/Plugins/Chargen/Presets/`, so a pack can use another mod's preset without copying it

Pack Maker creates these folders and file names for you. See the [Author Guide](docs/AUTHOR_GUIDE.md) for the full format.

## Make a pack

Pack Maker turns a CharGenMenu (`.json`) or Creation Kit (`.npc`) preset into a pack you can install.

### 1. Add Pack Maker to your mod manager

Extract the Pack Maker ZIP to a folder outside the game. Don't install it as a mod. Then follow the steps for your mod manager.

#### Add Pack Maker to MO2 (recommended)

1. Open the launch dropdown where you pick SFSE and choose **Edit**.
2. Choose **Add from file**, select `OSF-Identity-Pack-Maker.cmd` and click **OK**.

Pack Maker is now in the same dropdown as SFSE.

#### Add Pack Maker to Vortex

1. On the Dashboard or Tools page, add a new tool.
2. Set **Target** to `OSF-Identity-Pack-Maker.cmd` and **Command Line** to `-Serve`.
3. Turn on **Run in shell** and save.

Pack Maker is now in your Vortex tools. Deploy your mods before you run it. If it can't find your game, see the [Vortex notes](docs/AUTHOR_GUIDE.md#running-pack-maker-from-vortex).

### 2. Make the pack

1. Run Pack Maker from MO2 or Vortex. It opens in your browser.
2. Drop in a preset and choose the NPC. The preset must match the NPC's race and sex.
3. Download the pack, then click **Finish & Unlock MO2** (or **Finish** in Vortex).
4. Install the ZIP like any other mod.

You can also use the [web version](https://ozooma10.github.io/OSF-Identity/) without adding anything to your mod manager.

Before sharing a pack, get permission from the preset's author. The [Author Guide](docs/AUTHOR_GUIDE.md) covers sharing, Pack Maker's other features and building a pack by hand.

## In-game manager

Open the manager from the OSF Settings Home screen, its settings page or a hotkey you choose. In the manager you can:

- Preview an NPC in 3D and switch between the looks you have installed, or go back to their original look.
- Turn packs on or off and choose which pack wins.
- See which NPCs need attention and why their preset didn't load.

Nearby NPCs update when you close the manager. Your choices are saved in `Documents/My Games/Starfield/SFSE/OSFIdentity/manager.json`. Without OSF Settings, packs still work, but you can't open the manager.

## How it behaves

- Only appearance changes. Names, voices, dialogue, quests, gear and affinity are left alone.
- A preset replaces the NPC's whole face and body. You can't combine parts of two presets on one NPC.
- Many generic NPCs share a base record. A preset on that record changes all of them.
- If two packs change the same NPC, the one whose folder name comes first alphabetically wins. You can change the order, or pick a pack for one NPC, in the in-game manager.
- If a preset needs a mod you don't have, Identity skips it and tries the next pack. If no pack works, the NPC keeps their original look and shows up under **Needs attention**.
- To remove a look, choose **Original look** in the in-game manager. You can also disable the pack in your mod manager and restart.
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
