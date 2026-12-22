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

Pack Maker turns CharGenMenu (`.json`) and Creation Kit (`.npc`) presets into a pack. It's a Windows app that works with Mod Organizer 2 and Vortex and reads the presets in your mod list.

There is also a [web version](https://ozooma10.github.io/OSF-Identity/) if you prefer working in a browser without connecting to a mod manager.

### 1. Install Pack Maker

**Mod Organizer 2:**

1. Install the Pack Maker ZIP as a mod in MO2 and enable it.
2. In MO2's right pane, open the **Data** tab and expand `Tools` → `OSF Identity Pack Maker`.
3. Right-click `OSF Identity Pack Maker.exe` and choose **Add as executable**.
4. Click **OK**. Pack Maker is now in the same dropdown as SFSE.

**Vortex:**

1. Install the Pack Maker ZIP in Vortex and click **Deploy Mods**.
2. Run `Tools\OSF Identity Pack Maker\OSF Identity Pack Maker.exe` from your Starfield folder, or add it as a tool on Vortex's **Dashboard**.

### 2. Make the pack

1. Save your looks as presets in CharGenMenu.
2. Start Pack Maker. Click **New pack**, then **Add looks**.
3. Check who each preset is for. Pack Maker guesses from the preset's name.
4. Click **Save to MO2** (or **Save to Starfield** in Vortex).
5. In MO2, the first time, close Pack Maker, press **F5**, and tick the new mod. In Vortex, the pack is saved directly to Starfield's `Data` folder and is ready on next launch.

To share the pack, click **Release**. It makes a ZIP for Nexus and a description that lists the mods players need.

Before sharing a pack, get permission from the preset's author. The [Author Guide](docs/AUTHOR_GUIDE.md) covers sharing, the web version and building a pack by hand.

## In-game manager

Open the manager from the OSF Settings Home screen, its settings page or a hotkey you choose. In the manager you can:

- Preview an NPC in 3D and switch between the looks you have installed, or go back to their original look.
- Turn packs on or off and choose which pack wins.
- See which NPCs need attention and why their preset didn't load.

If a pinned preset fails, **Technical details** shows the failed pack and file separately from the active fallback. Click **Next** or press Right to see more rows. **First** returns to the first page.

Nearby NPCs update when you close the manager. Your choices are saved in `Documents/My Games/Starfield/SFSE/OSFIdentity/manager.json`, and live NPC edits saved from CharUI Studio live under `Documents/My Games/Starfield/SFSE/OSFIdentity/Studio/`. Without OSF Settings, packs and Studio edits still work, but you can't open the manager.

## How it behaves

- A preset replaces the NPC's whole face and body. You can't combine parts of two presets on one NPC.
- Many generic NPCs share a base record. A preset on that record changes all of them.
- Choose a look for one NPC in **People**, or set priority in **Packs**. Identity tries an enabled NPC pin first, then CharUI Studio edits (unless reordered), then your pack order, then unlisted folders alphabetically.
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
