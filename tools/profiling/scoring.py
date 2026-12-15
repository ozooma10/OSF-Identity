"""Offline protocol and comparison. No game, Git or compiler required for replay."""
import hashlib
import json
import math
from pathlib import Path
import statistics as stats

SIZES = (8, 64, 256, 1024)
SCALED = ("select.unique", "select.shadowed", "spawn.shared", "spawn.distinct",
          "event.duplicate_tail", "queue.idle", "queue.take_drop", "recovery.retry", "reload.rebind", "save.roundtrip")
SINGLE = {"event.duplicate_tail", "queue.idle", "queue.take_drop"}
CASES = {"startup.discover": 18, "startup.read_parse": 18, "parse.npc": 6, "reject.npc": 6,
         "parse.json": 12, "reject.json": 12, "event.completed": 1, "event.miss": 1,
         "queue.poll": 1, "recovery.refused": 1}
CASES.update({f"{name}.{n}": 1 if name in SINGLE else n
              for name in SCALED for n in SIZES})
LIMITS = {"median_ratio": 1.20, "median_floor_us": .5, "p95_ratio": 1.30, "p95_floor_us": 1.,
          "allocation_ratio": 1.05, "mad_ratio": .10}
PROTOCOL = {"quick": (13, 2, 200000), "full": (61, 5, 1000000)}
TRIALS = {"quick": 1, "full": 3}


def require(condition, message):
    if not condition:
        raise ValueError(message)


def digest(file):
    return hashlib.sha256(Path(file).read_bytes()).hexdigest()


def positive(n, lower=1):
    return type(n) is int and lower <= n < 2**63


def statistics(values):
    ordered = sorted(values)
    mid = stats.median(ordered)
    return dict(mean_us=stats.fmean(ordered), median_us=mid,
                p95_us=ordered[math.ceil(.95 * len(ordered)) - 1], max_us=ordered[-1],
                mad_us=stats.median(abs(t - mid) for t in ordered))


def trial(stream, mode):
    header = json.loads(next(stream, "{}"))
    rounds, warmup, target = PROTOCOL[mode]
    require(header["type"] == "start" and header["version"] == 2 and positive(header["compiler"]) and
            header["iterator_debug"] == 0 and
            (header["rounds"], header["warmup"], header["target_ns"]) == (rounds, warmup, target),
            "Wrong measurement protocol or compiler mode")
    cases = {}
    for _ in CASES:
        row = json.loads(next(stream, "{}"))
        name = row["id"]
        require(row["type"] == "case" and name in CASES and name not in cases and
                row["units"] == CASES[name] and positive(row["units"]) and positive(row["batch"]) and
                row["batch"] <= 1048576 and positive(row["allocations"], 0) and positive(row["bytes"], 0),
                f"Invalid or duplicate case {name}")
        cases[name] = {k: row[k] for k in ("id", "units", "batch", "allocations", "bytes")}
    samples = {name: [] for name in cases}
    for index in range(rounds):
        for _ in CASES:
            row = json.loads(next(stream, "{}"))
            name = row["id"]
            require(row["type"] == "sample" and name in samples and positive(row["ns"]) and
                    positive(row["round"], 0) and row["round"] == len(samples[name]) == index,
                    f"Missing, duplicate or invalid sample {name} in round {index}")
            samples[name].append(row["ns"] / (1000 * cases[name]["batch"]))
    require(json.loads(next(stream, "{}")) == {"type": "end", "cases": len(CASES)},
            "Incomplete measurements")
    for name, row in cases.items():
        row.update(statistics(samples[name]))
        row["per_unit_us"] = row["median_us"] / row["units"]
        row["samples"] = rounds
        row["noise"] = row["mad_us"] > LIMITS["mad_ratio"] * row["median_us"]
    return header, cases


