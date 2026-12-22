"""Run the isolated Windows benchmark or rescore a previous capture."""
import argparse
from datetime import datetime, timezone
import csv
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import shutil
import socket
import subprocess
import sys

from scoring import digest, require, score, TRIALS

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
OUT = ROOT / "build/profiling"
BASES = OUT / "baselines"
RAW = ("manifest.json", "events.jsonl")


def write(path, data):
    path.write_text(json.dumps(data, indent=2, allow_nan=False) + "\n", encoding="utf8")


def hash_files(files):
    return hashlib.sha256(json.dumps({f.relative_to(ROOT).as_posix(): digest(f)
                                      for f in sorted(files) if f.is_file()}, sort_keys=True).encode()).hexdigest()


def git(*args):
    return subprocess.check_output(["git", *args], cwd=ROOT, text=True).strip()


def build(dest, profile):
    env = dict(os.environ, XSE_SF_MODS_PATH=str(OUT / "private"), _MSPDBSRV_ENDPOINT_=f"IdentityBench-{os.getpid()}")
    env.pop("XSE_SF_GAME_PATH", None)
    # Keep the regular build mode. Only the two non-installing targets are built.
    config = ROOT / ".xmake/windows/x64/xmake.conf"
    old = config.read_text(encoding="utf8") if config.exists() else ""
    mode = re.search(r'(?m)^\s*mode = "(\w+)"', old)
    prior = mode[1] if mode else "debug"
    require(prior in ("debug", "releasedbg") and not re.search(r"(test_fixtures|recovery_tests) = true", old),
            "Use the ordinary debug or releasedbg configuration with fixtures and injections off")
    with (dest / "build.log").open("w", encoding="utf8") as log:
        def xmake(*params):
            print("xmake", *params, file=log, flush=True)
            subprocess.run(["xmake", *params], cwd=ROOT, env=env, check=True, stdout=log,
                           stderr=subprocess.STDOUT, timeout=600)

        try:
            xmake("f", "-m", "releasedbg", "-y", "--test_fixtures=n", "--recovery_tests=n")
            xmake("build", "identity-bench")
            if profile:
                xmake("build", "identity-profile")
                xmake("build", "identity-trace-check")
        finally:
            if prior != "releasedbg":
                xmake("f", "-m", prior, "-y", "--test_fixtures=n", "--recovery_tests=n")


def capture(dest, args):
    suite = "quick" if args.quick else "full"
    core = args.core if args.core is not None else -1
    exe = ROOT / "build/windows/x64/releasedbg/identity-bench.exe"
    print(f"Building {suite} benchmark in releasedbg", flush=True)
    build(dest, args.build_profile)
    fixture = ROOT / "fixtures/osf-identity/Packs"
    sources = [*ROOT.glob("src/**/*.cpp"), *ROOT.glob("src/**/*.h"), *ROOT.glob("sdk/**/*.h"),
               ROOT / "xmake.lua", HERE / "Trace.h", HERE / "Trace.cpp"]
    cfg = dict(machine=hashlib.sha256(socket.gethostname().encode()).hexdigest()[:16],
               cpu=platform.processor(), os=platform.platform(), arch=platform.machine(), core=core,
               mode="releasedbg", suite=suite, fixtures=hash_files(fixture.rglob("*")),
               harness=digest(HERE / "Benchmark.cpp"), dependency=git("rev-parse", "HEAD:lib/commonlibsf"),
               logical_cpus=os.cpu_count())
    meta = dict(schema=2, config=cfg, run=dest.name, revision=git("rev-parse", "HEAD"),
                dirty=bool(git("status", "--porcelain")), source=hash_files(sources),
                binary=digest(exe), scorer=digest(HERE / "scoring.py"), cleanup="complete")
    if args.build_profile:
        dll = ROOT / "build/identity-profile/OSF Identity.dll"
        probe = exe.with_name("identity-trace-check.exe")
        check = json.loads(subprocess.check_output([probe], cwd=ROOT, timeout=15))
        meta["profile"] = digest(dll).upper()
        write(dest / "profile-build.json", dict(dll=meta["profile"], source=meta["source"],
                                                 revision=meta["revision"], calibration=check))
        print(f"Empty trace scope median  {check['empty_scope_ns']:.1f} ns (standalone)")
        print(f"Private profiling DLL SHA-256  {meta['profile']}")
    events = dest / "events.jsonl"
    print("Measuring fixture loads, selection, scheduling and saves", flush=True)
    with events.open("wb") as stdout, (dest / "stderr.log").open("wb") as stderr:
        for i in range(TRIALS[suite]):
            print(f"Trial {i + 1} of {TRIALS[suite]}", flush=True)
            subprocess.run([exe, suite, str(core)], cwd=ROOT, stdout=stdout, stderr=stderr, timeout=300, check=True)
    require(cfg["fixtures"] == hash_files(fixture.rglob("*")) and digest(exe) == meta["binary"] and
            hash_files(sources) == meta["source"], "Inputs changed during measurement")
    meta["capture"] = digest(events)
    write(dest / "manifest.json", meta)


def label(value):
    require(re.fullmatch(r"[a-zA-Z0-9][a-zA-Z0-9_-]{0,63}", value), "Invalid baseline name")
    return BASES / value


