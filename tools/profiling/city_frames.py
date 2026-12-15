"""Replay Neon Core comparisons using intervals between actual engine Present calls."""
import argparse
from bisect import bisect_right
import csv
import hashlib
import json
import math
from pathlib import Path
from statistics import fmean, median
import struct

from tools.runtime.performance import require
from tools.runtime import city_preset, nexus

WINDOWS = {"ambient": 15, "spawn": 5, "crowded": 25}
FRAME = struct.Struct("<qiI")
REVIEW_PERCENT = 5
CELL = 0x71D5A
ORIGINAL = "000124AD"
STELLA = "000124A4"


def crowd_pack(target, extension):
    return f"03-starwars\\Starfield.esm\\{target}.{extension}"


def digest(data):
    return hashlib.sha256(data).hexdigest().upper()


def intervals(records, start, end, frequency):
    """Include the frame spanning the start. Require samples on both sides."""
    ticks = [r[0] for r in records]
    require(frequency > 0 and start < end and all(b > a for a, b in zip(ticks, ticks[1:])),
            "Invalid clock or nonmonotonic frame sequence")
    lo, hi = bisect_right(ticks, start), bisect_right(ticks, end)
    require(lo > 0 and hi < len(ticks) and hi-lo >= 2, "Window lacks complete frame coverage")
    require(all(status == sync == 0 for _, status, sync in records[lo-1:hi+1]),
            "Present failed, occluded or synchronized")
    return [((ticks[i]-start)/frequency, (ticks[i]-ticks[i-1])*1000/frequency) for i in range(lo, hi)]


def stats(samples):
    ms = sorted(t for _, t in samples)
    return dict(frames=len(ms), fps=1000/fmean(ms), mean_ms=fmean(ms), median_ms=median(ms),
                p95_ms=ms[math.ceil(.95*len(ms))-1], p99_ms=ms[math.ceil(.99*len(ms))-1],
                max_ms=ms[-1], over_33=sum(t > 1000/30 for t in ms), over_50=sum(t > 50 for t in ms))


def crowd(snapshot, enabled, target=ORIGINAL):
    actors = snapshot["clones"]
    refs = {a["ref"] for a in actors}
    require(snapshot["cell"] == CELL and len(actors) == len(refs) == 24 and
            len({a["base"] for a in actors}) == 24 and all(a["loaded"] for a in actors),
            "Incomplete or duplicate Neon crowd")
    for a in actors:
        face = a["appearance"]
        require(face["faceSource"] == int(target, 16) and face["generatedFace"] is enabled, "Wrong crowd appearance")
        require(face == actors[0]["appearance"], "Mixed crowd appearances")
    return refs


