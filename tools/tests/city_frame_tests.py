import unittest
from tools.profiling import city_frames as city, scale
from tools.runtime import city_preset, performance, scale_preset


class CityFrameTests(unittest.TestCase):
    def test_scale_trace_requires_a_complete_publication_and_refresh_per_base(self):
        targets = scale_preset.TARGETS
        spans = [(name, 0, 0) for name in ("startup.total", "startup.scan", "startup.discover",
                 "startup.target", "startup.read_parse", "startup.dependencies", "startup.select",
                 "startup.arm", "apply.morphs", "apply.visuals", "world.transition", "event.set3d",
                 "queue.pump", "queue.pending", "queue.take", "queue.finish")]
        spans += [("apply.template", int(t, 16), 0) for t in targets]
        spans += [("event.observe", int(t, 16), 0) for t in targets]
        for ticket, t in enumerate(targets, 1):
            spans.extend((name, int(t, 16), ticket if name in ("queue.wait", "queue.run") else 0)
                         for name in ("engine.submit", "engine.poll", "engine.finalize", "queue.wait",
                                      "engine.barrier", "texture.publish", "queue.run", "apply.clone", "engine.refresh"))

        def measure(items):
            raw = performance.HEADER.pack(b"OSFIDP01", 42, performance.LIMIT, 1000, 1, len(items), 0)
            for i, (name, base, ticket) in enumerate(items, 1):
                offset = 6 if name == "queue.run" else 0
                raw += performance.ENTRY.pack(i, 10, i*3-offset, offset+1, 1, base, 1, name.encode(), ticket)
            meta = dict(frequency=1000, windows=[{}, dict(start=95, end=10095)], traceEnd=11000)
            return scale.timings(raw, meta, dict(pid=42), dict.fromkeys(targets, 10))

        self.assertEqual(measure(spans)["seen_by_first_publish"], 16)
        with self.assertRaisesRegex(ValueError, "Missing engine.refresh"):
            measure(spans[:-1])
        with self.assertRaisesRegex(ValueError, "Incomplete scale"):
            measure(spans[:-9])

    def test_independent_faces_require_unique_texture_inputs_and_correct_sources(self):
        actors = {}
        for i, target in enumerate(scale_preset.TARGETS, 1):
            appearance = dict(faceSource=int(target, 16), generatedFace=True, layers=[dict(name=str(i))])
            actors[f"{target}/{i:08X}"] = dict(ref=i, base=i+100, loaded=True, appearance=appearance)
        scene = dict(cell=city.CELL, actors=actors)
        self.assertEqual(len(scale_preset.actors(scene, True)), 16)
        with self.assertRaises(ValueError):
            scale_preset.actors(scene, False)
        first, second = list(actors.values())[:2]
        first["appearance"]["layers"] = second["appearance"]["layers"]
        with self.assertRaisesRegex(ValueError, "texture inputs"):
            scale_preset.actors(scene, True)
        first["appearance"]["faceSource"] = second["appearance"]["faceSource"]
        with self.assertRaisesRegex(ValueError, "Unexpected actor"):
            scale_preset.actors(scene, True)

    def test_spawn_detail_is_a_subset_of_the_measured_frames(self):
        windows = scale.frame_stats({"spawn": [(0.3, 15), (1.5, 34), (1.51, 70)]})
        self.assertEqual(windows["burst"]["max_ms"], 34)
        self.assertEqual(windows["spawn"]["max_ms"], 70)

    def test_profile_frames_are_excluded_from_release_comparison(self):
        runs = []
        for mode, ms in [("ScaleEmpty", 10), ("ScaleActive", 11), ("ScaleTrace", 50)] * 2:
            i = len(runs)
            runs.append(dict(run=i, session=i, trace=i, condition=mode, config={},
                             dll="private" if mode == "ScaleTrace" else "release",
                             windows=scale.frame_stats({key: [(0, ms)] for key in city.WINDOWS})))
        result = scale.summarize(runs)
        self.assertEqual(result["windows"]["spawn"]["changes"]["mean_ms"]["delta"], 1)
        self.assertNotIn("ScaleTrace", result["windows"]["spawn"])
        with self.assertRaisesRegex(ValueError, "complete blocks"):
            scale.summarize(runs[:-1])
        runs[-1]["dll"] = "release"
        with self.assertRaisesRegex(ValueError, "separate profiling"):
            scale.summarize(runs)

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
