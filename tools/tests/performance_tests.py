"""Protocol, comparator and trace regression tests without a game or compiler."""
import json
from pathlib import Path
import tempfile
import unittest

from tools.profiling import scoring
from tools.runtime import performance as live


def fake_trace(pid, hz, start):
    spans = [(name, 0) for name in sorted(live.REQUIRED - {"queue.run", "queue.wait", "texture.publish",
                                                         "engine.submit", "engine.finalize", "engine.poll",
                                                         "apply.clone", "engine.refresh"})]
    spans += [("save.suspend", 0), ("engine.save", 0), ("save.restore", 0)] * 2
    spans += [("apply.template", 0)] * 6
    for ticket, base in enumerate((0x124AD, 0x59A7, 0x5983), 5):
        spans += [(name, dispatch, base) for name, dispatch in (
            ("engine.submit", 0), ("engine.poll", 0), ("engine.finalize", 0),
            ("queue.wait", ticket), ("engine.barrier", 0), ("texture.publish", 0),
            ("queue.run", ticket), ("engine.refresh", 0))]
    pre_burst = len(spans)
    for ticket in range(1, 5):
        spans += [("queue.wait", ticket)] + [("apply.clone", 0), ("engine.refresh", 0)] * 2 + [("queue.run", ticket)]
    data = live.HEADER.pack(b"OSFIDP01", pid, live.LIMIT, hz, max(1, start-10*hz), len(spans), 0)
    for i, (name, ticket, *base) in enumerate(spans, 1):
        task = name == "queue.run"
        # The publication callback contains the idle check and the flag write.
        ts = start + (i-pre_burst-1)*3
        prefix = (6 if ticket >= 5 else 12) if task else 0
        data += live.ENTRY.pack(i, 12, ts-prefix, prefix+2, 0 if name == "queue.wait" else 1,
                                base[0] if base else 0x124AD, 2, name.encode(), ticket)
    return data