def capture(folder):
    def read(file):
        return json.loads((folder / file).read_text(encoding="utf-8-sig"))

    run, meta, session = read("result.json"), read("city.json"), read("session.json")
    require(run["outcome"] == "passed" and run["saveCleanup"] == "removed" and
            run["temporaryCleanup"]["status"] == read("temporary-mo2.json")["status"] == "removed",
            "Incomplete run or cleanup")
    require(run["scenario"] == "IdentityNeon" and run["id"] == meta["run"] and
            session["sessionId"] == meta["session"] and session["processStartFileTime"] == meta["processStart"]
            and meta["schema"] == 1 and meta["sarahPreset"] == "Stella", "Wrong session, fixture or schema")
    mode = meta["city"]
    target = meta.get("crowdTemplate", ORIGINAL)
    require(target in (ORIGINAL, STELLA), "Unexpected crowd template")
    enabled = mode in ("Vanilla", "On")
    loaded = mode != "Off"
    release = run["release"]["dll"]
    require(mode in ("On", "Vanilla", "Empty", "Off") and meta["identity"] == (release if loaded else None)
            and digest((folder / "OSF Identity.dll").read_bytes()) == release, "Wrong release or condition")
    config = {k: meta[k] for k in ("machine", "fixture", "prefs", "observer", "frameDll", "frequency")}
    config.update(dll=release, runtime=session["gameVersion"], harness=session["buildIdentity"])
    if target == STELLA:
        config["crowdTemplate"] = target
    seeds = [f for f in read("fixture.json")["files"] if f["name"].lower().endswith(".sfs")]
    require(len(seeds) == 1 and seeds[0]["sha256"] == meta["fixture"], "Wrong save")
    packs = {}
    for item in read("payload.json"):
        if item["relative"] == r"SFSE\Plugins\OSF Identity.dll":
            require(item["sha256"] == release, "Unexpected DLL")
            continue
        parts = item["relative"].split("\\Packs\\")
        require(len(parts) == 2 and parts[1] not in packs, "Wrong payload")
        path = (folder / "packs" / parts[1].replace("\\", "/")).resolve()
        require(path.is_relative_to((folder / "packs").resolve()) and digest(path.read_bytes()) == item["sha256"],
                "Pack mismatch")
        packs[parts[1]] = item["sha256"]
    require(packs, "No presets")
    config["packs"] = packs
    spawn = read("appearances/spawn.json")
    settled = read("appearances/crowded.json")
    require(crowd(spawn, enabled, target) == crowd(settled, enabled, target) and
            spawn["clones"][0]["appearance"] == settled["clones"][0]["appearance"], "Crowd changed")
    appearance = dict(spawn["clones"][0]["appearance"])
    del appearance["generatedFace"]
    face = digest(json.dumps(appearance, sort_keys=True).encode())
    events = [json.loads(line) for line in (folder / "events.jsonl").read_text(encoding="utf-8-sig").splitlines()]
    passed = {e["name"] for e in events if e["kind"] == "assertion" and e["data"]["passed"]}
    expected = "city loaded the verified OSF Identity.dll" if loaded else "city has no Identity framework loaded"
    require(expected in passed and "No stress clones in initial crowd" in passed, "Missing condition check")
    if enabled:
        require("Seven winning assignments including Stella" in passed, "Stella selection missing")
        log = (folder / "logs/OSF Identity.log").read_text(encoding="utf-8-sig")
        require("startup scan complete; overlay runtime armed" in log and
                "startup apply complete: ready=1 awaitingAVM=6 failed=0" in log,
                "Missing active runtime evidence")
    if mode == "Vanilla":
        preset = city_preset.encode(appearance, "Male" if target == ORIGINAL else "Female")
        expected = digest(json.dumps(preset, sort_keys=True, allow_nan=False).encode())
        require("Generated faces match the vanilla reference" in passed and
                packs.get(crowd_pack(target, "json")) == expected, "Wrong vanilla preset or face")
    elif target == STELLA and enabled:
        preset = nexus.load_staged(folder / "packs")["Stella"]
        observed = spawn["clones"][0]["appearance"]
        require(packs.get(crowd_pack(target, "json")) == nexus.PRESETS["Stella"][3].upper() and
                not nexus.compare_preset(preset, observed, face_source=int(target, 16)),
                "Stella does not match the observed crowd")
    if mode == "Empty":
        log = (folder / "logs/OSF Identity.log").read_text(encoding="utf-8-sig")
        require("Zero assignments and inactive overlay runtime" in passed and
                "preset selection overview: 0 valid, 0 winning, 0 shadowed" in log and
                "startup scan found no valid assignments" in log and "overlay runtime armed" not in log,
                "Missing evidence of an empty Identity scan")
    commands = [e["data"]["data"]["text"] for e in events
                if e["kind"] == "command" and e["name"] == "console"]
    require(commands == ["coc CityNeonCore", f"player.placeatme {target} 24"], "Unexpected scene commands")
    samples = frame_windows(folder, session, meta, events, config, WINDOWS)
    return dict(run=run["id"], session=meta["session"], condition=meta["city"], config=config, face=face,
                trace=meta["sha256"], windows={n: stats(v) for n, v in samples.items()}), samples


def frame_windows(folder, session, meta, events, config, durations):
    shots = {e["name"]: e["data"] for e in events if e["kind"] == "screenshot"}
    for name in ("neon", "crowd", "crowded"):
        shot = shots[name]["capture"]
        require(shot["pid"] == session["pid"] and not shot["minimized"] and
                digest((folder / (name + ".png")).read_bytes()) == shots[name]["sha256"], "Wrong screenshot")
        size = [shot["clientWidth"], shot["clientHeight"]]
        require(config.setdefault("client", size) == size, "Window resized")
    raw = (folder / "frames.bin").read_bytes()
    require(digest(raw) == meta["sha256"] and len(raw) <= FRAME.size*131072, "Wrong frame trace")
    records = list(FRAME.iter_unpack(raw))
    windows = meta["windows"]
    require([w["name"] for w in windows] == list(durations) and
            [e["data"] for e in events if e["kind"] == "frames"] == windows, "Missing or changed markers")
    samples = {}
    last = 0
    for w in windows:
        name, before, after = w["name"], w["before"], w["after"]
        require(w["start"] > last and w["end"]-w["start"] == durations[name]*meta["frequency"],
                "Overlapping or shortened window")
        last = w["end"]
        for s in (before, after):
            require(s["sessionId"] == meta["session"] and s["cellFormId"] == CELL and s["loaded"] and
                    not s["snapshotStale"] and not s["menus"] and not s["pauseRequestCount"] and
                    after["tickCount"] > before["tickCount"], "Lost live Neon gameplay")
            position = [s["position"][axis] for axis in ("x", "y", "z")]
            require(math.dist(position, (41.85, 39.02, 350.0)) < 2, "Player left the Neon entry viewpoint")
        samples[name] = intervals(records, w["start"], w["end"], meta["frequency"])
    return samples

