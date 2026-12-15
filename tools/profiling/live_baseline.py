"""Replay a matched set of full Identity profiles and bound texture readiness."""
import argparse
import json
import math
from pathlib import Path
import statistics
import struct

from tools.runtime.performance import capture, require


METRICS = {
    "load_to_post_us": "Load completion to post",
    "initial_queue_wait_us": "First submission callback queue wait",
    "initial_callback_to_submit_us": "Callback entry to first submission",
    "load_to_submit_us": "Load completion to first submission",
    "load_to_refresh_us": "Load completion to all three refreshes",
    "load_to_mean_refresh_us": "Load completion to refresh, mean across actors",
    "initial_refresh_us": "Initial refresh",
    "initial_post_to_submit_us": "First submission callback post to submission",
    "handoff_us": "Two handoffs",
    "composition_us": "Median composition",
    "publication_us": "Median publication",
    "latency_us": "Median job latency",
    "burst_us": "Eight-clone burst",
    "startup_us": "Startup",
    "save_guard_us": "Save guards combined",
}

INITIAL = {0x124AD: "Leveled NPC", 0x59A7: "Andreja", 0x5983: "Sarah"}
for base, actor in INITIAL.items():
    METRICS[f"refresh_{base:08X}_us"] = "Load completion to " + actor + " refresh"


def load_metrics(trace, first):
    # Transition::Loaded (2) records the generation on entry. The accepted
    # completion advances it once. A second notification sees the new one.
    submit = next(e for e in trace if e["name"] == "engine.submit")
    generation = submit["args"]["generation"]
    completions = [e["ts"] for e in trace if e["name"] == "world.transition"
                   and e["args"]["subject"] == 2 and e["args"]["generation"] + 1 == generation
                   and e["ts"] <= first["submit_post_us"]]
    require(len(completions) == 1, "Missing or ambiguous load completion")
    start = completions[0]
    refreshed = {}
    for event in trace:
        if event["name"] == "engine.refresh" and event["args"]["generation"] == generation:
            base = event["args"]["subject"]
            if base in INITIAL and event["ts"] >= submit["ts"]:
                refreshed.setdefault(f"refresh_{base:08X}_us", event["ts"] + event["dur"] - start)
    require(len(refreshed) == len(INITIAL), "Incomplete load refreshes")
    return dict(load_to_post_us=first["submit_post_us"] - start,
                load_to_submit_us=submit["ts"] - start,
                load_to_mean_refresh_us=statistics.fmean(refreshed.values()),
                load_to_refresh_us=max(refreshed.values()), **refreshed)


def timing(events, tasks, waits):
    """The private profiler finalizes on the first successful readiness check."""
    submit, *polls, finalize = events
    require(submit["name"] == "engine.submit" and finalize["name"] == "engine.finalize"
            and polls and all(e["name"] == "engine.poll" for e in polls), "Incomplete readiness sequence")

    def end(e):
        return e["ts"] + e["dur"]

    def owner(e):
        # A continuation can be running inside a different base's callback.
        found = [q for q in tasks if q["tid"] == e["tid"] and q["ts"] <= e["ts"]
                 and end(e) <= end(q) + .001]
        require(len(found) == 1, "Missing or ambiguous native callback")
        return found[0]["args"]["ticket"]

    first = owner(submit)
    callback = next(q for q in tasks if q["args"]["ticket"] == first)
    tickets = [owner(p) for p in polls]
    require(len(set([first, *tickets])) == 1 + len(tickets) and owner(finalize) == tickets[-1]
            and all(waits[t]["ts"] >= end(prev) - .001 for t, prev in zip(tickets, [submit, *polls[:-1]])),
            "Expected separate polling callbacks and immediate finalization")
    start = end(submit)
    checks = [p["ts"] - start for p in polls]
    # Use the start of the last miss and end of the successful call. A
    # first-poll hit provides no evidence of how long the resource took.
    lower = checks[-2] if len(checks) > 1 else 0
    upper = end(polls[-1]) - start
    return dict(submitted_us=submit["ts"], submit_us=submit["dur"], finalize_us=finalize["dur"],
                poll_offsets_us=checks, poll_cost_us=sum(p["dur"] for p in polls),
                last_miss_us=lower if len(checks) > 1 else None, ready_observed_us=upper,
                window_us=upper-lower, poll_queue_us=sum(waits[t]["dur"] for t in tickets),
                submit_post_us=waits[first]["ts"], submit_queue_us=waits[first]["dur"],
                callback_to_submit_us=submit["ts"] - callback["ts"])


