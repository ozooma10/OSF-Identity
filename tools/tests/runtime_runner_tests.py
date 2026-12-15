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

from tools.runtime import nexus
from tools.runtime.compare import score
from tools.tests.runtime_compare_tests import captures
from tools.tests.performance_tests import fake_trace
from tools.runtime import performance


REPO = Path(__file__).resolve().parents[2]
CLONE = ("leveled actor inherited preset: ref=0xFF000124 configuredBase=0x000124AD runtimeBase=0xFF000ABD\n"
         "refreshed actor ref=0xFF000124 base=0xFF000ABD pack='03-starwars'")
FLAGS = " formChangeFlags=0x00->0x00 changeFlags=0x00000000->0x00000000"
SARAH = "refreshed actor ref=0x00005986 base=0x00005983"


def game_log():
    lines = [
        "[PackScanner] startup scan complete; overlay runtime armed",
        "[OverlayRuntime] startup apply complete: ready=1 awaitingAVM=6 failed=0",
        "shadowed by alphabetically earlier pack='01-smoke-npc'",
        r"[PackScanner] preset rejected: preset='04\Starfield.esm\00005983.json' value='Starfield_Hair+Beards_Z.esm' code='plugin_not_loaded'",
        r"[PackScanner] preset rejected: preset='03\Starfield.esm\000124B8.npc' field='test' code='headpart_not_found'",
        "submitted 4 generated face-texture requests for base=0x000124AD layers=15 loadOrderIndex=0x0000",
        "face-texture publication barrier cleared for base=0x000124AD pack='03-starwars'",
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
        (root / "removed.log").write_text("[PackScanner] startup scan found no valid assignments")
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

    def test_normal(self):
        report = self.run_mock()
        self.assertEqual(len(report["appearanceComparison"]["checks"]), 24)
        self.assertEqual(report["saveCleanup"], "removed")
        self.assertFalse((self.shared / "test-run").exists())

    def test_city_rejects_mixed_scenarios_before_staging(self):
        report = self.run_mock("normal", 2, "-CityFrames", "Off", "-FrameHash", "A"*64,
                               "-ReleasePackage", "unused.zip", "-SarahPreset", "Stella", "-AllSaveTypes")
        self.assertIn("City frames requires", report["message"])
        self.assertEqual(report["saveCleanup"], "not-created")

    def test_vanilla_requires_a_reference_before_staging(self):
        report = self.run_mock("normal", 2, "-CityFrames", "Vanilla", "-FrameHash", "A"*64,
                               "-ReleasePackage", "unused.zip", "-SarahPreset", "Stella")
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
        # PowerShell may otherwise randomize generated layer key order per process.
        generated = out / "packs/03-starwars/Starfield.esm/000124AD.npc"
        self.assertEqual(hashlib.sha256(generated.read_bytes()).hexdigest().upper(),
                         "943B57074D62162EF73527581199C975A5FD949911B6B91C3989A93D48ECDF8D")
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
        (self.root / "active.log").write_text("\n".join(game_log().splitlines()[:5]))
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

    def test_missing_nexus_inputs(self):
        result = self.run_mock("normal", 2, "-SarahPreset", "Stella")
        self.assertIn("Missing or changed Stella", result["message"])
        self.assertEqual(result["saveCleanup"], "not-created")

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

    def prepare_nexus(self, winner):
        # Exercise the actual pinned downloads only on explicit local verification.
        downloads = Path(os.environ["OSF_IDENTITY_TEST_DOWNLOADS"])
        work = self.root / "mo/downloads"
        work.mkdir()
        for name, (mod, filename, *_rest) in nexus.PRESETS.items():
            raw = nexus.read_archive(downloads, name)
            with zipfile.ZipFile(work / f"test-{mod}.zip", "w") as z:
                z.writestr("Presets/" + filename, raw)
            source = self.root / filename
            source.write_bytes(raw)
            subprocess.run([REPO / "build/windows/x64/debug/npc-appearance-preset-tests.exe", source],
                           check=True, capture_output=True)
            if winner == "Stella" and name == "Hana":
                continue
            phase = "active" if name == winner else "fallback"
            face = self.snapshots[phase]["actors"]["sarah"]["appearance"]
            preset = json.loads(raw)
            face.update(
                hairSource=preset["HeadParts"][0], eyes=preset["EyeColor"], hairColor=preset["HairColor"],
                hair="Human_Female_Hair_Choppy_Bob" if name == "Stella" else "TestHair",
                skinTone=preset["SkinTone"], brows=preset["EyebrowColor"], teeth=preset["Teeth"],
                headParts=[int(h.split("|")[1], 16) if h.startswith("Starfield.esm|") else 0xFE123861
                           for h in preset["HeadParts"]],
                shapes=preset["ShapeBlendData"], bones=preset["AdditionalSliders"], groups=preset["Morphs"],
                weights=[preset["Weight"][k] for k in ("Thin", "Muscular", "Heavy")],
                body=preset.get("BodyMorphRegionValues", []),
                layers=[dict(category=v["Group"], name=v["Name"], type=v["Type"], texture=v["Texture"],
                             intensity=int(128*v["Intensity"]), color=[v["Color"][c] for c in "rgba"])
                        for v in reversed(preset["HeadPartData"])],
            )
        log = game_log().replace("01-smoke-npc", nexus.PRESETS[winner][2])
        if winner == "Stella":
            log += ("\n[PackScanner] preset rejected: preset='00005983.json' "
                    "unresolved dependency field='Dependencies' value='IDG_Elegant_HairCollection.esm' code='plugin_not_loaded'")
        else:
            fallback = self.root / "fallback.log"
            fallback.write_text(fallback.read_text().replace("02-vanilla-json", "01-stella"))
        (self.root / "active.log").write_text(log)

    @unittest.skipUnless(os.getenv("OSF_IDENTITY_TEST_DOWNLOADS"), "Optional private Nexus downloads")
    def test_stella_and_rejected_hana(self):
        self.prepare_nexus("Stella")
        report = self.run_mock("normal", 0, "-SarahPreset", "Stella")
        self.assertEqual(len(report["appearanceComparison"]["checks"]), 24)
        path = self.root / "out/appearances"
        self.assertEqual(score(path)["outcome"], "passed")
        nexus.target(self.root / "out/packs", "Hana").write_bytes(b"{}")
        self.assertEqual(score(path)["outcome"], "blocked")

    @unittest.skipUnless(os.getenv("OSF_IDENTITY_TEST_DOWNLOADS"), "Optional private Nexus downloads")
    def test_hana_with_stella_fallback(self):
        self.prepare_nexus("Hana")
        self.run_mock("normal", 0, "-SarahPreset", "Hana")
        path = self.root / "out/appearances"
        capture = json.loads((path / "active.json").read_text())
        face = capture["snapshot"]["actors"]["sarah"]["appearance"]
        face["hairSource"] = "Wrong.esm|861"
        face["layers"][0]["intensity"] -= 1
        face["bones"]["27"] -= .01
        (path / "active.json").write_text(json.dumps(capture))
        result = score(path)
        self.assertEqual(result["outcome"], "failed")
        failed = [c for c in result["checks"] if not c["passed"]]
        self.assertEqual(len(failed), 1)
        self.assertEqual(set(failed[0]["detail"]["differences"]), {"hairSource", "layers.Eyeliner1", "bones.27"})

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