def locate(value):
    p = Path(value)
    return p.resolve() if p.is_dir() else label(value)


def report(dest, data):
    rows = data["cases"]
    with (dest / "cases.csv").open("w", newline="", encoding="utf8") as stream:
        writer = csv.DictWriter(stream, fieldnames=[k for k in rows[0] if k != "trials"], extrasaction="ignore")
        writer.writeheader()
        writer.writerows(rows)
    md = ["# Identity CPU benchmark", "", f"**{data['outcome'].upper()}** · {data['run']['run']} · "
          f"{len(rows)} cases · {data['protocol']['trials']} trial(s) × {data['protocol']['rounds']} measured rounds",
          "", "[Interactive report](index.html) · [Measurements](cases.csv) · [Capture](events.jsonl)",
          "", "Timing is elapsed time per workload in µs. Per-unit costs divide the median by the item count. "
          "Duplicate and queue probes measure one operation at the indicated size. "
          "Median and p95 are medians of trial statistics. See result.json for each trial.",
          "", f"Comparison flags — {', '.join(data['flagged']) or 'none'}",
          f"\nHigh variability — {', '.join(data['noise']) or 'none'}",
          f"\nBaseline variability — {', '.join(r['id'] for r in rows if r.get('noisy_baseline')) or 'none'}", "",
          "| Case | Median | Mean | p95 | Max | Per unit | Allocs | Bytes | Median Δ | Flags |",
          "|---|---:|---:|---:|---:|---:|---:|---:|---:|---|"]
    for row in rows:
        delta = f"{row['median_pct']:+.1f}%" if data["baseline"] else "—"
        md.append(f"| {row['id']} | {row['median_us']:.3f} | {row['mean_us']:.3f} | {row['p95_us']:.3f} | "
                  f"{row['max_us']:.3f} | {row['per_unit_us']:.4f} | {row['allocations']} | {row['bytes']} | "
                  f"{delta} | {', '.join(row.get('flags', []))} |")
    md.extend(["", "## Per-unit growth from 8 to 1,024", ""])
    md.extend(f"- {s['family']} — {s['factor']:.2f}×" for s in data["scaling"])
    (dest / "report.md").write_text("\n".join(md) + "\n", encoding="utf8")
    template = (HERE / "report.html").read_text(encoding="utf8")
    (dest / "index.html").write_text(template.replace("__RESULT__", json.dumps(data).replace("<", "\\u003c")),
                                      encoding="utf8")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--save")
    ap.add_argument("--compare")
    ap.add_argument("--replay")
    ap.add_argument("--core", type=int)
    for name in ("quick", "strict", "build-profile"):
        ap.add_argument("--" + name, action="store_true")
    args = ap.parse_args()
    stamp = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%S.%fZ")
    dest = OUT / ("replay" if args.replay else "runs") / stamp
    dest.mkdir(parents=True)
    print(f"Artifacts  {dest}", flush=True)
    try:
        require(not args.replay or not (args.quick or args.build_profile or args.core is not None or args.save),
                "Replay cannot change the capture settings or create a baseline")
        require(not args.strict or args.compare, "A regression gate needs a baseline")
        require(not (args.compare and args.save), "Record and compare baselines in separate runs")
        require(args.core is None or -1 <= args.core < 64, "Invalid processor number")
        if args.save:
            require(not label(args.save).exists(), "Choose a new baseline name to preserve the old capture")
        before = locate(args.compare) if args.compare else None
        if before:
            require(before.is_dir(), "Baseline directory missing")
        for name in ("scoring.py", "bench.py", "report.html"):
            shutil.copyfile(HERE / name, dest / name)
        if args.replay:
            original = locate(args.replay)
            for name in RAW:
                shutil.copyfile(original / name, dest / name)
        else:
            capture(dest, args)
        if before:
            ref = dest / "baseline"
            ref.mkdir()
            for name in RAW:
                shutil.copyfile(before / name, ref / name)
            before = ref
        result = score(dest, before, args.strict)
        result["scorer"] = digest(HERE / "scoring.py")
        result["replay"] = bool(args.replay)
        report(dest, result)
        write(dest / "result.json", result)
        if args.save:
            target = label(args.save)
            target.mkdir(parents=True)
            for name in RAW:
                shutil.copyfile(dest / name, target / name)
        noisy = sum(bool(r["noise"] or r.get("noisy_baseline")) for r in result["cases"])
        print(f"{len(result['cases'])} cases | {len(result['flagged'])} regression flags | {noisy} noisy")
        for row in result["cases"][:6]:
            print(f"{row['id']:28} median {row['median_us']:10.2f} us   p95 {row['p95_us']:10.2f} us")
        print(f"Report  {dest / 'index.html'}")
        return int(result["outcome"] == "failed")
    except (OSError, ValueError, TypeError, KeyError, subprocess.SubprocessError) as exc:
        write(dest / "result.json", dict(outcome="blocked", error=str(exc)))
        (dest / "report.md").write_text("# Incomplete benchmark\n\n" + str(exc) + "\n", encoding="utf8")
        print(f"Blocked — {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
