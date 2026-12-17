# Pack Maker

A Windows app for making OSF Identity packs. You run it from Mod Organizer 2, and it works with the mods and presets in your active profile.

`tools/build-release.ps1` builds it into `OSF-Identity-<version>-Pack-Maker.zip`, with [README.txt](README.txt) as the instructions for users. It's separate from the web Pack Maker in [tools/pack-maker](../pack-maker), which Vortex users need because this app only works with MO2.

## Build

You need the .NET SDK. From this folder:

```powershell
dotnet build PackMaker.csproj -c Release
```

The result is one file, `build\pack-maker-app\bin\Release\net48\OSF Identity Pack Maker.exe`, in the repository folder. It runs on the .NET Framework 4.8 that comes with Windows.

If `XSE_SF_MODS_PATH` is set (for example `C:\Modding\Starfield\MO2\mods`), building `PackMaker.csproj` also updates the `OSF Identity Pack Maker` MO2 mod at `%XSE_SF_MODS_PATH%\OSF Identity Pack Maker\Tools\OSF Identity Pack Maker\`. Pass `-p:DeployToMo2=false` to skip deploying.

## Add it to MO2

1. Enable the **OSF Identity Pack Maker** mod in MO2 (press **F5** the first time after building).
2. In MO2's right pane, open the **Data** tab and expand `Tools` → `OSF Identity Pack Maker`.
3. Right-click `OSF Identity Pack Maker.exe` and choose **Add as executable**.
4. Click **OK**, choose it in the list, and click **Run**.

## Make a pack

1. Save your looks as presets in CharGenMenu.
2. Click **New pack**, then **Add looks**. Pack Maker guesses who each preset is for from its name. Change any it got wrong.
3. Click **Save to MO2**. The pack becomes its own mod.
4. The first time, close Pack Maker, press **F5** in MO2, and tick the new mod.
5. Restart Starfield to see the looks.

**Release** makes a ZIP for Nexus, with an installer that lets players choose who to change, and a description that lists the mods they need. It's saved in `Documents\Identity Packs`. Presets from other mods can stay out of the ZIP, and players then install the original mod too.

## For developers

- `Core` has the logic and no UI. `Core/Preset.cs` follows the rules in [src/Config/Preset.cpp](../../src/Config/Preset.cpp), so change both together.
- The list of NPCs, face textures and sliders is [tools/pack-maker/catalog.json](../pack-maker/catalog.json), shared with the web version.
- Each saved pack has a `pack-maker.json` with the version and where each preset came from. Identity ignores it, and it isn't in the release ZIP.
- `--mo2 <folder>` opens an MO2 instance without starting from MO2. Use a copy for testing, because saving writes to its `mods` folder.

Run the tests:

```powershell
dotnet run --project tests -c Release
```