class TraceTests(unittest.TestCase):
    def setUp(self):
        self.data = fake_trace(789, 10_000_000, 2000)
        self.meta = dict(pid=789, frequency=10_000_000, burstStart=1999, observed=3000, end=4000,
                         allSaveTypes=True)

    def test_units_and_latency(self):
        rows, trace, _ = live.decode(self.data, self.meta)
        summary = {r["name"]: r for r in live.summarize(rows)}
        self.assertEqual(summary["engine.save"]["count"], 3)
        self.assertEqual(summary["queue.wait"]["self_us"], 0)
        self.assertEqual(summary["queue.wait"]["median_us"], .2)
        self.assertEqual(summary["apply.template"]["count"], 7)
        self.assertAlmostEqual(summary["texture.latency"]["median_us"], 1.7)
        self.assertAlmostEqual(summary["texture.composition"]["median_us"], .8)
        self.assertAlmostEqual(summary["texture.publication"]["median_us"], .9)
        self.assertEqual(trace[0]["dur"], .2)
        self.assertEqual(trace[0]["args"]["self_us"], .1)

    def test_corrupt_trace(self):
        for offset in (0, 8, 12, 16, 32, 36, 40):
            invalid = bytearray(self.data)
            invalid[offset] ^= 1
            with self.subTest(offset=offset), self.assertRaises(ValueError):
                live.decode(invalid, self.meta)
        with self.assertRaises(ValueError):
            live.decode(self.data[:-1], self.meta)

    def test_texture_jobs(self):
        _, _, jobs = live.decode(self.data, self.meta)
        job = jobs["000124AD"]
        self.assertEqual(job["polls"], 1)
        self.assertAlmostEqual(job["total_us"], 1.7)
        self.assertAlmostEqual(job["publication_us"], .9)
        self.assertEqual(job["dispatches"], 1)
        with self.assertRaisesRegex(ValueError, "finalization"):
            live.decode(self.data.replace(b"engine.submit", b"engine.poll\0\0"), self.meta)
        with self.assertRaisesRegex(ValueError, "publication order"):
            live.decode(self.data.replace(b"engine.barrier", b"event.observe\0"), self.meta)
        changed = bytearray(self.data)
        # Move the publishing callback to a different thread than the idle check.
        for i, entry in enumerate(live.ENTRY.iter_unpack(memoryview(changed)[live.HEADER.size:])):
            if entry[-1] == 5:
                changed[live.HEADER.size + i * live.ENTRY.size + 4] = 13
        with self.assertRaisesRegex(ValueError, "later callback"):
            live.decode(changed, self.meta)

    def test_serial_texture_handoffs(self):
        _, trace, _ = live.decode(self.data, self.meta)
        metrics = live.pipeline_metrics(trace)
        self.assertAlmostEqual(metrics["initial_refresh_us"], 7.1)
        self.assertAlmostEqual(metrics["handoff_us"], 1.4)
        self.assertEqual(metrics["refreshes_during_wait"], 0)
        refresh = next(e for e in trace if e["name"] == "engine.refresh")
        refresh["ts"] += .6
        self.assertEqual(live.pipeline_metrics(trace)["refreshes_during_wait"], 1)
        refresh["ts"] -= 2
        with self.assertRaisesRegex(ValueError, "Refresh before publication"):
            live.pipeline_metrics(trace)
        # A premature submission may be committed after the earlier publication.
        changed = bytearray(self.data)
        for i, entry in enumerate(live.ENTRY.iter_unpack(memoryview(changed)[live.HEADER.size:])):
            if entry[5] == 0x59A7 and entry[7].startswith(b"engine.submit"):
                live.ENTRY.pack_into(changed, live.HEADER.size+i*live.ENTRY.size,
                                     *entry[:2], entry[2]-9, *entry[3:])
        with self.assertRaisesRegex(ValueError, "overlapping texture jobs"):
            live.decode(changed, self.meta)

    def test_burst_counts_refreshes_per_dispatch(self):
        _, trace, _ = live.decode(self.data, self.meta)
        summary = live.dispatch_metrics(trace)
        self.assertEqual(summary["posts"], 4)
        self.assertEqual(summary["refreshes"], 8)
        self.assertEqual(summary["max_refreshes_per_post"], 2)
        self.assertAlmostEqual(summary["post_to_finish_us"], 7.1)
        self.assertAlmostEqual(summary["callbacks_us"], 5.6)
        self.assertAlmostEqual(summary["queue_wait_us"], .8)
        self.assertAlmostEqual(summary["between_posts_us"], .3)
        next(r for r in reversed(trace) if r["name"] == "engine.refresh")["tid"] = 19
        with self.assertRaisesRegex(ValueError, "eight clone refreshes"):
            live.dispatch_metrics(trace)

    def test_missing_and_mismatched_tasks(self):
        for old, new in ((b"engine.save", b"queue.pump\0"), (b"queue.run", b"queue.foo"),
                         (b"queue.wait", b"queue.drop"), (b"texture.publish", b"startup.read_pa")):
            with self.subTest(old=old), self.assertRaises(ValueError):
                live.decode(self.data.replace(old, new), self.meta)
        with self.assertRaisesRegex(ValueError, "burst"):
            live.decode(self.data, dict(self.meta, burstStart=2999))


