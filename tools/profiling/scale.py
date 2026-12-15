"""Replay matched Neon release trials and independently check serialized texture traces."""
import argparse
import csv
import json
from pathlib import Path
from statistics import median

from tools.profiling.city_frames import WINDOWS, REVIEW_PERCENT, digest, frame_windows, stats
from tools.runtime.performance import HEADER, decode, require
from tools.runtime.scale_preset import TARGETS, faces, presets, read


def frame_stats(samples):
    windows = {name: stats(values) for name, values in samples.items()}
    early = [sample for sample in samples["spawn"] if sample[0] <= 1.5]
    require(early, "No Present in the first 1.5 seconds")
    windows["burst"] = stats(early)
    return windows


def timings(raw, meta, session, layers):
    spawn = meta["windows"][1]
    clock = dict(pid=session["pid"], frequency=meta["frequency"], burstStart=spawn["start"],
                 observed=spawn["end"], end=meta["traceEnd"])
    _, trace, jobs = decode(raw, clock, scale_targets=TARGETS)
    origin = HEADER.unpack_from(raw)[4]
    zero = (spawn["start"] - origin) * 1e6 / meta["frequency"]
    events = {}
    for e in trace:
        base = f"{e['args']['subject']:08X}"
        if base in jobs:
            events.setdefault((base, e["name"]), []).append(e)

    def when(base, key, end=False):
        items = events.get((base, key), [])
        require(items, f"Missing {key} for {base}")
        event = min(items, key=lambda e: e["ts"])
        return (event["ts"] - zero + (event["dur"] if end else 0)) / 1000

    for base, job in jobs.items():
        job.update(layers=layers[base], seen_ms=when(base, "event.observe"),
                   submit_ms=when(base, "engine.submit"), published_ms=when(base, "texture.publish", True),
                   refresh_ms=when(base, "engine.refresh", True))
        require(0 <= job["seen_ms"] <= job["submit_ms"] <= job["published_ms"] <= job["refresh_ms"] <= 10000,
                f"Unexpected job timing for {base}")
        job["wait_us"] = (job["submit_ms"] - job["seen_ms"]) * 1000
        job["seen_to_refresh_us"] = (job["refresh_ms"] - job["seen_ms"]) * 1000
    first = min(j["submit_ms"] for j in jobs.values())
    last = max(j["published_ms"] for j in jobs.values())
    first_publication = min(j["published_ms"] for j in jobs.values())
    callbacks = [e["dur"] for e in trace if e["name"] == "queue.run" and zero <= e["ts"] < zero + 10e6]
    require(callbacks, "Missing callbacks in spawn window")
    return dict(jobs=jobs, submit_to_publish_ms=last-first,
                last_refresh_ms=max(j["refresh_ms"] for j in jobs.values()),
                seen_by_first_publish=sum(j["seen_ms"] <= first_publication for j in jobs.values()),
                callbacks_ms=sum(callbacks)/1000, longest_callback_ms=max(callbacks)/1000)


