"""Validate and rescore a private Identity trace alongside the ordinary appearance evidence."""
import argparse
from collections import defaultdict
import hashlib
import json
import math
from pathlib import Path
import statistics
import struct

if __package__:
    from . import compare
else:
    import compare

HEADER = struct.Struct("<8sIIqqii")
ENTRY = struct.Struct("<iIqqqII32sQ")
LIMIT = 131072
REQUIRED = set("""
startup.total startup.scan startup.discover startup.target startup.read_parse startup.dependencies
startup.select startup.arm apply.template apply.morphs apply.visuals apply.clone world.transition
event.set3d event.observe queue.pump queue.pending queue.take queue.run queue.finish queue.wait
engine.submit engine.barrier engine.poll engine.finalize texture.publish engine.refresh
save.suspend engine.save save.restore
""".split())


def require(ok, reason):
    if not ok:
        raise ValueError(reason)


def decode(data, meta, *, scale_targets=None):
    magic, pid, limit, hz, origin, count, overflow = HEADER.unpack_from(data)
    require(magic == b"OSFIDP01" and pid == meta["pid"] > 0 and hz == meta["frequency"] > 0
            and limit == LIMIT and 0 < count <= limit and not overflow and
            len(data) == HEADER.size + count * ENTRY.size, "Invalid, truncated or overflowing trace")
    require(0 < origin < meta["burstStart"] <= meta["observed"] <= meta["end"], "Invalid capture window")
    scale = 1e6 / hz
    trace, rows = [], defaultdict(list)
    tasks, textures = defaultdict(dict), {}
    pending = None
    published = origin
    for index, item in enumerate(ENTRY.iter_unpack(memoryview(data)[HEADER.size:]), 1):
        commit, tid, start, elapsed, own, subject, world, raw, ticket = item
        name = raw.partition(b"\0")[0].decode("ascii")
        require(commit == index and tid and origin <= start <= start + elapsed <= meta["end"]
                and 0 <= own <= elapsed, f"Uncommitted or invalid record {index}")
        require(name in REQUIRED or name == "queue.drop", f"Unknown span {name!r}")
        if name in ("queue.run", "queue.wait"):
            require(ticket and ticket not in tasks[name], "Invalid or repeated task ticket")
            tasks[name][ticket] = (tid, subject, start, start + elapsed)
        # Composite jobs are serialized. Record the template, even if its
        # submission was a continuation of another template's callback.
        if name == "engine.submit":
            base = f"{subject:08X}"
            require(pending is None and start >= published and base not in textures, "Repeated or overlapping texture jobs")
            pending = (subject, world)
            begin, last, split, barrier, polls = start, start + elapsed, None, None, 0
        elif name in ("engine.poll", "engine.finalize"):
            require(pending == (subject, world) and split is None and start >= last,
                    "Unpaired texture poll or finalization")
            last = start + elapsed
            if name == "engine.poll":
                polls += 1
            else:
                require(polls, "Missing texture readiness poll")
                split = last
        elif name == "engine.barrier" and pending == (subject, world) and split is not None:
            require(start >= split, "Publication barrier preceded finalization")
            barrier = (tid, start, start + elapsed)
        elif name == "texture.publish" and pending is not None:
            require(pending == (subject, world) and barrier and tid == barrier[0] and start >= barrier[2],
                    "Invalid texture publication order")
            published = end = start + elapsed
            job = dict(polls=polls, composition_us=(split-begin)*scale,
                       publication_us=(end-split)*scale, total_us=(end-begin)*scale)
            textures[base] = (job, split, barrier, end)
            rows["texture.composition"].append((job["composition_us"], 0))
            rows["texture.publication"].append((job["publication_us"], 0))
            rows["texture.latency"].append((job["total_us"], 0))
            pending = None
        rows[name].append((elapsed * scale, own * scale))
        if start >= meta["burstStart"] and subject == 0x124AD and name in ("engine.refresh", "apply.clone"):
            rows["burst." + name].append((elapsed * scale, own * scale))
        trace.append(dict(name=name, cat=name.split(".")[0], ph="X", pid=pid,
                          tid=0 if name == "queue.wait" else tid, ts=(start-origin)*scale, dur=elapsed*scale,
                          args=dict(subject=subject, generation=world, ticket=ticket, self_us=own*scale)))
    missing = REQUIRED - rows.keys()
    if scale_targets:
        missing -= {"save.suspend", "engine.save", "save.restore"}
    require(not missing, f"Missing spans {sorted(missing)}")
    expected = len(scale_targets) if scale_targets else 7
    require(len(rows["startup.total"]) == 1 and len(rows["apply.template"]) == expected,
            "Incomplete startup assignments")
    require(tasks["queue.wait"].keys() == tasks["queue.run"].keys(), "Unmatched queue wait or task")
    for ticket, (tid, subject, start, _) in tasks["queue.run"].items():
        wait = tasks["queue.wait"][ticket]
        require(wait[:2] == (tid, subject) and wait[3] <= start, "Mismatched dispatch")
    require(pending is None and textures, "Unfinished texture publication")
    for base, (job, split, barrier, end) in textures.items():
        calls = [(tid, start, stop) for tid, subject, start, stop in tasks["queue.run"].values()
                 if subject == int(base, 16) and split <= start <= barrier[1]]
        require(any(tid == barrier[0] and stop >= end for tid, _, stop in calls),
                "Texture barrier and publication require a later callback")
        job["dispatches"] = len(calls)
    if scale_targets:
        require(set(textures) == set(scale_targets) and not rows.get("queue.drop"),
                "Incomplete scale coverage or dropped task")
        return rows, trace, {base: values[0] for base, values in textures.items()}
    require(len(rows["burst.engine.refresh"]) >= 8 and len(rows["burst.apply.clone"]) >= 8,
            "Missing burst applications or refreshes")
    require(len(rows["save.suspend"]) == len(rows["engine.save"]) == len(rows["save.restore"])
            >= (3 if meta["allSaveTypes"] else 1), "Incomplete save windows")
    rows["burst.observed"].append(((meta["observed"] - meta["burstStart"]) * scale, 0))
    trace.append(dict(name="burst.observed", cat="observation", ph="X", pid=pid, tid=-1,
                      ts=(meta["burstStart"]-origin)*scale, dur=rows["burst.observed"][0][0]))
    return rows, trace, {base: values[0] for base, values in textures.items()}


