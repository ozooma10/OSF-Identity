"""Protocol, comparator and trace regression tests without a game or compiler."""
import json
from pathlib import Path
import tempfile
import unittest

from tools.profiling import live_baseline, scoring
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


class LiveBaselineTests(unittest.TestCase):
    def test_dispatch_clock_uses_the_completion_that_released_work(self):
        def event(name, ts, base, generation=2):
            return dict(name=name, ts=ts, dur=1, args=dict(subject=base, generation=generation))

        trace = [event("world.transition", 10, 2, 1), event("world.transition", 60, 2),
                 event("engine.submit", 90, 0x124AD), event("engine.refresh", 105, 0x124AD),
                 event("engine.refresh", 110, 0x59A7), event("engine.refresh", 130, 0x5983),
                 event("engine.refresh", 200, 0x124AD)]
        first = {"submit_post_us": 15}
        metrics = live_baseline.load_metrics(trace, first)
        self.assertEqual(metrics["load_to_post_us"], 5)
        self.assertEqual(metrics["load_to_submit_us"], 80)
        self.assertEqual(metrics["load_to_refresh_us"], 121)
        self.assertEqual(metrics["refresh_000124AD_us"], 96)
        self.assertEqual(metrics["load_to_mean_refresh_us"], 106)
        with self.assertRaisesRegex(ValueError, "completion"):
            live_baseline.load_metrics(trace[1:], first)
        with self.assertRaisesRegex(ValueError, "Incomplete"):
            live_baseline.load_metrics(trace[:-2], first)

    def test_poll_windows(self):
        def event(name, start, duration=1, ticket=0):
            return dict(name=name, tid=12, ts=start, dur=duration, args={"ticket": ticket})

        tasks = [event("queue.run", t, 8, i) for i, t in enumerate((0, 20, 40))]
        waits = {i: event("queue.wait", t, 3, i) for i, t in enumerate((-4, 16, 36))}
        steps = [event("engine.submit", 2), event("engine.poll", 21),
                 event("engine.poll", 41), event("engine.finalize", 43)]
        job = live_baseline.timing(steps, tasks, waits)
        self.assertEqual(job["poll_offsets_us"], [18, 38])
        self.assertEqual(job["last_miss_us"], 18)
        self.assertEqual(job["ready_observed_us"], 39)
        self.assertEqual(job["poll_queue_us"], 6)
        self.assertEqual(job["poll_cost_us"], 2)
        self.assertEqual(job["submit_queue_us"], 3)
        self.assertEqual(job["callback_to_submit_us"], 2)
        hit = live_baseline.timing([steps[0], *steps[2:]], tasks, waits)
        self.assertIsNone(hit["last_miss_us"])
        self.assertEqual(hit["window_us"], 39)
        with self.assertRaisesRegex(ValueError, "callback"):
            live_baseline.timing(steps, tasks[1:], waits)
        steps[1]["ts"] = 5
        with self.assertRaisesRegex(ValueError, "separate polling"):
            live_baseline.timing(steps, tasks, waits)

    def test_matched_trials(self):
        def sample(name, us):
            return dict(run=name, capture=name, dll="abc", config={"preset": "Stella"},
                        metrics=dict(initial_refresh_us=us, load_to_post_us=2,
                                     load_to_submit_us=5, load_to_refresh_us=5 + us), textures={})

        a, b, ref = sample("a", 10), sample("b", 20), sample("ref", 100)
        data = live_baseline.aggregate([a, b], ref)
        self.assertEqual(data["metrics"]["initial_refresh_us"]["median"], 15)
        self.assertIn("Reference", live_baseline.report(data))
        data = live_baseline.aggregate([a, b])
        before = live_baseline.aggregate([dict(sample("c", 30), dll="old"), dict(sample("d", 50), dll="old")])
        live_baseline.compare_trials(data, before)
        self.assertEqual(data["delta_median_us"]["initial_refresh_us"], -25)
        report = live_baseline.report(data)
        self.assertIn("| Initial refresh | 0.040 | 0.015 | -0.025 |", report)
        self.assertNotIn("Reference", report)
        with self.assertRaisesRegex(ValueError, "Incompatible baseline"):
            live_baseline.compare_trials(data, live_baseline.aggregate([dict(r, config={}) for r in before["trials"]]))
        with self.assertRaisesRegex(ValueError, "Repeated baseline"):
            live_baseline.compare_trials(data, live_baseline.aggregate([dict(a, run="duplicate"), ref]))
        for invalid in ([a], [a, a], [a, dict(b, capture="a")], [a, dict(b, dll="def")],
                        [a, dict(b, config={})], [a, dict(b, textures={"another": {}})]):
            with self.subTest(invalid=invalid), self.assertRaises(ValueError):
                live_baseline.aggregate(invalid)
        with self.assertRaisesRegex(ValueError, "Repeated"):
            live_baseline.aggregate([a, b], b)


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
