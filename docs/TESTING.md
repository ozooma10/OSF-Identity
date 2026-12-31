# Runtime verification

`tools/verify.ps1` builds the debug framework and private test DLLs and redirects installation into
`build/verify-mods`. It runs the offline tests including a simulated harness
with temporary saves, synthetic logs and a mock observer. The native portrait
tests advance a synthetic clock through loading, apparel and one-shot hair
recovery. They exercise framing, invalid transforms and name matching with
the pinned CommonLibSF types. The separate
`OSFIdentityObserver.dll` reads appearances and engine events. The optional
`OSFIdentityMenuLoad.dll` can request one fixed alternate fixture at the main
menu. Neither has an install rule. The framework DLL is the only plugin in the release archive.

Run both offline menu checks with the local Flex, JDK, Ruffle and game fonts.
The preview opens twelve technical rows, checks the visible error, pages to
the runtime state with Right and returns to the first page. Add `--capture`
to save the rendered frames in `build/preview`.

```powershell
python -B tools/preview-manager-menu.py
python -B tools/preview-manager-menu.py --large
```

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

### Live manager switching

Run the two-companion fixture separately on an English client. The private
`OSFPortraitProbe.dll` drives the actual manager on the native queue. It has no install rule.

```powershell
& $submit -Action script -ScriptPath (Resolve-Path '.\tools\test-runtime.ps1').Path -ScriptArgs @('-ManagerSwitch') -TimeoutSeconds 1800
```

To verify packaged movies, add `-ReleasePackage` with an absolute path to a
local ZIP matching the releasedbg DLL and both SWFs. The probe and observer
still come from the verified debug build. `-ManagerMovie Normal` or
`-ManagerMovie Large` puts that movie under both names in the temporary mod.
Omit this option to use the game's font setting.

The probe selects Andreja by name on each open because either NPC can appear
first. It checks her original look, undo, both directions across close and
reopen, Sarah's unchanged record, orbit, zoom and resumed gameplay.
Sarah falls back from a malformed file in 00Problems to the companion pack.
The scanner must skip her broken file in zzUnread. Andreja's duplicate files
in 00Problems include a missing reference. The Packs banner must report just
one failed look. Sarah also has higher priority presets with a missing group,
conflicting decimal IDs and invalid hair and eye colors. The log must identify both
bad palettes and ignore the color of her absent beard. The probe checks her
fallback appearance.

The Packs test places 20 packs in the 17-row window. After one wheel notch,
the highlight, preview and Accept must agree on 02Alias and Sarah. Show people
filters to Sarah. Switching tabs must clear the filter so Back can close the
menu. At the top of the list, Move up must fail. A direct Move down must clear
that error without hiding a persistent warning. Back must select 00Problems
in its new position, then follow it again after Reset pack order.

The runner captures six portrait frames and the Packs tab before and after scrolling.
Review those frames and all steps in portrait.log alongside the confirmed writes in
OSF Identity.log. A ready portrait alone cannot establish which look was
applied. The runner isolates both `manager.json` and `SFSE/OSFIdentity/Studio` and restores their prior state after exit.

Run one preferences case per launch. For example, pass
`-ScriptArgs @('-ManagerSwitch','-ManagerConfigCase','Partial')`.
`Diagnostics` pins Sarah to 03Palette. Run it once per font size. The probe
reads the visible labels in the movie, checks both missing colors, pages to
the end with Right, then returns. It also disables all six packs containing
NPC fixtures and verifies Sarah has her original look and no warning.
Re-enabling them must restore both previewed NPCs exactly once on close.

The default `Missing` and `Healthy` cases read the saved choices after both
commits. `Healthy` also checks that an uninstalled pack keeps its pin.
`Truncated`, `Future`, `Locked`, `Partial` and `Conflict` require a specific
session-only warning and unchanged file hashes through both edits and reopen.
`Locked` releases the startup lock before the first edit. `Partial` also
requires the valid pack order to decide Sarah's fallback. `Limit` starts
with a valid 4 MiB file. The save error must be visible on the first idle
preview, before another command, and after reopening. The file stays intact.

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

## Recovery and same-process loads

### Sophia Grace across cells

Use a private copy of the seven-layer messy-updo `00147958.npc` fixture
(SHA-256 `56C5C3017D1837CD184D4AB2C2C37D69323A4C4A40533998703785B47FFCE5AC`).
From the repository root after `tools/verify.ps1`, run the local background check.

```powershell
$preset = (Resolve-Path "$HOME\Downloads\00147958.npc").Path
& '..\OSF Test Harness\Submit-GameRun.ps1' -Script 'OSF Identity\tools\test-runtime.ps1' `
    -ScriptArgs '-SkipBuild','-SophiaPreset',$preset -Purpose 'Check Sophia across Akila and Neon saves' -Wait
```

Add `-ReleasePackage` and the absolute ZIP path to the script arguments to
test a release. The runner saves in Akila before visiting Madame Sauvage's
Place, saves beside the placed Sophia, reloads that save, loads Akila, then
loads Neon again. It finishes with a round trip by cell travel. Compare the
base even in Akila and the attached hair and brows in Neon. Replay with
`python tools/runtime/compare.py <run>/appearances --sophia`. The PNGs are
for visual review. Keep the input preset and run artifacts private.

### Lifecycle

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

## Release and save types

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
$zip = (Resolve-Path '.\dist\OSF-Identity-1.1.1.zip').Path
& $submit -CheckStatus
& $submit -Action script -ScriptPath (Resolve-Path '.\tools\test-runtime.ps1').Path `
    -ScriptArgs @('-ReleasePackage',$zip,'-AllSaveTypes','-SkipBuild') -TimeoutSeconds 1800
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

## Compact plugins and a custom race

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

## No-Identity control

To isolate save and reload effects, submit the same watcher command with
`-ScriptArgs @('-ControlForRun','<run-id>','-SkipBuild')`. This uses the
original run's verified `identitybaseline.sfs` and observer, repeats the
two JSON-target spawns and saves and reloads with Identity absent throughout.
Both control snapshots are compared with the original baseline. Rescore
the control from its own artifact directory with
`python .\runtime\compare.py .\appearances --control`.

## Testing a real pack

`-PackPortraits` runs up to 16 CharGenMenu presets for `Starfield.esm` NPCs
along with the mods they need. Put them in a private folder:

```text
MyPack/
  presets/00005983.json    # one file per NPC, named by FormID
  data/                    # plugins, archives and loose meshes or textures
```

```powershell
& $submit -Action script -ScriptPath (Resolve-Path '.\tools\test-runtime.ps1').Path `
    -ScriptArgs @('-PackPortraits',$folder,'-ReleasePackage',$zip,'-SkipBuild') -TimeoutSeconds 1200
```

The dependencies load in both sessions. The first has no Identity, and the
second adds Identity and the presets. Every preset must win, and each live
face must match its file, including sliders added by other mods. Compare
the `baseline-*.png` and `active-*.png` pairs by eye. To rescore from the run
folder, use `python .\runtime\portraits.py .`. Keep other authors' presets and
captures local.
