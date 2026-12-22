"""Run the actual PowerShell orchestrator against a disposable, game-free harness."""
import hashlib
import ctypes
from contextlib import ExitStack
import json
import mmap
import os
from pathlib import Path
import random
import shutil
import struct
import subprocess
import tempfile
import threading
import unittest
import zipfile

from tools.runtime.compare import score
from tools.tests.runtime_compare_tests import captures, original
from tools.tests.performance_tests import fake_trace
from tools.runtime import performance


REPO = Path(__file__).resolve().parents[2]
CLONE = ("leveled actor inherited preset: ref=0xFF000124 configuredBase=0x000124AD runtimeBase=0xFF000ABD\n"
         "refreshed actor ref=0xFF000124 base=0xFF000ABD pack='03-leveled-npc'")
FLAGS = " formChangeFlags=0x00->0x00 changeFlags=0x00000000->0x00000000"
SARAH = "refreshed actor ref=0x00005986 base=0x00005983"


def game_log():
    lines = [
        "[PackScanner] startup scan complete; overlay runtime armed",
        "[OverlayRuntime] startup apply complete: ready=1 awaitingAVM=6 failed=0",
        "shadowed by pack='01-smoke-npc' preset='00005983.npc' reason=alphabetical",
        r"[PackScanner] preset rejected: preset='04\Starfield.esm\00005983.json' value='ExampleHairMod.esm' code='plugin_not_loaded'",
        r"[PackScanner] preset rejected: preset='03\Starfield.esm\000124B8.npc' field='test' code='headpart_not_found'",
        r"[PackScanner] preset rejected: preset='00-missing-texture\Starfield.esm\000143A0.json' field='HeadPartData.Texture' code='texture_not_found'",
        "submitted 4 generated face-texture requests for base=0x000124AD layers=15 loadOrderIndex=0x0000",
        "face-texture publication barrier cleared for base=0x000124AD pack='03-leveled-npc'",
        CLONE.replace("\n", "\n[OverlayRuntime] ") + FLAGS,
    ]
    for i in range(7):
        lines.append(f"[NPCPresetApplicator] applied preset directly to base=0x0000000{i}"
                     " avmLayers=5 runtimeFaceFlag=false faceNPC=0x0->0x0" + FLAGS)
    for ref, base in (("00005986", "00005983"), ("000059A9", "000059A7"), ("FF001234", "000143A0")):
        lines.append(f"face-texture publication barrier cleared for base=0x{base} pack='01-smoke-npc'")
        lines.append(f"[OverlayRuntime] refreshed actor ref=0x{ref} base=0x{base} pack='test'" + FLAGS)
    return "\n".join(lines)