class ScoreTests(unittest.TestCase):
    def setUp(self):
        root = tempfile.TemporaryDirectory()
        self.addCleanup(root.cleanup)
        self.base, self.after = Path(root.name) / "base", Path(root.name) / "after"
        self.fixture(self.base)
        self.fixture(self.after)

    def fixture(self, folder, ns=10000, allocs=2, **config):
        folder.mkdir(exist_ok=True)
        events = [dict(type="start", version=2, compiler=1900, iterator_debug=0, core=4,
                       rounds=13, warmup=2, target_ns=200000)]
        for name, units in scoring.CASES.items():
            events.append(dict(type="case", id=name, units=units, batch=2, allocations=allocs, bytes=96))
        for i in range(13):
            for name in scoring.CASES:
                events.append(dict(type="sample", id=name, round=i, ns=ns if i != 12 else ns*2))
        events.append(dict(type="end", cases=len(scoring.CASES)))
        raw = folder / "events.jsonl"
        raw.write_text("".join(json.dumps(event) + "\n" for event in events))
        cfg = dict(suite="quick", mode="releasedbg", machine="one", core=4, cpu="cpu", arch="x64",
                   os="windows", fixtures="data", harness="a", dependency="b")
        cfg.update(config)
        meta = dict(schema=2, run=folder.name, config=cfg, cleanup="complete", capture=scoring.digest(raw),
                    source="code", binary="exe", revision="abc")
        (folder / "manifest.json").write_text(json.dumps(meta))

    def test_rounds_and_units(self):
        result = scoring.score(self.after, self.base, True)
        self.assertEqual(result["outcome"], "passed")
        self.assertEqual(len(result["cases"]), 50)
        self.assertEqual(result["cases"][0]["median_us"], 5)
        self.assertEqual(result["cases"][0]["p95_us"], 10)
        self.assertFalse(result["flagged"])
        self.assertFalse(result["noise"])

    def test_thresholds_and_gate(self):
        self.fixture(self.after, ns=14500, allocs=3)
        self.assertEqual(scoring.score(self.after, self.base)["outcome"], "passed")
        result = scoring.score(self.after, self.base, True)
        self.assertEqual(result["outcome"], "failed")
        self.assertEqual(result["cases"][0]["flags"], ["median", "p95", "allocations"])
        self.fixture(self.base, ns=100)
        self.fixture(self.after, ns=200)
        self.assertFalse(scoring.score(self.after, self.base)["flagged"])

    def test_full_rejects_partial_trials_and_marks_outlier(self):
        raw = self.base / "events.jsonl"
        quick = [json.loads(line) for line in raw.read_text().splitlines()]
        quick[0].update(rounds=61, warmup=5, target_ns=1000000)
        header = quick[:1+len(scoring.CASES)]
        first = [r for r in quick if r.get("round") == 0]

        def trial(ns):
            rows = [dict(r, round=i, ns=ns) for i in range(61) for r in first]
            return "".join(json.dumps(event) + "\n" for event in header + rows + quick[-1:])

        raw.write_text(trial(10000) + trial(11000) + trial(90000))
        config, cases = scoring.decode(raw, "full")
        self.assertEqual(config["trials"], 3)
        row = cases["startup.discover"]
        self.assertEqual(row["samples"], 183)
        self.assertEqual(row["median_us"], 5.5)
        self.assertTrue(row["noise"])
        self.assertEqual(row["max_us"], 45)
        raw.write_text(trial(10000))
        with self.assertRaises((KeyError, ValueError)):
            scoring.decode(raw, "full")

    def test_incompatible_runs(self):
        for field in ("mode", "fixtures", "machine", "core", "harness", "dependency"):
            self.fixture(self.after, **{field: "other"})
            with self.subTest(field=field), self.assertRaises(ValueError):
                scoring.score(self.after, self.base)
        with self.assertRaisesRegex(ValueError, "same capture"):
            scoring.score(self.base, self.base)

    def test_tampered_or_incomplete_samples(self):
        raw = self.after / "events.jsonl"
        raw.write_text(raw.read_text().replace('"round": 1,', '"round": 0,', 1))
        with self.assertRaisesRegex(ValueError, "digest"):
            scoring.score(self.after)
        with self.assertRaisesRegex(ValueError, "duplicate"):
            scoring.decode(raw, "quick")

    def test_noisy_tail(self):
        row = scoring.statistics([1, 3, 4, 5, 100])
        self.assertEqual(row["median_us"], 4)
        self.assertEqual(row["mad_us"], 1)
        self.assertGreater(row["mad_us"], row["median_us"] * scoring.LIMITS["mad_ratio"])