def decode(path, mode):
    with path.open(encoding="utf8") as stream:
        trials = [trial(stream, mode) for _ in range(TRIALS[mode])]
        require(not stream.read().strip(), "Trailing measurements")
    header = trials[0][0]
    require(all(h == header for h, _ in trials), "Build or protocol changed between trials")
    result = {}
    for name in CASES:
        rows = [cases[name] for _, cases in trials]
        require(len({(r["allocations"], r["bytes"]) for r in rows}) == 1,
                f"Unstable allocation counts in {name}")
        row = result[name] = rows[0].copy()
        keys = ("batch", "median_us", "p95_us", "mad_us", "mean_us", "max_us")
        row["trials"] = [{key: r[key] for key in keys} for r in rows]
        for key in keys:
            fn = {"mean_us": stats.fmean, "max_us": max}.get(key, stats.median)
            row[key] = fn(r[key] for r in rows)
        row["per_unit_us"] = row["median_us"] / row["units"]
        row["samples"] *= len(rows)
        row["noise"] = any(r["noise"] for r in rows) or any(
            max(r[k] for r in rows) > ratio * min(r[k] for r in rows)
            for k, ratio in (("median_us", LIMITS["median_ratio"]), ("p95_us", LIMITS["p95_ratio"])))
    return dict(header, trials=len(trials)), result


def capture(folder):
    meta = json.loads((folder / "manifest.json").read_text(encoding="utf8"))
    require(meta["schema"] == 2 and meta["config"]["mode"] == "releasedbg" and
            meta["config"]["suite"] in PROTOCOL and meta["cleanup"] == "complete" and
            all(meta["config"][k] for k in ("machine", "cpu", "os", "arch", "fixtures", "harness", "dependency"))
            and all(meta.get(k) for k in ("run", "source", "binary", "revision")), "Incomplete run identity")
    path = folder / "events.jsonl"
    require(digest(path) == meta["capture"], "Raw capture digest mismatch")
    header, rows = decode(path, meta["config"]["suite"])
    require(type(header["core"]) is int and -1 <= header["core"] < 64 and
            header["core"] == meta["config"]["core"], "Affinity mismatch")
    return meta, header, rows


def compare(current, baseline):
    for name, row in current.items():
        ref = baseline[name]
        flags = []
        for stat in ("median", "p95"):
            key = stat + "_us"
            ratio = row[key] / ref[key]
            row["before_" + key] = ref[key]
            row[stat + "_pct"] = 100 * (ratio - 1)
            if ratio > LIMITS[stat + "_ratio"] and row[key] - ref[key] > LIMITS[stat + "_floor_us"]:
                flags.append(stat)
        for key in ("allocations", "bytes"):
            row[key + "_delta"] = row[key] - ref[key]
            if row[key] > ref[key] * LIMITS["allocation_ratio"]:
                flags.append(key)
        row["flags"] = flags
        row["noisy_baseline"] = ref["noise"]


def score(folder, baseline=None, strict=False):
    meta, header, rows = capture(folder)
    before = None
    if baseline is not None:
        before, other, reference = capture(baseline)
        mismatch = sorted(k for k in meta["config"].keys() | before["config"].keys()
                          if meta["config"].get(k) != before["config"].get(k))
        require(not mismatch and other == header, f"Incompatible baseline ({', '.join(mismatch) or 'compiler/protocol'})")
        require(meta["run"] != before["run"], "The candidate and baseline are the same capture")
        compare(rows, reference)
    require(not strict or before is not None, "Strict mode requires a baseline")
    flagged = [r["id"] for r in rows.values() if r.get("flags")]
    scales = []
    for family in SCALED:
        small, large = (rows[f"{family}.{n}"] for n in (SIZES[0], SIZES[-1]))
        scales.append(dict(family=family, factor=large["per_unit_us"] / small["per_unit_us"],
                           first=small["per_unit_us"], last=large["per_unit_us"]))
    return dict(outcome="failed" if strict and flagged else "passed", run=meta, baseline=before,
                strict=strict, limits=LIMITS, protocol=header, flagged=flagged,
                noise=[r["id"] for r in rows.values() if r["noise"]],
                cases=sorted(rows.values(), key=lambda row: -row["median_us"]),
                scaling=sorted(scales, key=lambda row: -row["factor"]))
