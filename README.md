# OSF Identity

[![CI](https://github.com/ozooma10/OSF-Identity/actions/workflows/ci.yml/badge.svg)](https://github.com/ozooma10/OSF-Identity/actions/workflows/ci.yml)

OSF Identity applies drop-in appearance packs to Starfield NPCs at runtime without editing their plugins.

Fully restart Starfield when changing packs. During a save, Identity restores each affected NPC's original generated-face flag, then reapplies its live setting when the save returns. This protects new saves. It does not repair flags already stored by older builds.

## Requirements

- Starfield Steam Edition 1.16.244.0 with SFSE
- Address Library for SFSE

## Install

Install the release zip with MO2/Vortex.

Then install appearance packs as separate mods:
```text
Data/SFSE/Plugins/OSFIdentity/Packs/   # shared root (packs must be in this folder to be found)
  Sarah_Reimagined/                 # arbitrary folder name; this is the pack ID
    Starfield.esm/                  # plugin that owns the target NPC
      00005983.npc                  # plugin-local FormID
```

Preset files may be Creation Kit/CK-compatible `.npc` exports or CharGenMenu Version 2 `.json` exports.

Removing a pack promotes the next valid one, or restores the original appearance.

- [Troubleshooting](docs/TROUBLESHOOTING.md) if something is not working
- [Architecture](docs/ARCHITECTURE.md) for the runtime design


## How packs are chosen

Every target is identified by its owning plugin plus plugin-local FormID;
packs discover presets from `<OwningPlugin>/<localFormId>.npc` or `<OwningPlugin>/<localFormId>.json`.

Runtime/load-order FormIDs and EditorID targets are not accepted.

When several valid packs resolve to the same NPC base, the alphabetically earliest pack folder name wins.

Mod-manager load order is irrelevant.

A candidate with a missing plugin or asset is skipped and the next valid pack wins instead.

See the [Author Guide](docs/AUTHOR_GUIDE.md) for the pack format.

Example packs live in `fixtures/osf-identity/Packs`.

## Build

```powershell
git clone --recursive <repository-url>   # pulls commonlibsf submodule
pwsh -NoProfile -File .\tools\verify.ps1
pwsh -NoProfile -File .\tools\build-release.ps1
```

## Performance

Run `pwsh -NoProfile -File .\tools\bench.ps1 -Quick` for a game-free check.
The [benchmark guide](docs/PROFILING.md) covers full before/after measurements,
interactive reports and private gameplay traces. The profiling DLL has no install rule.

## Runtime verification

`tools/verify.ps1` builds the debug framework and private test DLLs and redirects installation into
`build/verify-mods`. It runs the offline tests including a simulated harness
with temporary saves, synthetic logs and a mock observer. The separate
`OSFIdentityObserver.dll` reads appearances and engine events. The optional
`OSFIdentityMenuLoad.dll` can request one fixed alternate fixture at the main
menu. Neither has an install rule. The framework DLL is the only plugin in the release archive.

The live test targets Steam 1.16.244.0. It needs the sibling OSF Test Harness,
its built plugin and capture helper, the pinned fixture, Auto Load and a
running desktop watcher. Leave Starfield and MO2 closed. This background
scenario uses disposable saves and game console commands without desktop input.
For an explicitly requested live run, submit from the project root with PowerShell 7.

```powershell
$submit = '..\OSF Test Harness\Submit-StarfieldTest.ps1'
& $submit -CheckStatus
& $submit -Action script -ScriptPath (Resolve-Path '.\tools\test-runtime.ps1').Path -TimeoutSeconds 1800
```

| Fresh session | Save loaded | Expected observation |
| --- | --- | --- |
| Baseline | Pinned seed | Framework absent. Summon the companions and mark one generated clone at scale 1.25. Save this setup. |
| Active | Baseline save | Winning presets apply. Save with packs active, verify all six live appearances are unchanged, then check a second clone shares the generated textures. |
| Fallback | Active save | Only Sarah's second pack remains. She must match the fallback preset and all other targets must match baseline. |
| Removed | Same active save | Framework loaded without packs. Every target must match baseline. |
| Uninstalled | Same active save | Framework absent. Every target must match baseline. |

The observer reads the loaded Sarah, Andreja and marked clone, plus the leveled
template and two JSON target bases. It requires a unique generated clone of
the expected template in the saved cell, even when the game remaps its IDs.
Two consecutive samples must agree. The scorer checks preset-specific fields
on application and compares all captured appearance fields exactly on removal.
These include ordered headparts, body and face morphs, colors, face layers,
face source and the generated-face flag. A full run also requires
`appearances/after-save.json` to match the active snapshot in the same process.
Inspect the screenshots separately for rendering defects. An engine field
comparison cannot establish pixel quality.

The runner writes `tmp/runtime-tests/<run-id>/report.md`, `result.json`,
`comparison.json`, per-session logs, screenshots, fixture copies and
`appearances/*.json`. The runner returns 0 on success, 1 on failed assertions
and 2 for incomplete evidence, blocked setup or failed cleanup.
`-SkipBuild` checks hashes from the last completed verification.
`-SkipRevertCheck` runs baseline and application only and reports the other
phases as skipped. To rescore without launching the game, run the following
from an artifact directory, adding `--apply-only` for that shorter run.

```powershell
python .\runtime\compare.py .\appearances
```

### Recovery and same-process loads

Add `-Lifecycle` to a full debug or release run. The active session attempts
an empty-slot quickload, checks all live fields, saves one marked clone, then
saves a second clone at scale 1.35. It quickloads the single clone, loads the
pair by name, quickloads the single again, and returns to the main menu.
The observer counts engine events and captures the actual actors after each
load. Replay the same `compare.py` command to score these extra snapshots.

For a second character in that process, pass `-AlternateSave` with an absolute
path to a compatible, unmodded SFS and `-AlternateHash` with its SHA-256.
Use the original game-generated filename and a different character name.
The runner copies it into the disposable save directory after reaching the
menu. The driver requests only `identityalternate` via the engine's named
load path. A new private autosave must match the encoded character name
from the pinned source and differ from the first character's quicksave.
Starfield can reset the numeric ID to zero after a named load. The runner
also checks a freshly summoned clone. Without these options the scenario
ends at the menu.

For fault testing, build the private variant and submit its exact hash.
The build restores normal debug configuration after verification.

```powershell
pwsh -NoProfile -File .\tools\verify.ps1 -Recovery
$digest = (Get-Content .\build\verified-debug.json -Raw | ConvertFrom-Json).recovery
& $submit -Action script -ScriptPath (Resolve-Path '.\tools\test-runtime.ps1').Path `
    -ScriptArgs @('-Lifecycle','-RecoveryHash',$digest,'-SkipBuild') -TimeoutSeconds 1800
```

The debug variant delays clone publication across a cell change, rejects one
application transiently, holds a second template through the real timeout
and leaves a third composition pending at menu reset. The runner checks
the returning actor, the unrelated queued assignment and the reset.
`-RecoveryHash` is incompatible with `-ReleasePackage`.

### Release and save types

Pass `-ReleasePackage` with an absolute path to the framework ZIP. The runner
extracts its DLL privately and checks the SHA-256 against
`build/windows/x64/releasedbg/OSF Identity.dll` and every loaded copy.
The observer is still verified against `build/verified-debug.json`.
The release test checks the live generated-face flags and compares the second
clone's appearance with the first. Per-actor change flags and compositor call
counts require the debug run because the release omits those log messages.

For an explicitly requested full test with an existing release and the
previously verified observer, use the watcher from the project root.

```powershell
$submit = '..\OSF Test Harness\Submit-StarfieldTest.ps1'
$zip = (Resolve-Path '.\dist\OSF-Identity-1.0.0.zip').Path
& $submit -CheckStatus
& $submit -Action script -ScriptPath (Resolve-Path '.\tools\test-runtime.ps1').Path `
    -ScriptArgs @('-ReleasePackage',$zip,'-AllSaveTypes','-SarahPreset','Stella','-SkipBuild') -TimeoutSeconds 1800
```

`-AllSaveTypes` makes a named save, issues `qsave` and calls
`Game.RequestAutoSave()` in the same active session. Each write must leave
the live snapshot unchanged. The runner archives the three different save
files and reloads each separately with fallback, no packs and Identity absent.
This takes 11 fresh processes and scores 60 target comparisons, including the
six shared active checks. Use `python .\runtime\compare.py .\appearances --all-saves`
in the run folder to require all three sets of evidence on replay.

For a fourth slot add `-Lifecycle` and `-ExitSave` to the release command.
The runner quickloads the marked clone before issuing `savequit`. It archives
the exit save, verifies the menu reset and adds three fresh reloads. Use
`--all-saves --exit-save` on replay to require all 78 comparisons.

### Compact plugins and a custom race

Run this separately with the same watcher and verified release. Set
`$master` to the absolute path of the installed `Data\Starfield.esm`.

```powershell
& $submit -Action script -ScriptPath (Resolve-Path '.\tools\test-runtime.ps1').Path `
    -ScriptArgs @('-ReleasePackage',$zip,'-CompatibilityMaster',$master,'-SkipBuild') -TimeoutSeconds 600
```

The runner generates disposable medium and small masters from local records.
It compares a vanilla control, a medium NPC and a small NPC with a custom
race and head parts across two sessions. Checks include local IDs, race,
accessory removal, neutral body regions, loaded actor 3D, textures and
generated-face flags after spawning. The custom race uses named morphs
without HumanRace's numeric slider IDs. It sets HumanRace as the
[armor and animation parent](https://raw.githubusercontent.com/Mutagen-Modding/Mutagen/dev/Mutagen.Bethesda.Starfield/Records/Major%20Records/Race.xml).
Inspect `compatibility-baseline.png`
and `compatibility-active.png` alongside the scores. Keep these generated
masters local. To rescore from the run folder, use
`python .\runtime\compatibility.py --score .`.

### No-Identity control

To isolate save and reload effects, submit the same watcher command with
`-ScriptArgs @('-ControlForRun','<run-id>','-SkipBuild')`. This uses the
original run's verified `identitybaseline.sfs` and observer, repeats the
two JSON-target spawns and saves and reloads with Identity absent throughout.
Both control snapshots are compared with the original baseline. Rescore
the control from its own artifact directory with
`python .\runtime\compare.py .\appearances --control`.

### Optional Sarah tests with Stella and Hana

Keep the original [Stella](https://www.nexusmods.com/starfield/mods/12925)
and [Hana](https://www.nexusmods.com/starfield/mods/18164) ZIPs in the MO2
downloads directory with their Nexus IDs in the filenames. The tests read
only the two JSON members pinned by SHA-256 in `tools/runtime/nexus.py`.
Keep the resulting packs and captures local. The repository and release
contain no copies of these downloads.

Run both scenarios offline with the native parser and a simulated game.

```powershell
pwsh -NoProfile -File .\tools\verify.ps1 -NexusDownloads '..\MO2\downloads'
```

For a requested live run, add one of the following arguments to the watcher
submission above. Both scenarios use the original JSON files on Sarah.

| Watcher argument | Expected active result | Fallback after removing the winner |
| --- | --- | --- |
| `-ScriptArgs @('-SarahPreset','Stella')` | ELEGANT absent. Hana must be rejected for its missing plugin. Stella wins. | CK Sarah |
| `-ScriptArgs @('-SarahPreset','Hana')` | `IDG_Elegant_HairCollection.esm` loaded. Hana wins with hair `861`. | Stella |

To test Hana without installing ELEGANT, extract version 1.4.1 to a private
folder and add `'-HanaAssets',$folder` to the Hana arguments. Set `$folder`
to the absolute directory containing `IDG_Elegant_HairCollection.esm` and
`IDG_Elegant_HairCollection - Main.ba2`. The runner verifies both hashes,
stages only those two files and enables the plugin in the disposable profile
for all five sessions. Omit this option if the source profile already loads
ELEGANT. The Stella rejection test requires a profile without ELEGANT.

The observer records the hair plugin and local form ID. Replay checks the
source headparts, colors, weights, supplied morphs and sliders, and the
texture, color and intensity of each face layer. Keep the run's `packs/`
directory alongside `appearances/` for replay. With no option the original
smoke test runs without either download.