def trial(folder):
    result, trace = capture(folder)
    require(result["config"]["all_saves"], "Full save coverage required")
    sessions = [json.loads(p.read_text(encoding="utf-8-sig")) for p in folder.glob("*-session.json")]
    require(len(sessions) == len({s["sessionId"] for s in sessions}) ==
            len({(s["pid"], s["processStartFileTime"]) for s in sessions}) == 11,
            "Expected eleven independent game sessions")
    require(all(s["gameVersion"] == result["config"]["runtime"] and
                s["buildIdentity"] == sessions[0]["buildIdentity"] for s in sessions),
            "Inconsistent game or harness build")
    result["config"]["harness"] = sessions[0]["buildIdentity"]
    comparison = json.loads((folder / "comparison.json").read_text(encoding="utf-8-sig"))
    require(len(comparison["checks"]) == 60 and all(c["passed"] for c in comparison["checks"])
            and not comparison["skipped"] and comparison["afterSaveMatches"], "Incomplete appearance checks")
    actors = json.loads((folder / "appearances/active.json").read_text(encoding="utf-8-sig"))["snapshot"]["actors"]
    layers = {f"{a['base']:08X}": len(a["appearance"]["layers"]) for a in actors.values()}
    jobs = result["textures"]
    require(jobs.keys() == {base for base, count in layers.items() if count}, "Missing texture jobs")
    waits = {e["args"]["ticket"]: e for e in trace if e["name"] == "queue.wait"}
    tasks = [e for e in trace if e["name"] == "queue.run"]
    for base, job in jobs.items():
        spans = [e for e in trace if e["name"] in ("engine.submit", "engine.poll", "engine.finalize")
                 and e["args"]["subject"] == int(base, 16)]
        job.update(timing(spans, tasks, waits), layers=layers[base])
    first = min(jobs.values(), key=lambda j: j["submitted_us"])
    stages = {s["name"]: s for s in result.pop("stages")}
    result["metrics"] = dict(
        **load_metrics(trace, first),
        initial_queue_wait_us=first["submit_queue_us"],
        initial_callback_to_submit_us=first["callback_to_submit_us"],
        initial_refresh_us=result["pipeline"]["initial_refresh_us"],
        initial_post_to_submit_us=first["submitted_us"] - first["submit_post_us"],
        handoff_us=result["pipeline"]["handoff_us"],
        composition_us=stages["texture.composition"]["median_us"],
        publication_us=stages["texture.publication"]["median_us"],
        latency_us=stages["texture.latency"]["median_us"],
        burst_us=result["dispatch"]["post_to_finish_us"],
        startup_us=stages["startup.total"]["inclusive_us"],
        save_guard_us=stages["save.suspend"]["inclusive_us"] + stages["save.restore"]["inclusive_us"])
    return result


def summary(values):
    ordered = sorted(values)
    return dict(n=len(ordered), median=statistics.median(ordered), min=ordered[0], max=ordered[-1],
                mean=statistics.fmean(ordered), p95=ordered[math.ceil(.95*len(ordered))-1])


def aggregate(runs, reference=None):
    require(len(runs) >= 2, "At least two trials required")
    first = runs[0]
    group = runs + ([reference] if reference else [])
    for key in ("run", "capture"):
        require(len({r[key] for r in group}) == len(group), "Repeated run or trace")
    require(all(r["dll"] == first["dll"] for r in runs), "Mixed baseline DLLs")
    for r in group:
        require(r["config"] == first["config"] and r["textures"].keys() == first["textures"].keys(),
                "Incompatible machine, inputs, observer or jobs")
    metrics = {k: summary(r["metrics"][k] for r in runs) for k in first["metrics"]}
    jobs = [j for r in runs for j in r["textures"].values()]
    gaps = [b-a for j in jobs for a, b in zip(j["poll_offsets_us"], j["poll_offsets_us"][1:])]
    return dict(schema=1, outcome="measured", trials=runs, reference=reference, metrics=metrics,
                poll_interval_us=summary(gaps) if gaps else None,
                by_base={base: {k: summary(r["textures"][base][k] for r in runs)
                                for k in ("composition_us", "publication_us", "total_us", "polls", "poll_cost_us")}
                         for base in first["textures"]})


def compare_trials(current, baseline):
    before, after = baseline["trials"], current["trials"]
    require(before[0]["config"] == after[0]["config"] and
            before[0]["textures"].keys() == after[0]["textures"].keys(), "Incompatible baseline")
    for key in ("run", "capture"):
        require({r[key] for r in before}.isdisjoint(r[key] for r in after), "Repeated baseline run or trace")
    current["baseline"] = baseline
    current["delta_median_us"] = {k: m["median"] - baseline["metrics"][k]["median"]
                                  for k, m in current["metrics"].items()}