def capture(folder):
    run = read(folder / "result.json")
    meta, session = read(folder / "city.json"), read(folder / "session.json")
    mode = meta["city"]
    active = mode != "ScaleEmpty"
    profile = mode == "ScaleTrace"
    require(mode in ("ScaleEmpty", "ScaleActive", "ScaleTrace") and meta["schema"] == 1
            and meta["targets"] == list(TARGETS) and run["scenario"] == "IdentityNeon"
            and run["outcome"] == "passed" and run["id"] == meta["run"]
            and run["saveCleanup"] == run["temporaryCleanup"]["status"] ==
            read(folder / "temporary-mo2.json")["status"] == "removed", "Incomplete scale run or cleanup")
    binary = run["profileHash"] if profile else run["release"]["dll"]
    require(meta["session"] == session["sessionId"] and meta["processStart"] == session["processStartFileTime"]
            and meta["identity"] == digest((folder / "OSF Identity.dll").read_bytes()) == binary,
            "Stale session or incorrect binary")
    config = {k: meta[k] for k in ("machine", "fixture", "prefs", "observer", "frameDll", "frequency")}
    config.update(runtime=session["gameVersion"], harness=session["buildIdentity"])
    require([f["sha256"] for f in read(folder / "fixture.json")["files"] if f["name"].lower().endswith(".sfs")]
            == [meta["fixture"]], "Wrong seed")
    events = [json.loads(line) for line in (folder / "events.jsonl").read_text(encoding="utf-8-sig").splitlines()]
    passed = {e["name"] for e in events if e["kind"] == "assertion" and e["data"]["passed"]}
    check = "16 independent texture assignments armed" if active else "Zero assignments and inactive overlay runtime"
    require({check, "city loaded the verified OSF Identity.dll", "city loaded the verified OSFIdentityObserver.dll"}
            <= passed, "Missing live checks")
    commands = [e["data"]["data"]["text"] for e in events if e["kind"] == "command" and e["name"] == "console"]
    require(commands == ["coc CityNeonCore", "bat " + meta["batch"]] and
            (folder / "spawn.txt").read_text().splitlines() == [f"player.placeatme {i} 1" for i in TARGETS],
            "Unexpected scene commands")
    appearance = faces(folder, active)
    expected = {f"scale/Starfield.esm/{base}.json": digest(raw)
                for base, raw in presets(appearance).items()} if active else {}
    packs = folder / "packs"
    require({p.relative_to(packs).as_posix(): digest(p.read_bytes()) for p in packs.rglob("*") if p.is_file()}
            == expected, "Unexpected presets or changed appearance")
    config["faces"] = digest(json.dumps(appearance, sort_keys=True).encode())
    samples = frame_windows(folder, session, meta, events, config, dict(WINDOWS, spawn=10))
    layers = {k: len(f["layers"]) for k, f in appearance.items()}
    result = dict(run=run["id"], session=meta["session"], condition=mode, config=config, dll=binary,
                  trace=meta["sha256"], layers=layers, windows=frame_stats(samples))
    if profile:
        raw = (folder / "profile.bin").read_bytes()
        require(digest(raw) == meta["profile"], "Changed trace")
        result.update(timings(raw, meta, session, layers))
        result["slow_frames"] = [dict(end_ms=t*1000, duration_ms=ms)
                                 for t, ms in samples["spawn"] if ms > 1000/30]
    return result, samples


def summarize(runs):
    groups = {mode: [r for r in runs if r["condition"] == mode]
              for mode in ("ScaleEmpty", "ScaleActive", "ScaleTrace")}
    count = len(groups["ScaleEmpty"])
    require(count >= 2 and all(len(g) == count for g in groups.values()) and len(runs) == count * 3,
            "Expected at least two complete blocks")
    for start in range(0, len(runs), 3):
        require({r["condition"] for r in runs[start:start+3]} == set(groups), "Incomplete block")
    for key in ("run", "session", "trace"):
        require(len({r[key] for r in runs}) == len(runs), "Duplicate capture")
    require(all(r["config"] == runs[0]["config"] for r in runs), "Different build, scene or faces")
    binaries = {profile: {r["dll"] for r in runs if (r["condition"] == "ScaleTrace") == profile}
                for profile in (False, True)}
    require(all(len(s) == 1 for s in binaries.values()) and binaries[True] != binaries[False],
            "Expected a single release and a separate profiling build")
    windows, flags = {}, []
    for name in ("ambient", "spawn", "burst", "crowded"):
        stats_by_mode = windows[name] = {}
        for mode in ("ScaleEmpty", "ScaleActive"):
            samples = [r["windows"][name] for r in groups[mode]]
            stats_by_mode[mode] = {k: (sum if k in ("frames", "over_33", "over_50") else median)(
                s[k] for s in samples) for k in samples[0]}
        changes = stats_by_mode["changes"] = {}
        for metric in ("fps", "mean_ms", "p95_ms", "p99_ms"):
            reference = stats_by_mode["ScaleEmpty"][metric]
            delta = stats_by_mode["ScaleActive"][metric] - reference
            pct = 100 * delta / reference
            changes[metric] = dict(delta=delta, percent=pct, paired_deltas=[
                b["windows"][name][metric] - a["windows"][name][metric]
                for a, b in zip(groups["ScaleEmpty"], groups["ScaleActive"])])
            if name != "burst" and metric in ("mean_ms", "p95_ms") and pct > REVIEW_PERCENT:
                flags.append(f"{name} {metric} +{pct:.1f}%")
    return dict(runs=runs, windows=windows, flags=flags, review_percent=REVIEW_PERCENT)