@unittest.skipUnless(os.name == "nt", "Windows observer mapping")
class RunnerTests(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = root = Path(folder.name)
        self.shared = root / "documents/OSFTestingFixture"
        for path in ("scripts", "mo/profiles/source", "mo/mods/Auto Load", "seed/saves",
                     "build/bin", "build/windows/x64/debug", "tools", self.shared):
            (root / path).mkdir(parents=True)
        (self.shared / ".osf-test-harness.json").write_text("{}")
        (self.shared / "keep.sfs").write_text("untouched")
        (root / "mo/profiles/source/modlist.txt").write_text("+OSF Identity\n+Auto Load\n")
        (root / "build/bin/OSFTestHarness.dll").touch()
        hashes = {}
        for dll in ("OSFIdentityObserver.dll", "OSF Identity.dll"):
            (root / "build/windows/x64/debug" / dll).write_bytes(dll.encode())
            hashes[dll] = hashlib.sha256(dll.encode()).hexdigest().upper()
        (root / "build/verified-debug.json").write_text(json.dumps(hashes))
        (root / "seed/fixture.json").write_text(json.dumps({"files": [{"name": "seed.sfs", "sha256": "1"*64}]}))
        shutil.copy(REPO / "tools/tests/mock_harness.ps1", root / "scripts/Common.ps1")
        for name in ("Environment", "Reports"):
            (root / f"scripts/{name}.ps1").touch()
        shutil.copy(REPO / "tools/test-runtime.ps1", root / "tools")
        shutil.copytree(REPO / "tools/runtime", root / "tools/runtime")
        shutil.copytree(REPO / "fixtures", root / "fixtures")
        (root / "active.log").write_text(game_log())
        (root / "lodge.log").write_text(CLONE.replace("FF000124", "FF000125").replace("FF000ABD", "FF000ABE"))
        (root / "fallback.log").write_text("ready=0 awaitingAVM=1 failed=0\n"
                                           "face-texture publication barrier cleared for base=0x00005983 pack='02-vanilla-json'\n" + SARAH)
        (root / "removed.log").write_text("[PackScanner] startup scan found no active assignments; overlay runtime armed for Studio/Manager")
        self.snapshots = {p: v["snapshot"] for p, v in captures().items()}
        fresh = json.loads(json.dumps(self.snapshots["baseline"]))
        fresh["clones"][0]["scale"] = 100
        self.snapshots["fresh"] = fresh

    def run_mock(self, mode="normal", expected=0, *args):
        root = self.root
        (root / "mode").write_text(mode)
        pid = random.randrange(1_000_000_000, 2_000_000_000)
        done = threading.Event()

        def respond():
            while not done.wait(.005):
                if box[:4] != struct.pack("<i", 1):
                    continue
                phase = (root / "phase").read_text()
                if phase == "burst":
                    now, hz = ctypes.c_int64(), ctypes.c_int64()
                    ctypes.windll.kernel32.QueryPerformanceCounter(ctypes.byref(now))
                    ctypes.windll.kernel32.QueryPerformanceFrequency(ctypes.byref(hz))
                    data = fake_trace(pid, hz.value, now.value)
                    profile[:len(data)] = data
                    if mode == "stale":
                        profile[8:12] = struct.pack("<I", pid+1)
                data = json.dumps(self.snapshots[phase]).encode()
                box[16:16+len(data)] = data
                box[4:8] = struct.pack("<I", len(data))
                box[:4] = struct.pack("<i", 3)

        with ExitStack() as stack:
            box = stack.enter_context(mmap.mmap(-1, 1024*1024, tagname=fr"Local\OSFIdentityObserver-{pid}"))
            if "-ProfileHash" in args:
                profile = stack.enter_context(mmap.mmap(-1, 40+80*performance.LIMIT, tagname=fr"Local\OSFIdentityPerf-{pid}"))
            thread = threading.Thread(target=respond)
            thread.start()
            try:
                execution = subprocess.run(
                    ["pwsh", "-NoProfile", "-File", "tools/test-runtime.ps1", "-SkipBuild",
                     "-HarnessRoot", str(root), "-OutputDirectory", str(root / "out"), *args],
                    cwd=root, env={**os.environ, "IDENTITY_FAKE_PID": str(pid)},
                    capture_output=True, timeout=45)
            finally:
                done.set()
                thread.join()
        self.assertEqual((self.shared / "keep.sfs").read_text(), "untouched")
        output = execution.stdout.decode(errors="replace") + execution.stderr.decode(errors="replace")
        report = json.loads((root / "out/result.json").read_text()) if (root / "out/result.json").exists() else {}
        self.assertEqual(execution.returncode, expected, f"{output}\n{report.get('message')}")
        self.assertEqual(report["outcome"], ("passed", "failed", "blocked")[expected], output)
        return report

    def setup_pack(self):
        """Two synthetic CharGenMenu presets plus a plugin, archive and loose slider file."""
        pack = self.root / "pack"
        (pack / "presets").mkdir(parents=True)
        meshes = pack / "data/meshes/actors"
        meshes.mkdir(parents=True)
        (meshes / "sliders.txt").write_text("{}")
        for name in ("Hair.esm", "Hair - Main.ba2"):
            (pack / "data" / name).write_text(name)
        channels = "abgr"
        for target in ("00005983", "000143A0"):
            path = REPO / f"fixtures/osf-identity/Packs/osf.identity-chargen-smoke/Starfield.esm/{target}.json"
            shutil.copy(path, pack / "presets")
            preset = json.loads(path.read_bytes())
            for phase in ("baseline", "active"):
                face = original()
                if phase == "active":
                    face.update(
                        generatedFace=True, faceSource=0, hairSource=preset["HeadParts"][0],
                        headParts=[int(p.split("|")[1], 16) for p in preset["HeadParts"]],
                        eyes=preset["EyeColor"], hairColor=preset["HairColor"], brows=preset["EyebrowColor"],
                        skinTone=preset["SkinTone"], teeth=preset["Teeth"], jewelry=preset["JewelryColor"],
                        facialColor=preset["FacialHairColor"],
                        weights=[preset["Weight"][k] for k in ("Thin", "Muscular", "Heavy")],
                        body=preset.get("BodyMorphRegionValues", []), shapes=preset["ShapeBlendData"],
                        bones=dict(preset["AdditionalSliders"]), groups=preset["Morphs"],
                        layers=[dict(category=v["Group"], name=v["Name"], type=v["Type"], texture=v["Texture"],
                                     intensity=round(v["Intensity"] * 128), color=[v["Color"][c] for c in channels])
                                for v in preset["HeadPartData"]])
                actor = dict(ref=int("FF" + target[2:], 16), base=int(target, 16), loaded=True, scale=100, appearance=face)
                self.snapshots[f"{phase}-{target}"] = dict(actors={f"{target}/FF{target[2:]}": actor})
        self.pack_log(2)
        return str(pack)

    def pack_log(self, winning, extra=""):
        winners = "\n".join(
            f"preset winner: base=0x{t} target Starfield.esm:{t} pack='portrait-pack' preset='{t}.json'"
            for t in ("00005983", "000143A0")
        )
        (self.root / "active.log").write_text(
            f"{winners}\n[PackScanner] preset selection overview: {winning} winning, 0 unevaluated\n{extra}"
            "startup scan complete; overlay runtime armed\n")

    def test_pack_portraits(self):
        pack = self.setup_pack()
        report = self.run_mock("normal", 0, "-PackPortraits", pack, "-ReleasePackage", self.release_package())
        self.assertEqual({v["template"] for v in report["portraits"].values()}, {"00005983", "000143A0"})
        self.assertIn("2 vanilla and replacement pairs", report["message"])
        self.assertEqual({d["relative"] for d in json.loads((self.root / "out/dependencies.json").read_bytes())},
                         {"Hair.esm", "Hair - Main.ba2", r"meshes\actors\sliders.txt"})
        plugins = next((self.root / "mo/profiles").glob("OSF Identity Testing*/plugins.txt"))
        self.assertEqual(plugins.read_text().split(), ["*Hair.esm"])
        self.assertEqual(report["saveCleanup"], "removed")

    def test_pack_portraits_fail_if_one_added_slider_is_lost(self):
        pack = self.setup_pack()
        face = self.snapshots["active-00005983"]["actors"]["00005983/FF005983"]["appearance"]
        lost = max(face["bones"], key=int)
        self.assertGreater(int(lost), 89)  # Not in the base game.
        del face["bones"][lost]
        self.run_mock("normal", 1, "-PackPortraits", pack, "-ReleasePackage", self.release_package())
        result = json.loads((self.root / "out/portrait-comparison.json").read_bytes())
        self.assertEqual([list(row["differences"]) for row in result.values() if row["differences"]], [[f"bones.{lost}"]])

    def test_pack_portraits_fail_on_reversed_colors(self):
        pack = self.setup_pack()
        face = self.snapshots["active-00005983"]["actors"]["00005983/FF005983"]["appearance"]
        liner = next(v for v in face["layers"] if v["category"] == "Eyeliner1")
        self.assertEqual(liner["color"], [255, 11, 11, 11])  # Black, as unpatched NPCs store it.
        liner["color"].reverse()
        self.run_mock("normal", 1, "-PackPortraits", pack, "-ReleasePackage", self.release_package())
        result = json.loads((self.root / "out/portrait-comparison.json").read_bytes())
        self.assertEqual([list(row["differences"]) for row in result.values() if row["differences"]], [["layers.Eyeliner1"]])

    def test_pack_portraits_find_hair_anywhere_in_the_list(self):
        pack = self.setup_pack()
        path = Path(pack) / "presets/000143A0.json"
        preset = json.loads(path.read_bytes())
        preset["HeadParts"].append(preset["HeadParts"].pop(0))
        path.write_text(json.dumps(preset))
        release = self.release_package()
        self.run_mock("normal", 0, "-PackPortraits", pack, "-ReleasePackage", release)
        face = self.snapshots["active-000143A0"]["actors"]["000143A0/FF0143A0"]["appearance"]
        face["hairSource"] = "Starfield.esm|1"
        shutil.rmtree(self.root / "out")
        for kind in ("profiles", "mods"):
            for old in (self.root / "mo" / kind).glob("OSF Identity Testing*"):
                shutil.rmtree(old)
        self.run_mock("normal", 1, "-PackPortraits", pack, "-ReleasePackage", release)
        result = json.loads((self.root / "out/portrait-comparison.json").read_bytes())
        self.assertEqual([list(row["differences"]) for row in result.values() if row["differences"]], [["hairSource"]])

    def test_pack_portraits_fail_if_a_preset_is_rejected(self):
        pack = self.setup_pack()
        self.pack_log(1, "[PackScanner] preset rejected: code='bone_slider_not_found'\n")
        report = self.run_mock("normal", 1, "-PackPortraits", pack, "-ReleasePackage", self.release_package())
        self.assertIn("No preset was rejected", report["message"])

    def test_pack_portraits_refuse_other_plugins(self):
        pack = self.setup_pack()
        (Path(pack) / "data/SFSE/Plugins").mkdir(parents=True)
        (Path(pack) / "data/SFSE/Plugins/Other.dll").touch()
        report = self.run_mock("normal", 2, "-PackPortraits", pack)
        self.assertIn("Unexpected dependency file", report["message"])

    def test_portraits_reject_unrelated_refresh(self):
        pack = self.setup_pack()
        report = self.run_mock("wrong-ref", 1, "-PackPortraits", pack)
        self.assertIn("Fresh actor", report["message"])
        self.assertEqual(report["saveCleanup"], "removed")

    def test_portraits_require_material_dispatch(self):
        pack = self.setup_pack()
        report = self.run_mock("no-material", 1, "-PackPortraits", pack)
        self.assertIn("Fresh actor", report["message"])

    def test_lodge_portraits(self):
        pack = self.setup_pack()
        self.run_mock("normal", 0, "-PackPortraits", pack, "-LodgePortraits", "-ReleasePackage", self.release_package())
        for phase in ("baseline", "active"):
            record = json.loads((self.root / f"out/appearances/{phase}-portraits.json").read_bytes())
            self.assertEqual(record["cell"], 0x6BB29)

    def test_lodge_portraits_reject_wrong_cell(self):
        pack = self.setup_pack()
        report = self.run_mock("missed-lodge", 1, "-PackPortraits", pack, "-LodgePortraits")
        self.assertIn("Loaded baseline Lodge interior", report["message"])

    def test_normal(self):
        report = self.run_mock()
        self.assertEqual(len(report["appearanceComparison"]["checks"]), 24)
        self.assertEqual(report["saveCleanup"], "removed")
        self.assertFalse((self.shared / "test-run").exists())

    def test_city_rejects_mixed_scenarios_before_staging(self):
        report = self.run_mock("normal", 2, "-CityFrames", "Off", "-FrameHash", "A"*64,
                               "-ReleasePackage", "unused.zip", "-AllSaveTypes")
        self.assertIn("City frames requires", report["message"])
        self.assertEqual(report["saveCleanup"], "not-created")

    def test_vanilla_requires_a_reference_before_staging(self):
        report = self.run_mock("normal", 2, "-CityFrames", "Vanilla", "-FrameHash", "A"*64,
                               "-ReleasePackage", "unused.zip")
        self.assertIn("CityBaseline", report["message"])
        self.assertEqual(report["saveCleanup"], "not-created")

    def setup_lifecycle(self):
        one = self.snapshots["active"]
        new = dict(one["clones"][0], ref=0xFF001230, base=0xFF001231, scale=100)
        self.snapshots["unmarked"] = dict(one, clones=[*one["clones"], new])
        self.snapshots["pair"] = dict(one, clones=[*one["clones"], dict(new, scale=135)])
        self.snapshots["lodge"] = dict(one, cell=80, clones=[new])

    def test_lifecycle_run_and_replay(self):
        self.setup_lifecycle()
        result = self.run_mock("normal", 0, "-Lifecycle", "-AllSaveTypes")
        report = result["appearanceComparison"]
        self.assertTrue(all(report["lifecycle"].values()))
        self.assertEqual(len(report["checks"]), 60)
        self.assertEqual(json.loads(json.dumps(score(self.root / "out/appearances"))), report)

    def test_lifecycle_catches_loss_on_quickload(self):
        self.setup_lifecycle()
        lost = self.snapshots["lost"] = json.loads(json.dumps(self.snapshots["active"]))
        lost["actors"]["andreja"]["appearance"]["generatedFace"] = False
        result = self.run_mock("lost-after-quickload", 1, "-Lifecycle")
        self.assertIn("andreja appearance changed in quick-one [generatedFace]", result["message"])
        self.assertEqual(result["saveCleanup"], "removed")

    def release_package(self, data=b"release"):
        dll = self.root / "build/windows/x64/releasedbg/OSF Identity.dll"
        dll.parent.mkdir()
        dll.write_bytes(b"release")
        archive = self.root / "release.zip"
        with zipfile.ZipFile(archive, "w") as z:
            z.writestr("SFSE/Plugins/OSF Identity.dll", data)
            z.writestr("Docs/OSF Identity/LICENSE.txt", b"notice")
        return str(archive)

    def test_release_mismatch_blocks_before_launch(self):
        result = self.run_mock("normal", 2, "-ReleasePackage", self.release_package(b"changed"))
        self.assertIn("Release DLL hash mismatch", result["message"])
        self.assertEqual(result["saveCleanup"], "not-created")

    def profile_dll(self):
        self.setup_lifecycle()
        lodge = self.snapshots["lodge"]
        clone = lodge["clones"][0]
        self.snapshots["burst"] = dict(lodge, clones=[dict(clone, ref=clone["ref"]+2*i,
                                                           base=clone["base"]+2*i) for i in range(9)])
        dll = self.root / "build/identity-profile/OSF Identity.dll"
        dll.parent.mkdir()
        dll.write_bytes(b"profile")
        return hashlib.sha256(dll.read_bytes()).hexdigest().upper()

    def test_profile_capture_and_replay(self):
        self.run_mock("normal", 0, "-ProfileHash", self.profile_dll(), "-AllSaveTypes")
        out = self.root / "out"
        generated = out / "packs/03-leveled-npc/Starfield.esm/000124AD.npc"
        generated_doc = json.loads(generated.read_bytes())
        self.assertTrue(any(l["Name"] == "Lipstick1" and l["Value"]["Value"] == "Lipstick_Soft" and l["Intensity"] == 1.0
                            for l in generated_doc["PostBlendFaceCustomization"]["LayersA"]))
        prior = json.loads((out / "performance.json").read_text())
        current, trace = performance.analyze(out)
        self.assertEqual(prior, current)
        self.assertEqual(current["outcome"], "measured")
        self.assertEqual(json.loads((out / "trace.json").read_text())["traceEvents"], trace)
        with self.assertRaisesRegex(ValueError, "Repeated trace"):
            performance.analyze(out, out)
        meta = json.loads((out / "result.json").read_text())
        meta["saveCleanup"] = "retained"
        (out / "result.json").write_text(json.dumps(meta))
        with self.assertRaisesRegex(ValueError, "cleanup"):
            performance.analyze(out)

    def test_profile_stale_process_blocks(self):
        result = self.run_mock("stale", 2, "-ProfileHash", self.profile_dll())
        self.assertIn("Performance scoring blocked", result["message"])
        self.assertEqual(result["saveCleanup"], "removed")

    def test_profile_rejects_other_modes(self):
        result = self.run_mock("normal", 2, "-ProfileHash", "A"*64, "-ReleasePackage", self.release_package())
        self.assertIn("Profiling requires", result["message"])
        self.assertEqual(result["saveCleanup"], "not-created")

    def test_lifecycle_preflight(self):
        result = self.run_mock("normal", 2, "-Lifecycle", "-SkipRevertCheck")
        self.assertIn("Lifecycle requires a full run", result["message"])
        self.assertEqual(result["saveCleanup"], "not-created")

    def test_exit_requires_full_release_lifecycle(self):
        result = self.run_mock("normal", 2, "-ExitSave", "-AllSaveTypes", "-ReleasePackage", self.release_package())
        self.assertIn("Exit save coverage", result["message"])
        self.assertEqual(result["saveCleanup"], "not-created")

    def test_compact_masters_require_isolated_release_run(self):
        result = self.run_mock("normal", 2, "-CompatibilityMaster", "Starfield.esm", "-Lifecycle",
                               "-ReleasePackage", self.release_package())
        self.assertIn("Compact plugin testing", result["message"])
        self.assertEqual(result["saveCleanup"], "not-created")

    def test_injection_rejects_release(self):
        result = self.run_mock("normal", 2, "-Lifecycle", "-RecoveryHash", "A"*64,
                               "-ReleasePackage", self.release_package())
        self.assertIn("Fault injection is private", result["message"])
        self.assertEqual(result["saveCleanup"], "not-created")

    def test_alternate_needs_pin(self):
        result = self.run_mock("normal", 2, "-Lifecycle", "-AlternateSave", "unknown.sfs")
        self.assertIn("matching pinned SFS", result["message"])
        self.assertEqual(result["saveCleanup"], "not-created")

    def test_release_with_three_distinct_save_types(self):
        lodge = self.snapshots["lodge"] = json.loads(json.dumps(self.snapshots["active"]))
        lodge["cell"] = 80
        lodge["clones"][0].update(ref=0xFF001231, base=0xFF001234)
        (self.root / "active.log").write_text("\n".join(game_log().splitlines()[:6]))
        result = self.run_mock("normal", 0, "-ReleasePackage", self.release_package(), "-AllSaveTypes")
        self.assertEqual(result["release"]["dll"], hashlib.sha256(b"release").hexdigest().upper())
        report = result["appearanceComparison"]
        self.assertEqual(len(report["checks"]), 60)
        self.assertEqual(report["liveAfterSave"], {"save": True, "quick": True, "auto": True})
        folder = self.root / "out/appearances"
        path = folder / "auto-uninstalled.json"
        capture = json.loads(path.read_text())
        capture["snapshot"]["actors"]["sarah"]["appearance"]["generatedFace"] = True
        path.write_text(json.dumps(capture))
        self.assertEqual(score(folder)["outcome"], "failed")
        capture["fixture"] = json.loads((folder / "quick-uninstalled.json").read_text())["fixture"]
        path.write_text(json.dumps(capture))
        self.assertEqual(score(folder)["outcome"], "blocked")

    def test_save_must_restore_live_face_flag(self):
        resumed = json.loads(json.dumps(self.snapshots["active"]))
        resumed["actors"]["andreja"]["appearance"]["generatedFace"] = False
        self.snapshots["after-save"] = resumed
        report = self.run_mock("lost-face-flag", 1)
        self.assertIn("All live appearances survived the save", report["message"])
        self.assertEqual(report["saveCleanup"], "removed")
        self.assertFalse((self.root / "out/appearances/fallback.json").exists())

    def test_matched_control(self):
        prior = "20261215-111015-149-IdentityBackgroundSmoke"
        original = self.root / "out" / prior
        folder = original / "fixture-identitybaseline/saves"
        folder.mkdir(parents=True)
        (original / "appearances").mkdir()
        (folder / "identitybaseline.sfs").write_bytes(b"original")
        baseline = captures()["baseline"]
        baseline.update(run=prior, saved=hashlib.sha256(b"original").hexdigest().upper(),
                        observer=hashlib.sha256(b"OSFIdentityObserver.dll").hexdigest().upper())
        (original / "appearances/baseline.json").write_text(json.dumps(baseline))
        for key in ("control", "controlReload"):
            self.snapshots[key] = json.loads(json.dumps(baseline["snapshot"]))
        report = self.run_mock("normal", 0, "-ControlForRun", prior)
        self.assertEqual(len(report["appearanceComparison"]["checks"]), 12)
        path = self.root / "out/appearances"
        capture = json.loads((path / "controlReload.json").read_text())
        capture["snapshot"]["actors"]["sarah"]["appearance"]["generatedFace"] = True
        (path / "controlReload.json").write_text(json.dumps(capture))
        self.assertEqual(score(path, control=True)["outcome"], "failed")
        capture["identity"] = "C"*64
        (path / "controlReload.json").write_text(json.dumps(capture))
        self.assertEqual(score(path, control=True)["outcome"], "blocked")

    def test_early_exit(self):
        report = self.run_mock("busy", 2)
        self.assertIn("existing Starfield", report["message"])
        self.assertEqual(report["saveCleanup"], "not-created")

    def test_another_portable_mo2_can_intercept_launch(self):
        report = self.run_mock("other-mo2", 2)
        self.assertIn("Mod Organizer is open", report["message"])
        self.assertEqual(report["saveCleanup"], "not-created")

    def test_partial_setup(self):
        (self.root / "mo/profiles/source/modlist.txt").unlink()
        report = self.run_mock("normal", 2)
        self.assertIn("Source MO2 profile missing", report["message"])
        self.assertEqual(report["saveCleanup"], "removed")

    def test_wrong_build(self):
        (self.root / "build/windows/x64/debug/OSFIdentityObserver.dll").write_bytes(b"stale")
        self.assertIn("unverified", self.run_mock("normal", 2)["message"])

    def test_existing_child(self):
        previous = self.shared / "test-run"
        previous.mkdir()
        (previous / ".osf-test-harness.json").write_text("{}")
        self.run_mock("normal", 2)
        self.assertTrue(previous.exists())

    def test_cleanup_failure(self):
        self.assertIn("cleanup incomplete", self.run_mock("cleanup", 2)["message"])

    def test_failed_shutdown(self):
        self.assertEqual(self.run_mock("shutdown", 2)["saveCleanup"], "retained")
        self.assertTrue((self.shared / "test-run/identitybaseline.sfs").exists())

    def test_marker_change(self):
        self.assertEqual(self.run_mock("foreign", 2)["saveCleanup"], "retained")

    def test_no_false_removal_pass(self):
        result = self.run_mock("normal", 0, "-SkipRevertCheck")
        self.assertEqual(result["appearanceComparison"]["skipped"], ["fallback", "removed", "uninstalled"])

    def test_short_error_tag(self):
        (self.root / "active.log").write_text(game_log() + "\n[12:00] [  333] [E] failure")
        self.assertIn("Error or critical", self.run_mock("normal", 1)["message"])

    def test_wrong_rejection_line(self):
        (self.root / "active.log").write_text(game_log().replace("field='test'", "\nother file"))
        self.assertIn("Missing headpart", self.run_mock("normal", 1)["message"])

    def test_repeated_clone_is_not_two(self):
        (self.root / "lodge.log").write_text(CLONE)
        self.assertIn("Clone 2", self.run_mock("normal", 1)["message"])

    def test_baked(self):
        self.snapshots["removed"]["clones"][0]["appearance"]["eyes"] = "Brown"
        self.assertIn("removed/clone", self.run_mock("normal", 1)["message"])

    def test_manager_config_isolated_and_restored(self):
        cfg = self.root / "documents/SFSE/OSFIdentity/manager.json"
        cfg.parent.mkdir(parents=True, exist_ok=True)
        payload = '{"schemaVersion":1,"npcOverrides":{"Starfield.esm:00005983":{"mode":"vanilla"}}}\n'
        cfg.write_text(payload, encoding="utf-8")
        report = self.run_mock("normal", 0, "-SkipRevertCheck")
        self.assertEqual(report["managerConfigIsolation"], "restored")
        self.assertEqual(cfg.read_text(encoding="utf-8"), payload)
        self.assertFalse(cfg.with_name("manager.json.osf-test-backup").exists())

    def test_manager_config_restored_on_failure(self):
        cfg = self.root / "documents/SFSE/OSFIdentity/manager.json"
        cfg.parent.mkdir(parents=True, exist_ok=True)
        payload = '{"schemaVersion":1,"disabledPacks":["01-smoke-npc"]}\n'
        cfg.write_text(payload, encoding="utf-8")
        (self.root / "active.log").write_text(game_log() + "\n[12:00] [  333] [E] failure")
        report = self.run_mock("normal", 1, "-SkipRevertCheck")
        self.assertEqual(report["managerConfigIsolation"], "restored")
        self.assertEqual(cfg.read_text(encoding="utf-8"), payload)

    def prepare_manager_switch(self):
        ledger = self.root / "build/verified-debug.json"
        hashes = json.loads(ledger.read_text())
        for name in ("OSFPortraitProbe.dll", "OSFIdentityManagerMenu.swf", "OSFIdentityManagerMenu_LRG.swf"):
            (self.root / "build/windows/x64/debug" / name).write_bytes(name.encode())
            hashes[name] = hashlib.sha256(name.encode()).hexdigest().upper()
        ledger.write_text(json.dumps(hashes))

    def manager_package(self, *, corrupt_large=False):
        self.prepare_manager_switch()
        package = self.release_package()
        with zipfile.ZipFile(package, "a") as archive:
            for name in ("OSFIdentityManagerMenu.swf", "OSFIdentityManagerMenu_LRG.swf"):
                movie = b"release " + name.encode()
                (self.root / "build/windows/x64/releasedbg" / name).write_bytes(movie)
                if corrupt_large and "_LRG" in name:
                    movie = movie.replace(b"release", b"changed")
                archive.writestr("Interface/" + name, movie)
        return package

    def test_manager_stages_selected_release_movie_and_private_probe(self):
        result = self.run_mock("normal", 1, "-ManagerSwitch", "-ManagerConfigCase", "Diagnostics",
                               "-ManagerMovie", "Large", "-ReleasePackage", self.manager_package())
        self.assertIn("Interrupted manager switch", result["message"])
        files = json.loads((self.root / "out/payload.json").read_text())
        hashes = {Path(entry["relative"]).name: entry["sha256"] for entry in files}
        large = hashlib.sha256(b"release OSFIdentityManagerMenu_LRG.swf").hexdigest().upper()
        self.assertEqual(hashes["OSFIdentityManagerMenu.swf"], large)
        self.assertEqual(hashes["OSFIdentityManagerMenu_LRG.swf"], large)
        self.assertEqual(hashes["OSFPortraitProbe.dll"], hashlib.sha256(b"OSFPortraitProbe.dll").hexdigest().upper())
        self.assertEqual(result["managerConfigIsolation"], "restored")

    def test_manager_rejects_mismatched_release_movie_before_staging(self):
        result = self.run_mock("normal", 2, "-ManagerSwitch", "-ReleasePackage", self.manager_package(corrupt_large=True))
        self.assertIn("Release movie hash mismatch", result["message"])
        self.assertEqual(result["saveCleanup"], "not-created")

    def test_manager_switch_interruption_removes_new_config(self):
        self.prepare_manager_switch()
        cfg = self.root / "documents/SFSE/OSFIdentity/manager.json"
        report = self.run_mock("normal", 1, "-ManagerSwitch")
        self.assertIn("Interrupted manager switch", report["message"])
        self.assertEqual(report["managerConfigIsolation"], "restored")
        self.assertFalse(cfg.exists())

    def check_manager_interruption(self, case):
        self.prepare_manager_switch()
        cfg = self.root / "documents/SFSE/OSFIdentity/manager.json"
        cfg.parent.mkdir(parents=True, exist_ok=True)
        original = b'{"disabledPacks":["Player"]}\r\n'
        cfg.write_bytes(original)
        report = self.run_mock("normal", 1, "-ManagerSwitch", "-ManagerConfigCase", case)
        self.assertIn("Interrupted manager switch", report["message"])
        self.assertEqual(report["managerConfigIsolation"], "restored")
        self.assertEqual(cfg.read_bytes(), original)
        self.assertFalse(cfg.with_name("manager.json.osf-test-backup").exists())

    def test_interrupted_manager_restores_partial_fixture(self):
        self.check_manager_interruption("Partial")

    def test_interrupted_manager_releases_lock_before_restore(self):
        self.check_manager_interruption("Locked")

    def test_stale_manager_config_backup_blocks_run(self):
        cfg = self.root / "documents/SFSE/OSFIdentity/manager.json"
        cfg.parent.mkdir(parents=True, exist_ok=True)
        payload = '{"schemaVersion":1,"disabledPacks":["01-smoke-npc"]}\n'
        cfg.write_text(payload, encoding="utf-8")
        stale = cfg.with_name("manager.json.osf-test-backup")
        stale.write_text("stale", encoding="utf-8")
        blocked = self.run_mock("normal", 2, "-SkipRevertCheck")
        self.assertIn("Stale manager config backup", blocked["message"])
        self.assertEqual(cfg.read_text(encoding="utf-8"), payload)

    def test_studio_dir_isolated_and_restored(self):
        preset = self.root / "documents/SFSE/OSFIdentity/Studio/Starfield.esm/00005983.npc"
        preset.parent.mkdir(parents=True, exist_ok=True)
        payload = '{"Sex":"Female"}\n'
        preset.write_text(payload, encoding="utf-8")
        report = self.run_mock("normal", 0, "-SkipRevertCheck")
        self.assertEqual(report["studioDirIsolation"], "restored")
        self.assertEqual(preset.read_text(encoding="utf-8"), payload)
        self.assertFalse((self.root / "documents/SFSE/OSFIdentity/Studio.osf-test-backup").exists())
