# Star Wars appearance test pack

Install `starwars-test` under `SFSE/Plugins/OSFIdentity/Packs/` and restart Starfield through SFSE. These are appearance changes only. The game keeps each NPC's name and dialogue.

| Starfield.esm base | NPC | Requested appearance |
| --- | --- | --- |
| `000124A4` | Ambassador Radcliff | Vel Sartha |
| `000124B8` | Jacob Coe | Garm Bel Iblis |
| `000124AD` | Admiral Logan | Ardus Kaine |
| `0029A8EB` | Daniel Blake | Davits Draven |

The original Garm export requires three custom head parts. The automated scenario expects Identity to skip this preset when they are absent. Keep the original fixture intact.

For a base-game test, change only these zero-based `UniqueHeadPartsA` slots in a **packaged copy** of `000124B8.npc`. Install only one version at a time.

| Slot | Original | Base game |
| --- | --- | --- |
| 3 | `Human_Male_Hair_Ronin_Long` | `Human_Male_Hair_Ponytail_HairMesh` |
| 4 | `Human_Male_Beard_Mustache_Braided` | `Human_Male_Beard_PaintersMoustache` |
| 11 | `Human_Male_Hair_Ronin_Hair` | `""` |

## In-game portraits

The background runner expects the vanilla-hair version in the MO2 mod
`OSF Identity - Star Wars Test`. It checks the four deployed presets, copies
them into a disposable profile for the active phase, and compares two fresh
sessions from the same save. A private observer identifies spawned actors
by base or leveled template in both sessions. Identity is absent for the
baseline. No desktop input is needed.

With a requested game test, closed game and MO2, running desktop watcher,
and current verified debug build, run this from the repository root.

```powershell
& '..\OSF Test Harness\Submit-StarfieldTest.ps1' -Action script `
    -ScriptPath (Resolve-Path '.\tools\test-runtime.ps1').Path `
    -ScriptArgs @('-StarWarsPortraits','-SkipBuild') -TimeoutSeconds 300
```

For the packaged DLL, include `'-ReleasePackage',(Resolve-Path '.\dist\OSF-Identity-1.0.0.zip').Path`
in the script arguments. Debug checks the actor-specific material dispatch log.
Release uses external observation of the newly spawned actor and verifies the
loaded DLL against the archive.

Add `'-LodgePortraits'` alongside `'-StarWarsPortraits'` for the normal
presets under the Lodge stairwell lighting. Both sessions travel to
`CityNewAtlantisLodgeInt` and verify cell `0006BB29` before capture.
The paired replay checks that the camera locations match. The skin
controls use the original test room and cannot be combined with this option.

Inspect the front and angled PNGs in `tmp/runtime-tests/<run-id>/`.
Idle poses may differ. The two `appearances/*-portraits.json` files associate
each capture with the loaded actor's reference, template and face values.
Replay the comparison from the run folder with `python runtime/portraits.py .`.
It checks the skin index, layer names and packed strengths, presence of
texture paths, supplied shape values, hair and eye color. These observations
alone cannot establish which textures were visible on screen.

For a separate control run, add one pair of arguments to the script arguments.

- `'-DavitsSkinControl','Blake'` swaps Davits's Dermaesthetic layer for Daniel
  Blake's observed `European_Male_Md2_Sk3` at 50/128.
- `'-DavitsSkinControl','Tint'` sets the heavy stubble and lip layers to cyan
  at 128/128. The runner checks both front screenshots after closing the game.
  For this fixed scene it requires at least 0.5% of lower-face samples to have
  green and blue each more than 12 levels above red. See `tintPixels` in
  `result.json`. Confirm the framing visually if the camera or lighting changes.

Both controls run only the active session, change only the private staged copy
and record a second front capture. Compare against the normal active session
with matching build, pose, cell and camera. The other three presets are unchanged.
