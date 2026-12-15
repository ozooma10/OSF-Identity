"""Protocol, comparator and trace regression tests without a game or compiler."""
import json
from pathlib import Path
import tempfile
import unittest

from tools.profiling import scoring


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
