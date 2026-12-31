import copy
import json
from pathlib import Path
import struct
import tempfile
import unittest

from tools.runtime.compare import PHASES, TARGETS, compare, score, score_sophia
from tools.runtime.compatibility import copy_record, field, score as score_compatibility


def original():
    return dict(
        headParts=[12, 15], hair="Original", hairSource="Starfield.esm|C", eyes="Black", hairColor="Black",
        facialColor="", brows="", jewelry="", teeth="", skinTone=4, weights=[0, .1, .9],
        body=[.3], shapes={"eyes": .01}, bones={"9": -.2}, groups={"12": {"eye": .14}},
        layers=[], faceSource=0, generatedFace=False,
    )


def captures():
    result = {}
    for i, phase in enumerate(PHASES):
        actors = {key: dict(ref=ref, base=base, loaded=bool(ref), scale=100, appearance=original())
                  for key, (ref, base) in TARGETS.items()}
        clone = dict(ref=0xFF000123 + i, base=0xFF000ABC + i, scale=125, loaded=True, appearance=original())
        data = dict(schema=1, phase=phase, run="one", session=str(i), processStart=str(i), sarahPreset="Smoke",
                    observer="A"*64, identity=None if phase in ("baseline", "uninstalled") else "B"*64,
                    fixture=str(min(i, 2))*64, saved=str(i + 1)*64,
                    snapshot=dict(cell=42, actors=actors, clones=[clone]))
        result[phase] = data
        for key, actor in {**actors, "clone": clone}.items():
            if phase != "active" and not (phase == "fallback" and key == "sarah"):
                continue
            face = actor["appearance"]
            face.update(hair="Human_Female_Hair_Faded_Afro", eyes="Blue", generatedFace=True, headParts=[12, 91])
            if key in ("template", "clone"):
                face.update(hair="Human_Male_Hair_Messy_Bob", eyes="Brown",
                            faceSource=0x124AD if key == "clone" else 0)
            elif key == "sarah" and phase == "active":
                face["eyes"] = "Green"
            elif key == "json":
                face["hairColor"] = "Auburn"
            elif key == "noLayers":
                face.update(eyes="Brown", hairColor="Jet")
                continue
            face["layers"] = [dict(category="Lipstick1", name="Lipstick_Soft", texture="lip.dds",
                                   type=1, color=[12, 13, 14, 15], intensity=128 if key in ("template", "clone") else 64)]
            count = 9 if phase == "fallback" else dict(sarah=10, andreja=9, template=15, clone=15, json=12)[key]
            face["layers"].extend(dict(face["layers"][0], category=str(n)) for n in range(1, count))
    return result