def report(summary):
    runs = summary["runs"]
    lines = ["# Neon Core with 16 distinct face textures", "",
             f"{len(runs)//3} runs per condition. Release measurements use the same crowd with zero assignments "
             "and 16 reconstructed appearances. All observed fields except the generated-face flag must match.",
             "", "## Release frame pacing", "",
             "Each launch contributes one value to the median. Hitch counts are totals. "
             "Frame times measure intervals between application Present calls. The spawn window includes command dispatch. "
             "Burst shows the first 1.5 seconds of spawn for diagnosis. It overlaps spawn and is excluded from review flags.",
             "", "| Window | Assignments | FPS | Mean ms | p95 ms | p99 ms | >33.3 ms | >50 ms |",
             "|---|---:|---:|---:|---:|---:|---:|---:|"]
    for window, block in summary["windows"].items():
        for mode, n in (("ScaleEmpty", 0), ("ScaleActive", 16)):
            row = block[mode]
            lines.append(f"| {window} | {n} | {row['fps']:.2f} | {row['mean_ms']:.3f} | {row['p95_ms']:.3f} | "
                         f"{row['p99_ms']:.3f} | {row['over_33']} | {row['over_50']} |")
    lines += ["", f"Mean or p95 increase above {REVIEW_PERCENT}% requires review. "
              f"Flagged results — {', '.join(summary['flags']) or 'none'}.",
              "", "## Private profiling runs", "",
              "Times are elapsed milliseconds. The publication interval runs from the first submission through the "
              "last publication. Refresh completion is relative to command dispatch. Callbacks include engine work.",
              "", "| Run | Jobs | Seen by first publication | Publication interval | Last refresh | Total callback time | Longest callback |",
              "|---|---:|---:|---:|---:|---:|---:|"]
    for r in runs:
        if r["condition"] == "ScaleTrace":
            lines.append(f"| {r['run']} | {len(r['jobs'])} | {r['seen_by_first_publish']} | "
                         f"{r['submit_to_publish_ms']:.1f} | {r['last_refresh_ms']:.1f} | {r['callbacks_ms']:.2f} | "
                         f"{r['longest_callback_ms']:.2f} |")
    lines += ["", "### Slow frames during profiled spawns", "",
              "Each interval over 33.33 ms is listed by its end time after dispatch. "
              "Overlap alone cannot identify the cause of a slow frame.", "",
              "| Trial | First submission (ms) | Duration @ end time (ms) |", "|---|---:|---|"]
    for r in runs:
        if "jobs" in r:
            first = min(j["submit_ms"] for j in r["jobs"].values())
            intervals = ", ".join(f"{f['duration_ms']:.1f} @ {f['end_ms']:.1f}" for f in r["slow_frames"])
            lines.append(f"| {r['run']} | {first:.1f} | {intervals or 'None'} |")
    lines += ["", "[Interactive timeline](index.html) · [Per-base timings](jobs.csv) · [Raw frames](frames.csv) · [Individual results](summary.json)"]
    return "\n".join(lines) + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("runs", nargs="+", type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    captures = [capture(p) for p in args.runs]
    data = summarize([r for r, _ in captures])
    dest = args.output
    dest.mkdir(parents=True, exist_ok=False)
    payload = json.dumps(data, indent=2, allow_nan=False)
    (dest / "summary.json").write_text(payload, encoding="utf-8")
    template = Path(__file__).with_suffix(".html").read_text(encoding="utf-8")
    (dest / "index.html").write_text(template.replace("__RESULTS__", payload.replace("<", "\\u003c")), encoding="utf-8")
    (dest / "summary.md").write_text(report(data), encoding="utf-8")
    with (dest / "frames.csv").open("w", newline="", encoding="utf-8") as frames, (
            dest / "jobs.csv").open("w", newline="", encoding="utf-8") as jobs:
        writer = csv.writer(frames)
        writer.writerow(["run", "identity", "window", "elapsed_s", "frame_ms"])
        timing = csv.writer(jobs)
        header = True
        for run, samples in captures:
            for name, values in samples.items():
                writer.writerows((run["run"], run["condition"], name, t, ms) for t, ms in values)
            for base, job in run.get("jobs", {}).items():
                if header:
                    timing.writerow(["run", "base", *job])
                    header = False
                timing.writerow([run["run"], base, *job.values()])
    print(dest / "summary.md")


if __name__ == "__main__":
    main()
