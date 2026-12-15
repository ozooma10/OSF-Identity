# Benchmarking OSF Identity

Start with the offline suite. Use the separate gameplay trace when the question involves engine time, scheduling delays, visual correctness or saving. The ordinary DLL compiles out the probes.

## Repeatable before and after

Run from the project root with the usual Windows x64 MSVC, xmake, Git, Python 3 and PowerShell 7 setup. Avoid other builds during capture. Pick a logical processor available to this process or omit `-Core` consistently to leave scheduling to Windows.

```powershell
# Check the toolchain and fixtures
pwsh -NoProfile -File .\tools\bench.ps1 -Quick

# Measure once before editing the implementation
pwsh -NoProfile -File .\tools\bench.ps1 -Core 4 -SaveBaseline before-change

# Repeat after editing and fail on a regression
pwsh -NoProfile -File .\tools\bench.ps1 -Core 4 -Compare before-change -FailOnRegression
```

The runner builds only non-installing targets in `releasedbg`. It restores the existing debug or releasedbg mode and refuses configurations with fixtures or recovery injection enabled. No MO2, game, downloaded presets or desktop input are needed.

Each run prints its folder under `build/profiling/runs`. Open `index.html` locally. Select a scaling bar to see the four sizes, click column headings to sort and select a case to inspect its individual trials. `report.md` and `cases.csv` provide summaries. `result.json` includes the statistics, limits and comparison metadata. The manifest binds the raw samples to a build, machine, fixture corpus and executable. A dirty working tree is recorded, including a digest of the measured sources.

Saved baselines keep the manifest and raw data in `build/profiling/baselines`. Names cannot be overwritten. A comparison can also take a previous run directory. Comparison requires the same machine, architecture, processor affinity, OS, compiler, suite, benchmark source, dependency pin and fixture digest. Choose a fresh baseline when changing the protocol. The candidate may have different implementation sources or binary. To rescore a run without building, use its folder and either the saved name or its retained `baseline` directory.

```powershell
$run = 'build\profiling\runs\<timestamp>'
pwsh -NoProfile -File .\tools\bench.ps1 -Replay $run -Compare "$run\baseline" -FailOnRegression
```

Replay writes to `build/profiling/replay`. Missing or duplicate samples, inconsistent work counts, incomplete trials, unstable allocation counts and incompatible inputs block the result. Exit code 2 indicates a blocked run. Exit code 1 indicates a failed strict comparison. Without `-FailOnRegression`, flags are advisory. CI runs the quick workload and trace writer check on Windows and archives diagnostics without cross-machine timing gates.

## Reading the 50 workloads

| Family | Work measured |
| --- | --- |
| `startup` | Discover the three repository packs and, separately, read and parse 18 files with a warm filesystem cache. |
| `parse` and `reject` | Parse six CK and twelve CharGen inputs in memory. Exercise the rejection path using truncated copies. |
| `select` | Resolve unique targets or eight competing candidates per target. |
| `spawn` | Build a plan, observe generated actors and drain simulated successful work for one shared template or distinct templates. |
| `event` | Miss, already completed actor and a duplicate at the tail of a growing waiting list. |
| `queue` | One compositor wait, an empty pending-work check, or one dispatch and drop with only one actor waiting. |
| `recovery` and `reload` | Retry each actor once, refuse a load with outstanding work, or reset a world and drain rebinds and deferred actors. |
| `save` | Suspend and restore generated-face flags using in-memory exchanges. |

Scaled cases cover 8, 64, 256 and 1,024 entries. Queue and duplicate cases measure **one operation** at each size. A spawn burst includes setup, multiple scheduler steps and teardown. The runtime spreads this work over callbacks. There is no direct conversion to frame time. Engine responses in these cases are scripted. The live trace measures the actual calls separately.

Each full run starts three processes. Each calibrates batches toward 1 ms, warms up five times and executes 61 rounds in a seeded shuffled order. Quick uses one process, 0.2 ms, two warmups and 13 rounds. Each sample is elapsed time divided by its batch count. p95 is the nearest rank over batch averages. The summary uses the median of the trial medians and p95s, the mean across trials and the largest observed maximum. Global C++ allocation requests and requested bytes are counted during a separate pass. They exclude direct C allocations, OS memory, engine heaps and live memory retention.

Default review thresholds are a median increase over 20% and 0.5 µs, a p95 increase over 30% and 1 µs, or over 5% more allocation requests or bytes. The absolute timing floors limit alerts on very small probes. New allocations from zero are flagged. High variability indicates a median absolute deviation above 10% of a trial median, a spread above 20% between trial medians or above 30% between trial p95s. Check the baseline's variability too. These thresholds screen for changes. Repeat flagged cases under quiet conditions before attributing them to code.