class ComparisonTests(unittest.TestCase):
    def test_sophia_reload_checks_absent_base_and_attached_mesh(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            face = original()
            layer = dict(category="test", name="test", texture="", type=0, intensity=128, color=[0]*4)
            face.update(hair="Human_Female_Hair_Messy_Updo", hairSource="Starfield.esm|5B53C",
                        layers=[layer]*7, skinTone=0, generatedFace=True)
            near = dict(cell=0x2BF5F4, actor=dict(ref=0x147954, base=0x147958, loaded=True, appearance=face),
                        head=True, updo=True, mohawk=False, sternBrows=True, simpleBrows=False)
            away = dict(cell=0x33B76A, actor=dict(ref=0, base=0x147958, loaded=False, appearance=face))
            def write(label, sample):
                (root / f"{label}.json").write_text(json.dumps(sample))
            for name in ("first", "same", "return", "reentry"):
                write(name, near)
            write("away", away)
            self.assertEqual(score_sophia(root)["outcome"], "blocked")
            write("left", away)
            self.assertEqual(score_sophia(root)["outcome"], "passed")
            write("away", dict(away, actor=dict(away["actor"], appearance=dict(face, hair="original"))))
            write("return", dict(near, updo=False, mohawk=True))
            result = score_sophia(root)
            self.assertEqual(result["outcome"], "failed")
            self.assertEqual(result["checks"]["away"]["changed"], ["hair"])
            self.assertFalse(result["checks"]["return"]["passed"])

    def setUp(self):
        self.samples = captures()

    def test_remapped_clone_is_valid(self):
        checks = compare(self.samples)
        self.assertEqual(len(checks), 24)
        self.assertTrue(all(c["passed"] for c in checks))

    def test_lifecycle_requires_actual_world_changes_and_matching_actors(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)

            def write(name, sample):
                (root / f"{name}.json").write_text(json.dumps(sample))

            active = self.samples["active"]
            active.update(lifecycle=True, recovery=True, alternate="D"*64, driver="E"*64)
            snap = active["snapshot"]
            snap.update(character=100, timeoutBaseGenerated=False)
            clone = snap["clones"][0]
            pair = dict(snap, clones=[clone, dict(clone, ref=0xFF007777, base=0xFF007778, scale=135)])
            for name, sample in self.samples.items():
                write(name, sample)
            for name in ("after-save", "after-refusal", "quick-one", "quick-two", "returned", "timeout"):
                write(name, snap)
            write("held", dict(snap, clones=[dict(clone, appearance=original())]))
            write("pair", pair)
            write("named-pair", pair)
            write("alternate", dict(snap, character=101))
            write("lodge-clone", pair["clones"][1])
            events = dict(session=active["session"], pair="A"*64,
                          quick=dict(command="qsave", sha256="F"*64, name="Quicksave0_00000000M41_1"),
                          characterSave=dict(command='cgf "Game.RequestAutoSave"', sha256="C"*64,
                                             source="Save4_02345678M42_1", name="Autosave0_00000000M42_2"),
                          recovery=dict(cell=42, away=85, timeoutBase=0x124A4))
            for index, name in enumerate(("start", "refused", "quick-one", "named-pair", "quick-two", "menu", "alternate")):
                events[name] = dict(loads=(1, 1, 2, 3, 4, 4, 5)[index], refusals=int(index > 0),
                                    menus=int(index >= 5), resets=int(index >= 5))
            write("lifecycle", events)
            self.assertEqual(score(root)["outcome"], "passed")
            # First same-process live quickload kept the clone and all morphs
            # intact but restored the on-disk bit on four plugin-owned bases.
            lost = copy.deepcopy(snap)
            for name in ("sarah", "andreja", "json", "noLayers"):
                lost["actors"][name]["appearance"]["generatedFace"] = False
            write("quick-one", lost)
            self.assertEqual(score(root)["outcome"], "failed")
            self.assertFalse(score(root)["lifecycle"]["quick-one"])
            write("quick-one", snap)
            events["quick-one"]["loads"] = 1
            write("lifecycle", events)
            write("alternate", dict(snap, character=100 + 2**32))
            events["characterSave"]["name"] = "Autosave0_00000000M41_2"
            write("lifecycle", events)
            write("timeout", dict(snap, timeoutBaseGenerated=True))
            returned = dict(snap["actors"], sarah=dict(snap["actors"]["sarah"], loaded=False))
            write("returned", dict(snap, actors=returned))
            pair["clones"][1]["scale"] = 125
            write("named-pair", pair)
            result = score(root)
            self.assertEqual(result["outcome"], "failed")
            for key in ("quick-one", "named-pair", "alternate", "timeout", "reentry"):
                self.assertFalse(result["lifecycle"][key])
            (root / "quick-two.json").unlink()
            self.assertEqual(score(root)["outcome"], "blocked")

    def test_retained_clone_even_when_log_reports_empty(self):
        self.samples["removed"]["snapshot"]["clones"][0]["appearance"] = (
            self.samples["active"]["snapshot"]["clones"][0]["appearance"])
        failed = [c for c in compare(self.samples) if not c["passed"]]
        self.assertEqual([(c["phase"], c["target"]) for c in failed], [("removed", "clone")])
        self.assertIn("layers", failed[0]["detail"]["changedFields"])

    def test_no_change_and_wrong_winner_fail(self):
        self.samples["active"]["snapshot"]["actors"]["sarah"]["appearance"] = original()
        self.samples["fallback"]["snapshot"]["actors"]["sarah"]["appearance"]["eyes"] = "Green"
        self.assertEqual(sum(not c["passed"] for c in compare(self.samples)), 2)

    def test_single_nested_change_fails(self):
        self.samples["uninstalled"]["snapshot"]["actors"]["andreja"]["appearance"]["groups"]["12"]["eye"] = .15
        failed = [c for c in compare(self.samples) if not c["passed"]]
        self.assertEqual(failed[0]["detail"]["changedFields"], ["groups"])

    def test_generated_face_bit_alone_fails_restoration(self):
        for phase in ("fallback", "removed", "uninstalled"):
            self.samples[phase]["snapshot"]["actors"]["andreja"]["appearance"]["generatedFace"] = True
        failed = [c for c in compare(self.samples) if not c["passed"]]
        self.assertEqual([c["phase"] for c in failed], ["fallback", "removed", "uninstalled"])
        for row in failed:
            self.assertEqual(row["detail"]["differences"], {"generatedFace": {"before": False, "after": True}})

    def test_all_saves_requires_distinct_processes_and_slots(self):
        slots = self.samples["active"]["extraSaves"] = {
            "quick": dict(name="Quicksave0_test", command="qsave", sha256="C"*64),
            "auto": dict(name="Autosave1_test", command='cgf "Game.RequestAutoSave"', sha256="D"*64),
        }
        for kind, receipt in slots.items():
            for phase in PHASES[2:]:
                key = f"{kind}-{phase}"
                self.samples[key] = dict(self.samples[phase], phase=key, session=key,
                                         processStart=key, fixture=receipt["sha256"])
        results = compare(self.samples, all_saves=True)
        self.assertEqual(len(results), 60)
        self.assertTrue(all(item["passed"] for item in results))
        for mutate in (
            lambda s: s["auto-removed"].update(session=s["quick-removed"]["session"]),
            lambda s: s["quick-uninstalled"].update(processStart=s["active"]["processStart"]),
            lambda s: s["active"]["extraSaves"]["auto"].update(command="save Autosave1_test"),
            lambda s: s["active"]["extraSaves"]["quick"].update(name="Autosave1_test"),
            lambda s: s["active"]["extraSaves"]["quick"].update(sha256=s["active"]["saved"]),
            lambda s: s["auto-fallback"].update(fixture=s["quick-fallback"]["fixture"]),
            lambda s: s["quick-uninstalled"].update(identity=s["active"]["identity"]),
        ):
            sample = copy.deepcopy(self.samples)
            mutate(sample)
            with self.assertRaises(ValueError):
                compare(sample, all_saves=True)

        slots["exit"] = dict(name="Exitsave0_test", command="savequit", sha256="E"*64)
        for phase in PHASES[2:]:
            key = f"exit-{phase}"
            self.samples[key] = dict(self.samples[phase], phase=key, session=key,
                                     processStart=key, fixture=slots["exit"]["sha256"])
        results = compare(self.samples, all_saves=True, exit_save=True)
        self.assertEqual(len(results), 78)
        self.assertTrue(all(item["passed"] for item in results))
        self.samples["exit-removed"]["fixture"] = slots["auto"]["sha256"]
        with self.assertRaisesRegex(ValueError, "wrong save"):
            compare(self.samples, all_saves=True, exit_save=True)

    def test_full_rescore_requires_same_live_flags_after_save(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            for phase, sample in self.samples.items():
                (root / f"{phase}.json").write_text(json.dumps(sample))
            self.assertEqual(score(root)["outcome"], "blocked")
            after = self.samples["active"]["snapshot"]
            path = root / "after-save.json"
            path.write_text(json.dumps(after))
            self.assertEqual(score(root)["outcome"], "passed")
            after["actors"]["sarah"]["appearance"]["generatedFace"] = False
            path.write_text(json.dumps(after))
            result = score(root)
            self.assertEqual(result["outcome"], "failed")
            self.assertFalse(result["afterSaveMatches"])

    def test_missing_layer_and_bad_intensity(self):
        actors = self.samples["active"]["snapshot"]["actors"]
        actors["json"]["appearance"]["layers"].pop()
        actors["sarah"]["appearance"]["layers"][0]["intensity"] = 0
        failed = {c["target"] for c in compare(self.samples) if not c["passed"]}
        self.assertEqual(failed, {"json", "sarah"})

    def test_incomplete_evidence_blocks(self):
        for mutate in (
            lambda s: s.update(fixture="9"*64), lambda s: s.update(observer="F"*64),
            lambda s: s.update(session="0"), lambda s: s.update(run="other"),
            lambda s: s["snapshot"].update(cell=1), lambda s: s["snapshot"]["clones"].clear(),
            lambda s: s["snapshot"]["clones"].append(s["snapshot"]["clones"][0]),
            lambda s: s["snapshot"]["clones"][0].update(scale=100),
            lambda s: s["snapshot"]["actors"]["sarah"].update(loaded=False),
            lambda s: s["snapshot"]["actors"]["andreja"]["appearance"].pop("body"),
            lambda s: s["snapshot"]["actors"]["json"]["appearance"].update(weights=[0, None, 1]),
        ):
            sample = copy.deepcopy(self.samples)
            mutate(sample["removed"])
            with self.assertRaises(ValueError):
                compare(sample)

    def test_skip_is_explicit_and_bad_json_blocks(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            for phase in PHASES[:2]:
                (root / f"{phase}.json").write_text(json.dumps(self.samples[phase]))
            subset = score(root, apply_only=True)
            self.assertEqual(subset["outcome"], "passed")
            self.assertEqual(subset["skipped"], PHASES[2:])
            self.assertEqual(score(root)["outcome"], "blocked")
            (root / "baseline.json").write_text("{")
            self.assertEqual(score(root, apply_only=True)["outcome"], "blocked")


class CompactPluginTests(unittest.TestCase):
    def test_fixture_inherits_human_bindings_and_redirects_extra_parts(self):
        human = struct.pack("<I", 0x347D)
        before, after = field(b"WNAM", bytes(4)), field(b"PTOP", bytes(4))
        race = before + field(b"SAKD", bytes(4)) + field(b"SGNM", b"npc") + after
        self.assertEqual(copy_record(race, b"RACE", 0x800, "Fixture")[24:],
                         before + field(b"RNAM", human) + field(b"SRAC", human) + after)
        with self.assertRaises(ValueError):
            copy_record(race[:-len(after)], b"RACE", 0x800, "Truncated")
        part = field(b"HNAM", struct.pack("<I", 0x78273))
        self.assertEqual(copy_record(part, b"HDPT", 0x810, "Part", extra_parts={0x78273: 0x819})[24:],
                         field(b"HNAM", struct.pack("<I", 0x01000819)))

    def test_compact_records_must_change_and_publish_in_a_distinct_process(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)

            def write(path, data):
                (root / path).parent.mkdir(parents=True, exist_ok=True)
                (root / path).write_text(json.dumps(data), encoding="utf-8")

            write("release.json", dict(dll="A" * 64))
            before = dict(actors={}, cell=10, races={})
            after = copy.deepcopy(before)
            for key, base, path in (
                ("medium", 0xFD021280, "compatibility/IdentityMedium.esm/1280.json"),
                ("small", 0xFE005801, "compatibility/IdentitySmall.esm/801.json"),
                ("lin", 0x5638, "02-vanilla-json/Starfield.esm/00005638.json"),
            ):
                small = key == "small"
                source = "IdentitySmall.esm|810" if small else "Starfield.esm|810"
                before["races"][key] = after["races"][key] = 0xFE005800 if small else 0x347D
                actor = dict(base=base, ref=0xFF000002 if small else 0xFF000001, loaded=True)
                before["actors"][key] = dict(actor, appearance=original())
                face = dict(original(), generatedFace=True, hairSource=source, body=[],
                            headParts=[0xFE005810 if small else 0x810],
                            layers=[dict(texture="example", category="a", name="b", type=1,
                                         intensity=25, color=[0, 0, 0, 0])])
                after["actors"][key] = dict(actor, appearance=face)
                write("packs/" + path, dict(HeadParts=[source], EyeColor="Black", HairColor="Black",
                                            HeadPartData=[dict(Texture="example")]))
            common = dict(run="test", fixture="B" * 64, observer="C" * 64)
            write("appearances/baseline.json", dict(common, snapshot=before, phase="baseline",
                                                    session="one", processStart=1, identity=""))
            initial = copy.deepcopy(before)
            for row in initial["actors"].values():
                row.update(ref=0, loaded=False)
            write("appearances/active-initial.json", initial)
            active = dict(common, snapshot=after, phase="active", session="two", processStart=2, identity="A" * 64)
            write("appearances/active.json", active)
            self.assertTrue(all(score_compatibility(root).values()))
            after["actors"]["small"]["appearance"]["headParts"].append(123)
            after["actors"]["medium"]["appearance"]["body"] = [.12]
            after["actors"]["medium"]["loaded"] = False
            write("appearances/active.json", active)
            checks = score_compatibility(root)
            self.assertFalse(checks["small exact head parts"])
            self.assertFalse(checks["medium neutral body regions"])
            self.assertFalse(checks["medium loaded actor"])
            write("appearances/active.json", dict(active, processStart=1))
            with self.assertRaises(ValueError):
                score_compatibility(root)
