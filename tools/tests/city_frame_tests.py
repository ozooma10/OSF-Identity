import unittest
from tools.profiling import city_frames as city
from tools.runtime import city_preset


class CityFrameTests(unittest.TestCase):
    def test_vanilla_exports_every_part_and_preserves_tints(self):
        face = dict(hairSource="Starfield.esm|AB", headParts=[1, 0xAB, 3], skinTone=1, teeth="",
                    eyes="Iron", facialColor="", hairColor="Grey", brows="", jewelry="",
                    body=[], shapes={}, groups={}, bones={}, weights=[0, .5, .5],
                    layers=[dict(category="Eyes", name="Shade", texture="test.dds", type=1,
                                 intensity=31, color=[1, 2, 3, 4])])
        preset = city_preset.encode(face, "Male")
        self.assertEqual(preset["HeadParts"], ["Starfield.esm|1", "Starfield.esm|AB", "Starfield.esm|3"])
        self.assertEqual(preset["HeadPartData"][0]["Intensity"], 31/128)
        self.assertEqual(preset["HeadPartData"][0]["Color"], dict(r=1, g=2, b=3, a=4))
        with self.assertRaises(ValueError):
            city_preset.encode(dict(face, headParts=[0xAB, 0x01000001]), "Male")

    def test_matched_control_rejects_changed_faces_or_unrelated_assets(self):
        for target in (city.ORIGINAL, city.STELLA):
            modes = (["Off"] if target == city.ORIGINAL else []) + ["Empty", "Vanilla", "On"]
            runs = []
            for mode in modes * 2:
                i = len(runs)
                swap = mode == "Vanilla" or (target == city.STELLA and mode == "On")
                packs = {"Sarah": "Stella", city.crowd_pack(target, "json" if swap else "npc"):
                         mode if swap else "original"}
                config = dict(crowdTemplate=target, packs=packs)
                sample = city.stats([(0, {"Vanilla": 11, "On": 12}.get(mode, 10))])
                runs.append(dict(run=str(i), session=i, trace=i, condition=mode, config=config,
                                 face="changed" if mode == "On" else "original",
                                 windows={name: sample for name in city.WINDOWS}))
            result = city.compare(runs)
            self.assertIn("generated-face", city.report(result))
            changes = result["windows"]["crowded"]["changes"]
            for key in ("Empty → Vanilla", "Vanilla → On"):
                self.assertEqual(changes[key]["mean_ms"]["delta"], 1)
            with self.assertRaisesRegex(ValueError, "appearance"):
                city.compare([dict(r, face="wrong") if r["condition"] == "Vanilla" else r for r in runs])
            runs[-2]["config"]["packs"]["Sarah"] = "changed"
            with self.assertRaisesRegex(ValueError, "Incompatible"):
                city.compare(runs)

    def test_actual_intervals_include_boundary_hitch(self):
        trace = [(t, 0, 0) for t in (900, 980, 1040, 1050, 1060, 1070)]
        sample = city.intervals(trace, 1000, 1060, 1000)
        self.assertEqual(sample, [(.04, 60), (.05, 10), (.06, 10)])
        stats = city.stats(sample)
        self.assertAlmostEqual(stats["fps"], 37.5)
        self.assertEqual((stats["p99_ms"], stats["over_33"], stats["over_50"]), (60, 1, 1))
        for invalid in (trace[:-1], trace[2:], trace[:3] + trace[2:],
                        trace[:2] + [(1040, 1, 0)] + trace[3:]):
            with self.assertRaises(ValueError):
                city.intervals(invalid, 1000, 1060, 1000)

    def test_crowd_requires_real_loaded_actors_and_matching_faces(self):
        actors = [dict(ref=i+1, base=i+100, loaded=True, appearance=dict(
            faceSource=0x124AD, generatedFace=True)) for i in range(24)]
        snapshot = dict(cell=city.CELL, clones=actors)
        self.assertEqual(len(city.crowd(snapshot, True)), 24)
        with self.assertRaisesRegex(ValueError, "appearance"):
            city.crowd(snapshot, False)
        for change in (dict(ref=1), dict(base=100), dict(loaded=False)):
            with self.assertRaisesRegex(ValueError, "crowd"):
                city.crowd(dict(snapshot, clones=[*actors[:-1], dict(actors[-1], **change)]), True)

    def test_matched_pairs_count_each_launch_once(self):
        def run(i, mode, ms, n):
            window = city.stats([(0, ms)] * n)
            return dict(run=str(i), session=i, trace=i, config={"fixture": "seed"}, condition=mode, face=mode,
                        windows={key: window for key in city.WINDOWS})
        a, b, c, d = run(1, "Off", 10, 20), run(2, "On", 12, 15), run(3, "On", 11, 30), run(4, "Off", 11, 20)
        result = city.compare([a, b, c, d])
        w = result["windows"]["crowded"]
        self.assertEqual(w["On"]["mean_ms"], 11.5)
        self.assertEqual(w["On"]["frames"], 45)
        self.assertEqual(w["changes"]["Off → On"]["mean_ms"]["paired_deltas"], [2, 0])
        self.assertTrue(result["flags"])
        self.assertIn("Pair deltas", city.report(result))
        empty = [dict(run(i, "Empty", 10, 15), face="Off") for i in (5, 6)]
        series = city.compare([a, b, c, d, *empty])
        changes = series["windows"]["crowded"]["changes"]
        self.assertEqual(changes["Off → Empty"]["mean_ms"]["delta"], -.5)
        self.assertEqual(changes["Empty → On"]["mean_ms"]["delta"], 1.5)
        self.assertNotIn("Pair deltas", city.report(series))
        with self.assertRaisesRegex(ValueError, "appearance"):
            city.compare([a, b, c, d, *(dict(e, face="On") for e in empty)])
        with self.assertRaisesRegex(ValueError, "equal numbers"):
            city.compare([a, b, c, d, empty[0]])
        for invalid in ([a, b], [a, d, b, c], [a, b, c, a], [a, b, c, dict(d, config={})],
                        [a, b, c, dict(d, trace=1)], [a, b, c, dict(d, face="On")]):
            with self.assertRaises(ValueError):
                city.compare(invalid)