def summarize(rows):
    result = []
    for name, samples in rows.items():
        ordered = sorted(v for v, _ in samples)
        category = ("burst subset" if name.startswith("burst.") and name != "burst.observed" else
                    "latency" if name in ("texture.composition", "texture.publication", "texture.latency",
                                          "queue.wait", "burst.observed") else
                    "engine call" if name.startswith("engine.") else "Identity")
        result.append(dict(name=name, group=category, count=len(ordered), inclusive_us=sum(ordered),
                           self_us=sum(s for _, s in samples), mean_us=statistics.fmean(ordered),
                           median_us=statistics.median(ordered), p95_us=ordered[math.ceil(.95*len(ordered))-1],
                           max_us=max(ordered)))
    return sorted(result, key=lambda row: -row["self_us"])


def pipeline_metrics(trace):
    # The three initial templates are already present before the separate
    # console spawn and clone burst. Use their first refresh per base.
    initial = {0x124AD, 0x59A7, 0x5983}
    submitted, refreshed, published = {}, {}, {}
    for event in trace:
        if event["name"] not in ("engine.submit", "engine.refresh", "texture.publish"):
            continue
        base = event["args"]["subject"]
        if base in initial:
            if event["name"] == "engine.submit":
                submitted[base] = event["ts"]
            elif event["name"] == "texture.publish":
                published[base] = event["ts"] + event["dur"]
            elif base in submitted:
                require(base in published and event["ts"] >= published[base] - .001, "Refresh before publication")
                refreshed.setdefault(base, event["ts"] + event["dur"])
    require(refreshed.keys() == initial, "Missing initial face refresh")
    order = sorted(initial, key=submitted.get)
    gaps = [submitted[b] - published[a] for a, b in zip(order, order[1:])]
    return dict(initial_refresh_us=max(refreshed.values()) - submitted[order[0]],
                handoff_us=sum(gaps), max_handoff_us=max(gaps),
                refreshes_during_wait=sum(refreshed[a] > submitted[b] for a, b in zip(order, order[1:])))