def report(data):
    trials, ref = data["trials"], data["reference"]
    note = " The reference is excluded from the statistics." if ref else ""
    lines = ["# Identity live baseline", "",
             f"{len(trials)} trials with {trials[0]['config']['preset']} and all save types. "
             f"Only the active process is timed.{note}", "",
             "Times are in milliseconds. Each run contributes one value per row. "
             "For fewer than 20 trials the nearest-rank p95 equals the maximum.", "",
             "| Metric | Median | Min | Max | Mean | p95 |" + (" Reference |" if ref else ""),
             "|---|---:|---:|---:|---:|---:|" + ("---:|" if ref else "")]
    for key, stats in data["metrics"].items():
        cells = [f"{stats[k]/1000:.3f}" for k in ("median", "min", "max", "mean", "p95")]
        if ref:
            cells.append(f"{ref['metrics'][key]/1000:.3f}")
        lines.append("| " + " | ".join([METRICS[key], *cells]) + " |")
    if "baseline" in data:
        prior = data["baseline"]
        lines += ["", "## Matched trial sets", "",
                  f"Before ({len(prior['trials'])} trials) and current ({len(trials)} trials) use independent captures. "
                  "Values are medians in ms. Positive changes mean longer waits.", "",
                  "| Metric | Before | Current | Change |", "|---|---:|---:|---:|"]
        for key, delta in data["delta_median_us"].items():
            lines.append(f"| {METRICS[key]} | {prior['metrics'][key]['median']/1000:.3f} | "
                         f"{data['metrics'][key]['median']/1000:.3f} | {delta/1000:+.3f} |")
        lines += ["", "| Set | Run | Opening order | Load to post | Load to submit | Load to all refreshes |",
                  "|---|---|---|---:|---:|---:|"]
        for r in prior["trials"] + trials:
            m = r["metrics"]
            order = sorted(r["textures"], key=lambda base: r["textures"][base]["submitted_us"])
            names = " → ".join(INITIAL[int(b, 16)] for b in order if int(b, 16) in INITIAL)
            label = "Before" if r in prior["trials"] else "Current"
            lines.append(f"| {label} | {r['run']} | {names} | {m['load_to_post_us']/1000:.3f} | "
                         f"{m['load_to_submit_us']/1000:.3f} | {m['load_to_refresh_us']/1000:.3f} |")
    lines += ["", "## Per-template results", "",
              "| Base | Layers | Checks (median) | Composition median (ms) | Range (ms) | Publication median (ms) |",
              "|---|---:|---:|---:|---:|---:|"]
    for base, job in data["by_base"].items():
        comp = job["composition_us"]
        lines.append(f"| {base} | {trials[0]['textures'][base]['layers']} | {job['polls']['median']:g} | "
                     f"{comp['median']/1000:.2f} | {comp['min']/1000:.2f}–{comp['max']/1000:.2f} | "
                     f"{job['publication_us']['median']/1000:.2f} |")
    if gap := data["poll_interval_us"]:
        lines += ["", f"The median interval between consecutive checks was {gap['median']/1000:.2f} ms "
                  f"across {gap['n']} intervals. This excludes the wait for each first check."]
    lines += ["", "## Readiness by submission order", "",
              "Times for checks start when submission returns. A dash means the first check succeeded. "
              "The last miss and first success bound the observed transition if readiness persists. "
              "Queue waits include time while resources load and cannot be added to composition time.", ""]
    for i, run in enumerate(trials + ([ref] if ref else []), 1):
        label = f"Trial {i}" if i <= len(trials) else "Reference"
        lines += [f"### {label} · {run['run']}", "",
                  "| Base | Layers | Checks | First check | Last miss | Success | Poll cost (µs) | Queue wait | Composition | Publication |",
                  "|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|"]
        for base, job in sorted(run["textures"].items(), key=lambda pair: pair[1]["submitted_us"]):
            miss = job["last_miss_us"]
            last = "—" if miss is None else f"{miss/1000:.2f}"
            lines.append(f"| {base} | {job['layers']} | {job['polls']} | {job['poll_offsets_us'][0]/1000:.2f} | "
                         f"{last} | {job['ready_observed_us']/1000:.2f} | {job['poll_cost_us']:.1f} | "
                         f"{job['poll_queue_us']/1000:.2f} | {job['composition_us']/1000:.2f} | "
                         f"{job['publication_us']/1000:.2f} |")
        lines.append("")
    return "\n".join(lines)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("runs", nargs="+", type=Path)
    prior = parser.add_mutually_exclusive_group()
    prior.add_argument("--reference", type=Path)
    prior.add_argument("--baseline", nargs="+", type=Path, help="Rescore and compare an independent set of runs")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    try:
        data = aggregate([trial(path) for path in args.runs], trial(args.reference) if args.reference else None)
        if args.baseline:
            compare_trials(data, aggregate([trial(path) for path in args.baseline]))
        markdown = report(data)
        args.output.mkdir(parents=True, exist_ok=False)
        (args.output / "baseline.json").write_text(json.dumps(data, indent=2, allow_nan=False), encoding="utf8")
        (args.output / "baseline.md").write_text(markdown, encoding="utf8")
    except (OSError, ValueError, KeyError, IndexError, TypeError, struct.error) as exc:
        parser.error(str(exc))
    print(args.output / "baseline.md")


if __name__ == "__main__":
    main()