Optional dashboard tests use Node with `playwright-core` and its local Chromium installed. Run `node tools/tests/benchmark_report.cjs "$run\index.html"` on a full comparison.

## Private gameplay profile

```powershell
pwsh -NoProfile -File .\tools\verify.ps1 -NexusDownloads '..\MO2\downloads'
pwsh -NoProfile -File .\tools\bench.ps1 -Quick -BuildProfile
```

This remains offline. `-BuildProfile` also builds `build/identity-profile/OSF Identity.dll`, tests the writer with nested spans and a second thread, and records the DLL hash and median cost of an empty scope in `profile-build.json`. That calibration includes timing and writing an entry in an isolated process. It cannot account for in-game cache pressure or contention. Keep this DLL private. The release packaging path uses a separate target.

Only when a live test is requested, follow the [runtime prerequisites](../README.md#runtime-verification) and submit through the desktop watcher. Verify the printed hash against `profile-build.json`. The following example uses the downloaded presets, makes a named save, quicksave and autosave, and runs all fallback, removal and uninstall checks across 11 sessions. Omit `-AllSaveTypes` for the five-session named-save run. Use `Smoke` for the bundled inputs without Nexus downloads.

```powershell
$submit = '..\OSF Test Harness\Submit-StarfieldTest.ps1'
$hash = (Get-FileHash -LiteralPath '.\build\identity-profile\OSF Identity.dll').Hash
& $submit -CheckStatus
& $submit -Action script -ScriptPath (Resolve-Path '.\tools\test-runtime.ps1').Path `
    -ScriptArgs @('-ProfileHash',$hash,'-SarahPreset','Stella','-AllSaveTypes','-SkipBuild') -TimeoutSeconds 1800
```

The runner verifies staged and loaded binaries and uses the independent appearance observer. Only the active process is timed. After the standard saves, Lodge clone and close-up, it adds eight more actors from the same template. All nine Lodge clones must be loaded, distinct and match the earlier appearance. This burst stays out of the reload saves. Profile runs exclude control, abbreviated, lifecycle, release package and recovery injection options.

The DLL publishes up to 131,072 fixed-size records to process-local shared memory. The harness copies a committed prefix into `profile.bin` while the owned process is alive. It validates the process, session, binary, fixture chain, staged files, required spans, queue tickets, texture publication, save windows, independent appearance replay and cleanup. Missing or overflowing evidence blocks scoring.

Read `performance.md` for ranked elapsed times, `performance.json` for data, and `trace.json` in a local trace viewer supporting Chrome trace events. Each span reports inclusive and self time. Self subtracts timed children on the same thread and includes uninstrumented work, lock waits and probe overhead. Queue wait, submission-to-publication time and observer latency have their own rows. They include scheduling delays. Texture latency is not GPU execution time. The burst subset is already included in totals. Never add overlapping totals or infer FPS from these timings.

To compare two complete private runs offline, point the scorer at their artifact directories under `tmp/runtime-tests`. Choose a new output directory to preserve the originals.

```powershell
python -B .\tools\runtime\performance.py $after --baseline $before --output .\build\profiling\live-comparison
```

Live deltas require matching machine, game version, seed save, preset, pack hashes, observer and save options. They are descriptive because the game controls actor order and scheduling. Repeat observations across several launches. Confirm any proposed optimization with the ordinary release package and the [release appearance test](../README.md#runtime-verification).

### Comparing scheduling changes

The face texture table matches configured base IDs even if actor arrival order changes. Composition starts at submission and ends when finalization returns. Publication ends when Identity enables the generated-face flag. The scorer requires a readiness poll and a later callback containing both the idle check and the flag write. Compare dispatch counts, elapsed times and the order of the initial jobs separately. Neither interval measures GPU time or time to the first visible frame.

Use **initial refresh** for the opening group of Sarah, Andreja and the leveled template. It measures from their earliest submission until each has refreshed once. **Handoff** measures the two gaps between publication and the following submission. The table also counts how often the earlier actor finishes refreshing during the next job. The scorer rejects overlapping texture jobs even if the second submission finishes logging after the first publication. It also rejects an initial refresh before that template publishes.

The dispatch table pairs each `queue.wait` with one `queue.run` by ticket and counts the leveled template refreshes inside those callbacks. A single callback can contain several steps. Compare the eight refreshes from first post through final callback, total wait, longest gap and longest callback. The gaps include actor arrival and engine scheduling. A longer callback may be doing more work. The console-to-observer interval also includes fixture setup and polling.

The pump skips work during a reservation. `queue.take` includes selection attempts within the drain as well as worker attempts. Use total time and call count together. For an existing capture, use the current scorer with `--output` to derive the same metrics without replacing its original report.

### Repeat a live baseline

For an authorized series, run the same private DLL through the watcher one trial at a time. Use the same preset and `-AllSaveTypes` every time. Wait for each run to complete cleanup. Keep all successful trials in the set regardless of actor arrival order. Record any blocked or failed attempts separately.

From the repository root, rescore the original captures offline. Supply at least two distinct full run folders and a new output directory. An optional `--reference` folder can use another DLL and stays outside the baseline statistics.

```powershell
python -B -m tools.profiling.live_baseline tmp/runtime-tests/<trial-1> tmp/runtime-tests/<trial-2> tmp/runtime-tests/<trial-3> `
    --reference tmp/runtime-tests/<earlier-run> --output build/profiling/<new-folder>
```

`baseline.md` reports trial medians and the observed range. `baseline.json` preserves the input hashes, per-template samples and individual poll offsets in microseconds. Each trial starts a fresh active process, with no discarded warm-up. The OS and game caches may remain warm. For small sets, compare ranges and submission order before attributing differences to a change.

Use `--baseline` in place of `--reference` to compare two independent sets. Each set must use one DLL. Both sets must use the same machine, runtime, harness, observer, inputs and save options. The scorer replays the raw captures and rejects repeated traces within or across sets.

```powershell
python -B -m tools.profiling.live_baseline tmp/runtime-tests/<after-1> tmp/runtime-tests/<after-2> tmp/runtime-tests/<after-3> `
    --baseline tmp/runtime-tests/<before-1> tmp/runtime-tests/<before-2> tmp/runtime-tests/<before-3> `
    --output build/profiling/<comparison-folder>
```

The load clock starts at entry to the completion that advances the world generation. It ignores duplicate notifications. The scorer separates time before posting, time waiting in the engine queue and time inside the callback before the first submission. An earlier post can simply spend longer in the queue.

Compare each opening template's first refresh from the same load clock. The last refresh measures when the whole group finishes. The mean gives each of the three actors equal weight. **Initial refresh** omits the wait before the first submission. Each row reports its own median, so the individual medians may not add up to the median total.

For ordinary profiling builds, a successful check leads directly to finalization in the same callback. A prior check in a separate callback therefore recorded a miss. Measure from submission return to the start of the last miss and the end of the successful check. A first-check hit gives only an upper bound. The engine can load resources during dispatch waits. Adding those waits to readiness would double-count time. The trace cannot identify the individual missing handle, GPU time or the first visible frame.

## Neon Core frame times

Run from the repository root. The default command tests the scorer offline. For an authorized live comparison use the [runtime prerequisites](../README.md#runtime-verification), a verified observer, the Stella and Hana downloads, and the [release ZIP](../README.md#release-and-save-types) matching the local releasedbg DLL.

```powershell
pwsh -NoProfile -File .\tools\bench-city.ps1
pwsh -NoProfile -File .\tools\bench-city.ps1 -Live -ReleasePackage .\dist\OSF-Identity-1.0.0.zip
```

Run the controller directly. It submits each fresh session to the desktop watcher and waits for cleanup. The default three pairs alternate Off/On, On/Off, Off/On. Add `-IncludeEmpty` to rotate through all three conditions, with three launches per condition by default. All use the same isolated seed, game harness, appearance observer and private frame observer. A timeout leaves the session outcome unknown. Check the watcher result and its log before retrying.

For a control with the runtime active, choose one of these series. Run each series separately.

```powershell
# Original male template, Off / Empty / Vanilla / On
pwsh -NoProfile -File .\tools\bench-city.ps1 -Live -IncludeVanilla -ReleasePackage .\dist\OSF-Identity-1.0.0.zip
# Female template with Stella, Empty / Vanilla / On
pwsh -NoProfile -File .\tools\bench-city.ps1 -Live -StellaCrowd -ReleasePackage .\dist\OSF-Identity-1.0.0.zip
```

| Condition | Release DLL | Presets staged in the test mod | Verification |
|---|---|---|---|
| Off | Absent | Yes, inert | No framework module, original crowd faces |
| Empty | Loaded | None | Zero assignments in the startup log, original crowd faces |
| Vanilla | Loaded | Yes | Seven winning assignments, original appearance with generated faces |
| On | Loaded | Yes | Seven winning assignments, changed crowd faces |

The runner archives the release DLL and pack inputs for replay. Empty uses the pack removal path. A missing Packs directory is expected. With zero assignments the startup scan returns before registering the save guard, scheduler and actor listener. Off to Empty measures the loaded DLL during gameplay. These windows exclude startup.

The original crowd uses male template `000124AD` with a high-contrast Star Wars preset in On. Stella is assigned to Sarah. The separate Stella series uses female template `000124A4` with a byte-identical copy of Stella on the crowd in On. The scorer checks the observed preset fields against the pinned download. Keep these two templates in separate reports.

Vanilla reconstructs a CharGen v2 preset from the first Off or Empty trial. Only the stress template assignment changes between active conditions. All 24 actors must match the reference at spawn and after settling, including ordered head parts, morphs, colors and texture layers. The generated-face flag must switch on. Empty to Vanilla measures the combined cost of the active runtime and the engine's generated faces. Vanilla to On measures changing the preset with the runtime active. Identical observed fields cannot establish pixel identity, identical GPU work or plugin CPU time.

Neon Core loads by console command. AI stays active. Dynamic resolution, frame generation, VSync and idle camera rotation are disabled in the temporary profile. The test waits 12 seconds, captures the view and allows three more seconds before measuring.

| Window | Duration | Workload |
|---|---:|---|
| Street | 15 s | Native pedestrians, fixed viewpoint |
| Spawn | 5 s | Dispatch one command adding 24 actors from the selected template. Includes the command round trip. |
| Settled | 25 s | Same street after checking the clones, taking a screenshot and waiting five seconds |

The appearance observer must find the same 24 loaded clones after spawning and after the settled interval. They share one face texture template. AI movement changes which actors are visible. The results include the rendering cost of the selected face and hair assets. They do not isolate plugin CPU time or simulate 24 independent texture jobs.

### Reading and replaying a series

Open `results/index.html` under the printed series directory. Each run retains its screenshots, gameplay snapshots, exact window boundaries in `city.json` and raw frame records in `frames.bin`. Each little-endian record has a signed 64-bit QPC timestamp at Present entry, a signed 32-bit return status and an unsigned 32-bit sync interval. The private frame observer checks the Steam 1.16.244 renderer bindings and filters Present calls by engine return address to avoid double-counting a nested presentation by an upscaler. These intervals measure application frame pacing. They cannot establish GPU execution time or which frames reached the monitor.

```powershell
pwsh -NoProfile -File .\tools\bench-city.ps1 -Replay "$series\runs.txt" -Output "$series\rescored"
```

Use a fresh output folder. The replay list contains the absolute trial directories in launch order, one per line. Supply at least two complete Off/On pairs or equal counts of the selected conditions with at least two launches each. Reports with three or four conditions compare independent medians, so previously recorded pairs can be compared with later controls. The scorer rejects missing coverage, mismatched builds, inputs, appearances and incomplete cleanup.

The frame spanning the window start counts if it ends within the window. Compare per-run mean and nearest-rank p95/p99 frame times, plus counts over 33.33 ms and 50 ms. A rise over 5% in median mean or p95 frame time flags a window for review. This is a practical screening threshold for a short live comparison. Check the individual pairs and the frame timeline before attributing a hitch to Identity.

### Sixteen independent face compositions

Run the private build and observer checks above first. For an authorized live run, use the profiling DLL hash printed by `bench.ps1 -Quick -BuildProfile` and a matching release ZIP.

```powershell
$hash = (Get-FileHash -LiteralPath '.\build\identity-profile\OSF Identity.dll').Hash
pwsh -NoProfile -File .\tools\bench-city.ps1 -Live -ReleasePackage .\dist\OSF-Identity-1.0.0.zip -ScaleProfileHash $hash
```

The controller rotates three conditions across three blocks of fresh launches. ScaleEmpty loads the release with no assignments. The first control supplies the 16 original faces for separate CharGen v2 presets. ScaleActive uses the release with those assignments. ScaleTrace repeats the workload with the private profiling DLL. Only the two release conditions contribute to the frame comparison.

One batch command spawns one actor per base in `tools/runtime/scale_ids.txt`. The spawn window lasts 10 seconds. Street and settled windows remain 15 and 25 seconds. The observer checks all 16 sources twice. The scorer requires distinct texture inputs and matching appearances apart from the generated-face flag. Trace replay requires serialized submission, readiness, publication and actor refresh for every target during the spawn window.

The burst row isolates frames ending in the first 1.5 seconds after dispatch. This diagnostic subset includes actor creation and streaming. It overlaps the spawn row and does not count separately toward the 5% review threshold.

Use the same `-Replay` command as above. Open `results/index.html` to compare frame pacing and select a trial and actor on the timeline. The same directory contains `summary.md`, `summary.json`, `frames.csv` and `jobs.csv`. Job times ending in `_ms` use command dispatch as zero. Durations ending in `_us` include elapsed waits. They cannot establish CPU load. The workload exercises multiple independent faces at once and does not model normal pedestrian arrival rates.