def dispatch_metrics(trace):
    """Compare equivalent actor work even when several steps share one post."""
    start = next(r["ts"] for r in trace if r["name"] == "burst.observed")
    burst = sorted((r for r in trace if r["ts"] >= start), key=lambda r: r["ts"])
    waits = {r["args"]["ticket"]: r for r in burst if r["name"] == "queue.wait"}
    runs = [r for r in burst if r["name"] == "queue.run"]
    require(runs and len(waits) == len(runs), "Incomplete burst dispatch")
    end = lambda r: r["ts"] + r["dur"]
    gaps, counts = [], []
    last = None
    for task in runs:
        wait = waits[task["args"]["ticket"]]
        if last is None:
            first = wait["ts"]
        else:
            require(wait["ts"] >= last - 0.001, "Overlapping burst dispatch")
            gaps.append(max(0, wait["ts"] - last))
        last = end(task)
        counts.append(sum(1 for r in burst if r["name"] == "engine.refresh" and
                          r["args"]["subject"] == 0x124AD and r["tid"] == task["tid"] and
                          task["ts"] <= r["ts"] and end(r) <= last + 0.001))
    require(sum(counts) == 8, "Expected eight clone refreshes inside burst callbacks")
    return dict(posts=len(runs), refreshes=sum(counts), max_refreshes_per_post=max(counts),
                post_to_finish_us=last-first, queue_wait_us=sum(w["dur"] for w in waits.values()),
                callbacks_us=sum(r["dur"] for r in runs), longest_callback_us=max(r["dur"] for r in runs),
                between_posts_us=sum(gaps), longest_gap_us=max(gaps, default=0))


def capture(folder):
    def read(name):
        return json.loads((folder / (name + ".json")).read_text(encoding="utf-8-sig"))

    run, meta, session = read("result"), read("profile"), read("active-session")
    require(run["outcome"] == "passed" and run["saveCleanup"] == "removed" and
            run["temporaryCleanup"]["status"] == "removed", "Gameplay or cleanup incomplete")
    active, baseline = read("appearances/active"), read("appearances/baseline")
    require(meta["schema"] == 1 and meta["session"] == session["sessionId"] == active["session"] and
            meta["pid"] == session["pid"] and meta["processStart"] == session["processStartFileTime"] ==
            active["processStart"] and run["id"] == active["run"] and
            run["profileHash"] == active["identity"], "Wrong process, session or DLL")
    meta["allSaveTypes"] = run["allSaveTypes"]
    require(compare.score(folder / "appearances", all_saves=meta["allSaveTypes"])["outcome"] == "passed",
            "Appearance replay failed")
    burst, lodge = read("appearances/burst"), read("appearances/lodge-clone")
    actors = burst["clones"]
    require(len(actors) == 9 and len({a["ref"] for a in actors}) == len({a["base"] for a in actors}) == 9
            and any(a["ref"] == lodge["ref"] and a["base"] == lodge["base"] for a in actors)
            and all(a["loaded"] and a["appearance"] == active["snapshot"]["clones"][0]["appearance"]
                    for a in actors), "Burst clones missing or changed")
    data = (folder / "profile.bin").read_bytes()
    require(hashlib.sha256(data).hexdigest().upper() == meta["sha256"], "Trace digest mismatch")
    packs = {}
    for entry in read("payload"):
        path = entry["relative"]
        if path.endswith(".dll"):
            require(entry["sha256"] == active["identity"], "Wrong staged DLL")
            continue
        require(path not in packs and "\\Packs\\" in path, "Unexpected payload")
        file = folder / "packs" / Path(path.split("\\Packs\\", 1)[1].replace("\\", "/"))
        require(file.resolve().is_relative_to((folder / "packs").resolve()) and
                hashlib.sha256(file.read_bytes()).hexdigest().upper() == entry["sha256"], "Pack digest mismatch")
        packs[path] = entry["sha256"]
    require(packs, "Missing input packs")
    config = dict(machine=meta["machine"], runtime=session["gameVersion"], seed=baseline["fixture"],
                  observer=active["observer"], preset=active["sarahPreset"], all_saves=meta["allSaveTypes"],
                  packs=packs, schema=meta["schema"])
    rows, trace, textures = decode(data, meta)
    return dict(run=run["id"], config=config, dll=active["identity"], capture=meta["sha256"],
                stages=summarize(rows), pipeline=pipeline_metrics(trace),
                dispatch=dispatch_metrics(trace), textures=textures), trace


def analyze(folder, baseline=None):
    result, trace = capture(folder)
    result["outcome"] = "measured"
    if baseline:
        old, _ = capture(baseline)
        require(result["run"] != old["run"] and result["capture"] != old["capture"], "Repeated trace")
        require(old["config"] == result["config"], "Incompatible machine, scenario, observer or inputs")
        require(old["textures"].keys() == result["textures"].keys(), "Incompatible texture jobs")
        result["baseline"] = dict(run=old["run"], dll=old["dll"], capture=old["capture"],
                                  pipeline=old["pipeline"], dispatch=old["dispatch"], textures=old["textures"])
        before = {row["name"]: row for row in old["stages"]}
        for row in result["stages"]:
            ref = before.get(row["name"])
            if ref:
                for key in ("median_us", "p95_us", "self_us", "inclusive_us", "count"):
                    row["delta_" + key] = row[key] - ref[key]
    return result, trace