def compare(runs):
    present = {r["condition"] for r in runs}
    require({"Off", "On"} <= present or {"Empty", "Vanilla", "On"} <= present, "Missing controls")
    modes = [m for m in ("Off", "Empty", "Vanilla", "On") if m in present]
    require("Vanilla" not in present or "Empty" in present, "Missing Empty control")
    groups = {mode: [r for r in runs if r["condition"] == mode] for mode in modes}
    count = len(groups[modes[0]])
    require(count >= 2 and len(runs) == count * len(modes) and all(len(g) == count for g in groups.values()),
            "Supply equal numbers of trials, at least two per condition")
    for key in ("run", "session", "trace"):
        require(len({r[key] for r in runs}) == len(runs), "Duplicate run, session or trace")
    config = groups[modes[0]][0]["config"]
    target = config.get("crowdTemplate", ORIGINAL)
    for mode, rows in groups.items():
        expected = config
        if mode == "Vanilla" or (target == STELLA and mode == "On"):
            # Only the stress template can change. Hold Sarah and all other assignments fixed.
            packs = dict(config["packs"])
            require(packs.pop(crowd_pack(target, "npc"), None) and crowd_pack(target, "json") not in packs,
                    "Missing original crowd preset")
            packs[crowd_pack(target, "json")] = rows[0]["config"]["packs"][crowd_pack(target, "json")]
            expected = dict(config, packs=packs)
        require(all(r["config"] == expected for r in rows), "Incompatible build, settings or fixture")
    # Only report paired deltas for runs collected in complete paired blocks.
    paired = len(modes) == 2
    if paired:
        require(all(runs[i]["condition"] != runs[i+1]["condition"] for i in range(0, len(runs), 2)),
                "Every pair must contain both conditions")
    faces = {mode: {r["face"] for r in rows} for mode, rows in groups.items()}
    original = faces[modes[0]]
    require(all(len(f) == 1 and (f != original if mode == "On" else f == original)
                for mode, f in faces.items()), "Inconsistent or unexpected crowd appearance")
    comparisons = [("Off", "On")] if "Off" in modes else []
    if "Off" in modes and "Empty" in modes:
        comparisons.append(("Off", "Empty"))
    if "Empty" in modes:
        comparisons.append(("Empty", "On"))
    if "Vanilla" in modes:
        comparisons += [("Empty", "Vanilla"), ("Vanilla", "On")]
    result = dict(schema=2, runs=runs, modes=modes, comparisons=comparisons, review_percent=REVIEW_PERCENT,
                  windows={}, flags=[])
    for name in WINDOWS:
        block = {}
        for mode in modes:
            rows = [r["windows"][name] for r in groups[mode]]
            block[mode] = {k: (sum if k in ("frames", "over_33", "over_50") else median)(r[k] for r in rows)
                           for k in rows[0]}
        block["changes"] = {}
        for before, after in comparisons:
            label = f"{before} → {after}"
            changes = block["changes"][label] = {}
            for metric in ("fps", "mean_ms", "p95_ms", "p99_ms"):
                delta = block[after][metric] - block[before][metric]
                percent = 100 * delta / block[before][metric]
                changes[metric] = dict(percent=percent, delta=delta)
                if paired:
                    changes[metric]["paired_deltas"] = [
                        b["windows"][name][metric] - a["windows"][name][metric]
                        for a, b in zip(groups[before], groups[after])]
                if metric in ("mean_ms", "p95_ms") and percent > REVIEW_PERCENT:
                    result["flags"].append(f"{label} {name} {metric} +{percent:.1f}%")
        result["windows"][name] = block
    return result


def report(data):
    modes = data["modes"]
    paired = len(modes) == 2
    count = len(data["runs"]) // len(modes)
    target = data["runs"][0]["config"].get("crowdTemplate", ORIGINAL)
    preset = "Stella" if target == STELLA else "the high-contrast Star Wars preset"
    lines = ["# Neon Core frame times", "", f"{count} launches per condition, same scene. "
             f"On applies {preset} to 24 copies of template {target}.", ""]
    if "Off" in modes:
        lines += ["Off omits Identity.", ""]
    if not paired:
        lines += ["Empty loads the same DLL with zero preset assignments. The overlay runtime stays inactive. "
                  "Empty to On includes both the active runtime "
                  "and rendering the changed actors. Comparisons use independent condition medians.", ""]
    if "Vanilla" in modes:
        lines += ["Vanilla runs all seven assignments. Each clone has the same observed appearance as Empty "
                  "except for the generated-face flag. Empty to Vanilla includes engine work for generated faces. "
                  "Vanilla to On measures the effect of changing the preset, including its application and rendering.", ""]
    headers = ["| Window | Identity | Frames | FPS | Mean | Median | p95 | p99 | >33.33 ms | >50 ms |",
               "|---|---|---:|---:|---:|---:|---:|---:|---:|---:|"]
    lines += ["Times are intervals between Starfield's Present calls in ms. Each run contributes one value "
              "to each median. Frame counts and hitches are totals. FPS is 1000 divided by mean frame time per run.",
              "", *headers]

    def row(label, condition, m):
        return (f"| {label} | {condition} | {m['frames']} | {m['fps']:.2f} | {m['mean_ms']:.3f} | "
                f"{m['median_ms']:.3f} | {m['p95_ms']:.3f} | {m['p99_ms']:.3f} | {m['over_33']} | {m['over_50']} |")
    for name, w in data["windows"].items():
        for mode in modes:
            lines.append(row(name, mode, w[mode]))
    lines += ["", "## Changes", "", "A mean or p95 increase over 5% warrants review.",
              "", "| Window | Comparison | Metric | Change | Delta (ms) |" + (" Pair deltas (ms) |" if paired else ""),
              "|---|---|---|---:|---:|" + ("---|" if paired else "")]
    for name, w in data["windows"].items():
        for label, changes in w["changes"].items():
            for k in ("mean_ms", "p95_ms", "p99_ms"):
                c = changes[k]
                line = f"| {name} | {label} | {k} | {c['percent']:+.2f}% | {c['delta']:+.3f} |"
                if paired:
                    line += " " + ", ".join(f"{v:+.3f}" for v in c["paired_deltas"]) + " |"
                lines.append(line)
    lines += ["", "Review flags — " + (", ".join(data["flags"]) or "none"), "",
              "## Individual sessions", "", *headers]
    for r in data["runs"]:
        for name in WINDOWS:
            lines.append(row(r["run"] + " " + name, r["condition"], r["windows"][name]))
    return "\n".join(lines) + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("runs", nargs="+", type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    try:
        captures = [capture(folder) for folder in args.runs]
        data = compare([r for r, _ in captures])
        template = Path(__file__).with_suffix(".html").read_text(encoding="utf-8")
        payload = json.dumps(dict(data=data, samples=[s for _, s in captures]), allow_nan=False)
        args.output.mkdir(parents=True, exist_ok=False)
        html = template.replace("__CITY_DATA__", payload.replace("<", "\\u003c"))
        (args.output / "index.html").write_text(html, encoding="utf-8")
        (args.output / "summary.json").write_text(json.dumps(data, indent=2, allow_nan=False), encoding="utf-8")
        (args.output / "summary.md").write_text(report(data), encoding="utf-8")
        with (args.output / "frames.csv").open("w", newline="", encoding="utf-8") as file:
            writer = csv.writer(file)
            writer.writerow(["run", "identity", "window", "elapsed_s", "frame_ms"])
            for r, samples in captures:
                for name, values in samples.items():
                    writer.writerows((r["run"], r["condition"], name, elapsed, ms) for elapsed, ms in values)
    except (ValueError, KeyError, OSError, TypeError, IndexError, struct.error) as exc:
        parser.error(str(exc))
    print(args.output / "summary.md")


if __name__ == "__main__":
    main()