def report(result):
    lines = ["# Identity active process", "", f"Run {result['run']} · {result['config']['preset']} · "
             "[Timeline](trace.json) · [Data](performance.json)", "",
             "Times in µs are elapsed wall time. Self excludes nested timed spans on the same thread. "
             "Identity spans include uninstrumented engine work, contention and probe overhead. "
             "Engine spans time calls, including any chained hooks. Totals can overlap across threads.", "",
             "Queue wait and submission to publication include scheduling delays. Burst observation includes the "
             "console round trip and observer polling. The burst subset repeats events in the full totals. "
             "Small samples are descriptive. No FPS, GPU time or statistical significance is inferred."]
    if "baseline" in result:
        lines += ["", f"Compared to {result['baseline']['run']}. Positive timing deltas are slower."]
    lines += ["", "## Face textures", "",
              "Composition runs from submission through finalization. Publication runs from that return "
              "through generated-face enablement. Both include scheduling. Dispatches count native callbacks "
              "starting during publication. Paired values show before → current.", "",
              "Initial refresh runs from the first submission until Sarah, Andreja "
              "and the leveled template have each refreshed. Handoff measures the gap from publication to the next submission. "
              "The last column counts earlier refreshes finishing after the next submission starts.", "",
              "| Run | Initial refresh (ms) | Total handoff (µs) | Longest handoff (µs) | Refreshes during next job |",
              "|---|---:|---:|---:|---:|"]
    for run in (result.get("baseline"), result):
        if run:
            m = run["pipeline"]
            lines.append(f"| {run['run']} | {m['initial_refresh_us']/1000:.2f} | {m['handoff_us']:.2f} | "
                         f"{m['max_handoff_us']:.2f} | {m['refreshes_during_wait']} |")
    lines += ["", "| Base | Polls | Dispatches | Composition (ms) | Publication (ms) | Total (ms) |",
              "|---|---:|---:|---:|---:|---:|"]
    for base, job in result["textures"].items():
        prior = result.get("baseline", {}).get("textures", {}).get(base)
        cells = [base]
        for field in ("polls", "dispatches", "composition_us", "publication_us", "total_us"):
            cells.append(" → ".join(f"{j[field]/1000:.2f}" if field.endswith("_us") else str(j[field])
                                   for j in (prior, job) if j))
        lines.append("| " + " | ".join(cells) + " |")
    lines += ["", "## Eight-clone dispatch", "",
              "The interval starts at the first post and ends when the last callback returns. "
              "Gaps include time before new actors become ready. The time budget limits starting additional "
              "steps and cannot preempt an engine call.", "",
              "| Metric | Before | Current | Change |", "|---|---:|---:|---:|"]
    for key, value in result["dispatch"].items():
        label = key.replace("_us", " (µs)").replace("_", " ")
        before = result.get("baseline", {}).get("dispatch", {}).get(key)
        old = f"{before:,.2f}" if before is not None else "—"
        delta = f"{(value/before-1)*100:+.1f}%" if before else "—"
        lines.append(f"| {label} | {old} | {value:,.2f} | {delta} |")
    for group in ("Identity", "engine call", "latency", "burst subset"):
        lines += ["", "## " + group, "", "| Stage | Calls | Self total | Inclusive total | Median | p95 | Max | Δ median |",
                  "|---|---:|---:|---:|---:|---:|---:|---:|"]
        for r in result["stages"]:
            if r["group"] != group:
                continue
            delta = f"{r['delta_median_us']:+.2f}" if "delta_median_us" in r else "—"
            lines.append(f"| {r['name']} | {r['count']} | {r['self_us']:.2f} | {r['inclusive_us']:.2f} | "
                         f"{r['median_us']:.2f} | {r['p95_us']:.2f} | {r['max_us']:.2f} | {delta} |")
    return "\n".join(lines) + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run", type=Path)
    parser.add_argument("--baseline", type=Path)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    out = args.output or args.run
    if args.output:
        out.mkdir(parents=True, exist_ok=False)
    try:
        result, trace = analyze(args.run, args.baseline)
        (out / "trace.json").write_text(json.dumps({"traceEvents": trace}), encoding="utf8")
        (out / "performance.md").write_text(report(result), encoding="utf8")
    except (OSError, KeyError, ValueError, TypeError, struct.error, IndexError) as exc:
        result = dict(outcome="blocked", error=str(exc))
        print(f"Performance scoring blocked: {exc}")
    (out / "performance.json").write_text(json.dumps(result, indent=2), encoding="utf8")
    return 0 if result["outcome"] == "measured" else 2


if __name__ == "__main__":
    raise SystemExit(main())
