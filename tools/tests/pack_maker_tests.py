"""End-to-end automated verification for OSF Identity Pack Maker (HTML, JS modules, catalog, Windows local-PC helper, and C++ parity)."""

from __future__ import annotations

import base64
import importlib.util
import json
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import unittest
import urllib.error
import urllib.request
import xml.etree.ElementTree as ET
import zipfile
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
PACK_MAKER_DIR = REPO_ROOT / "tools" / "pack-maker"
SARAH_JSON = REPO_ROOT / "fixtures" / "osf-identity" / "Packs" / "osf.identity-chargen-smoke" / "Starfield.esm" / "00005983.json"
ANDREJA_NPC = REPO_ROOT / "fixtures" / "osf-identity" / "Packs" / "osf.identity-companion-smoke" / "Starfield.esm" / "000059A7.npc"
PRESET_TEST_EXE = REPO_ROOT / "build" / "windows" / "x64" / "debug" / "npc-appearance-preset-tests.exe"


class PackMakerTests(unittest.TestCase):
    def test_catalog_integrity(self) -> None:
        catalog = json.loads((PACK_MAKER_DIR / "catalog.json").read_text(encoding="utf-8"))
        self.assertEqual(catalog["schemaVersion"], 3)
        self.assertEqual(catalog["humanRace"], "Starfield.esm|347D")
        self.assertGreaterEqual(len(catalog["vanillaFaceTexHashes"]), 700)
        self.assertIn("ShatteredSpace.esm", catalog["dlcFaceTexHashes"])

        sliders = catalog["vanillaFaceSliders"]
        self.assertEqual({sex: len(ids) for sex, ids in sliders.items()}, {"F": 49, "M": 49})
        self.assertNotEqual(sliders["F"], sliders["M"])

        npcs = catalog["npcs"]
        self.assertGreaterEqual(len(npcs), 700)

        by_key = {}
        for item in npcs:
            key = (item["p"].lower(), item["id"].upper())
            self.assertNotIn(key, by_key, f"Duplicate catalog target {key}")
            by_key[key] = item
            self.assertIn(item["s"], ("F", "M"))
            self.assertRegex(item["id"], r"^[0-9A-F]{8}$")
            self.assertLessEqual(int(item["id"], 16), 0x00FFFFFF)
            self.assertNotEqual((item["p"].lower(), item["id"]), ("starfield.esm", "00000007"))
            self.assertNotIn("AUDIOONLY", item["e"].upper())
            self.assertNotIn("NOAPPEARANCEDATA", item["e"].upper())

        self.assertEqual(by_key[("starfield.esm", "00005983")]["n"], "Sarah Morgan")
        self.assertEqual(by_key[("starfield.esm", "00005983")]["s"], "F")
        self.assertEqual(by_key[("starfield.esm", "000059A7")]["n"], "Andreja")
        self.assertEqual(by_key[("starfield.esm", "00005999")]["n"], "Sam Coe")
        self.assertEqual(by_key[("starfield.esm", "00005999")]["s"], "M")
        self.assertEqual(by_key[("starfield.esm", "00005787")]["n"], "Barrett")
        self.assertEqual(by_key[("shatteredspace.esm", "0000421F")]["n"], "Tane Salavea")
        self.assertEqual(by_key[("shatteredspace.esm", "00004220")]["n"], "Sahima Ka'dic")

    def test_bundled_html_is_fresh_and_offline(self) -> None:
        checked_in = (PACK_MAKER_DIR / "OSF-Identity-Pack-Maker.html").read_bytes()
        with tempfile.TemporaryDirectory(prefix="osf-pack-html-") as tmp:
            rebuilt_path = Path(tmp) / "rebuilt.html"
            proc = subprocess.run(
                [sys.executable, str(PACK_MAKER_DIR / "build.py"), "--out", str(rebuilt_path)],
                cwd=str(REPO_ROOT),
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(proc.returncode, 0, proc.stderr + proc.stdout)
            self.assertEqual(
                checked_in,
                rebuilt_path.read_bytes(),
                "OSF-Identity-Pack-Maker.html is out of date with src/ or catalog.json; run python tools/pack-maker/build.py",
            )
        text = checked_in.decode("utf-8")
        for xml_uri in (
            "http://www.w3.org/2000/svg",
            "http://www.w3.org/2001/XMLSchema-instance",
            "http://qconsulting.ca/fo3/ModConfig5.0.xsd",
        ):
            text = text.replace(xml_uri, "")
        self.assertNotIn("http://", text)
        self.assertNotIn("https://", text)

    def test_js_unit_suite(self) -> None:
        if not shutil.which("node"):
            self.skipTest("node is not installed")
        proc = subprocess.run(
            ["node", str(REPO_ROOT / "tools" / "tests" / "pack_maker_js_tests.cjs")],
            cwd=str(REPO_ROOT),
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)

    def test_editor_mutations_pass_cpp_parser(self) -> None:
        if not shutil.which("node"):
            self.skipTest("node is not installed")
        if not PRESET_TEST_EXE.exists():
            self.skipTest(f"Missing debug preset test executable: {PRESET_TEST_EXE}")

        ck_sarah = REPO_ROOT / "fixtures" / "osf-identity" / "Presets" / "CK" / "Sarah.npc"
        cg_sarah = REPO_ROOT / "fixtures" / "osf-identity" / "Presets" / "CharGenMenu" / "Sarah.npc"
        with tempfile.TemporaryDirectory(prefix="osf-pack-editor-cpp-") as tmp:
            tmp_path = Path(tmp)
            node_script = f"""
const fs = require("node:fs");
const path = require("node:path");
const catalog = JSON.parse(fs.readFileSync({json.dumps(str(PACK_MAKER_DIR / "catalog.json"))}, "utf8"));
const editor = require({json.dumps(str(PACK_MAKER_DIR / "src" / "editor.js"))});
const outDir = {json.dumps(str(tmp_path))};

// Keep the duplicate keys in the input bytes so the two readers see the same source.
const original = fs.readFileSync({json.dumps(str(SARAH_JSON.with_name("00005638.json")))}, "utf8")
  .replace('"1": {{', '"01": {{"Nose": 0.5}}, "01": {{')
  .replace('"4":', '"04":');
if (!original.includes('"Nose"') || !original.includes('"04"')) throw Error("CharGen fixture changed");
const weightEdit = editor.updateBodyWeights("fixture.json", Buffer.from(original), catalog, {{ thin: 0.23 }});
if (!weightEdit.ok) throw Error(weightEdit.error);
fs.writeFileSync(path.join(outDir, "before.json"), original);
fs.writeFileSync(path.join(outDir, "after.json"), weightEdit.bytes);

// 1. CharGen .json: strip BOM, strip extra sliders, edit layer color/roughness/intensity, remove layer, remove mod headparts, clear body regions
let jBytes = Buffer.concat([Buffer.from([0xef, 0xbb, 0xbf]), fs.readFileSync({json.dumps(str(SARAH_JSON))})]);
jBytes = editor.applyQuickFix("00005983.json", jBytes, "strip_bom", catalog).bytes;
jBytes = editor.stripExtraFaceSliders("00005983.json", jBytes, catalog, {{ onlyZero: false }}).bytes;
jBytes = editor.updateFaceLayer("00005983.json", jBytes, catalog, 8, {{ hex: "#204080", a: 120, packedIntensity: 64 }}).bytes;
jBytes = editor.removeFaceLayer("00005983.json", jBytes, catalog, 0).bytes;
jBytes = editor.removeHeadPart("00005983.json", jBytes, catalog, {{ bucket: "chargen", index: 0 }}).bytes;
jBytes = editor.removeHeadPart("00005983.json", jBytes, catalog, {{ bucket: "chargen", index: 0 }}).bytes;
jBytes = editor.updateBodyWeights("00005983.json", jBytes, catalog, {{ thin: 0.3, muscular: 0.2, heavy: 0.1 }}).bytes;
jBytes = editor.updateBodyMorphRegions("00005983.json", jBytes, catalog, []).bytes;
fs.writeFileSync(path.join(outDir, "edited_chargen.json"), jBytes);

// 2. CK .npc: add CustomColorValue, edit intensity, clear Jewelry headpart slot, clear body regions
let ckBytes = fs.readFileSync({json.dumps(str(ck_sarah))});
ckBytes = editor.updateFaceLayer("Sarah.npc", ckBytes, catalog, 0, {{ hex: "#112233", a: 200, packedIntensity: 32 }}).bytes;
ckBytes = editor.removeHeadPart("Sarah.npc", ckBytes, catalog, {{ bucket: "unique", index: 7 }}).bytes;
ckBytes = editor.updateBodyWeights("Sarah.npc", ckBytes, catalog, {{ thin: 0.5, muscular: 0.1, heavy: 0.0 }}).bytes;
ckBytes = editor.updateBodyMorphRegions("Sarah.npc", ckBytes, catalog, []).bytes;
fs.writeFileSync(path.join(outDir, "edited_ck.npc"), ckBytes);

// 3. CharGenMenu .npc: quantize bad tint intensity + tweak layer + re-init body morph regions
const cgObj = JSON.parse(fs.readFileSync({json.dumps(str(cg_sarah))}, "utf8"));
cgObj.PostBlendFaceCustomization.LayersA[0].Intensity = 0.29;
let cgBytes = Buffer.from(JSON.stringify(cgObj));
cgBytes = editor.applyQuickFix("Sarah.npc", cgBytes, "quantize_intensities", catalog).bytes;
cgBytes = editor.updateFaceLayer("Sarah.npc", cgBytes, catalog, 1, {{ packedIntensity: 96 }}).bytes;
cgBytes = editor.updateBodyMorphRegions("Sarah.npc", cgBytes, catalog, [0.1, 0.2, 0.3, 0.4, 0.5]).bytes;
fs.writeFileSync(path.join(outDir, "edited_cg.npc"), cgBytes);
"""
            gen = subprocess.run(
                ["node", "-e", node_script],
                cwd=str(REPO_ROOT),
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(gen.returncode, 0, gen.stdout + gen.stderr)

            comparison = subprocess.run(
                [str(PRESET_TEST_EXE), "--weight-edit", str(tmp_path / "before.json"), str(tmp_path / "after.json")],
                cwd=REPO_ROOT, capture_output=True, text=True,
            )
            self.assertEqual(comparison.returncode, 0, comparison.stdout + comparison.stderr)

            for fname in ("edited_chargen.json", "edited_ck.npc", "edited_cg.npc"):
                cpp_proc = subprocess.run(
                    [str(PRESET_TEST_EXE), str(tmp_path / fname)],
                    cwd=str(REPO_ROOT),
                    capture_output=True,
                    text=True,
                    check=False,
                )
                self.assertEqual(cpp_proc.returncode, 0, f"C++ parser rejected {fname}:\n{cpp_proc.stdout}\n{cpp_proc.stderr}")

    def test_fomod_xml_is_well_formed_and_matches_schema_order(self) -> None:
        if not shutil.which("node"):
            self.skipTest("node is not installed")
        node_script = f"""
const fs = require("node:fs");
const catalog = JSON.parse(fs.readFileSync({json.dumps(str(PACK_MAKER_DIR / "catalog.json"))}, "utf8"));
const validator = require({json.dumps(str(PACK_MAKER_DIR / "src" / "validator.js"))});
const editor = require({json.dumps(str(PACK_MAKER_DIR / "src" / "editor.js"))});
const fomod = require({json.dumps(str(PACK_MAKER_DIR / "src" / "fomod.js"))});
const sarahBytes = fs.readFileSync({json.dumps(str(SARAH_JSON))});
const andrejaBytes = fs.readFileSync({json.dumps(str(ANDREJA_NPC))});
const entries = [
  {{
    sourceFileName: "00005983.json",
    meta: validator.validatePresetFile("00005983.json", sarahBytes, catalog).meta,
    inspection: editor.inspectPreset("00005983.json", sarahBytes, catalog),
    target: {{ name: "Sarah Morgan", plugin: "Starfield.esm", localFormId: "00005983", group: "companion", tag: "Constellation", manual: false }}
  }},
  {{
    sourceFileName: "00004220.npc",
    meta: validator.validatePresetFile("00004220.npc", andrejaBytes, catalog).meta,
    inspection: editor.inspectPreset("00004220.npc", andrejaBytes, catalog),
    target: {{ name: "Sahima Ka'dic", plugin: "ShatteredSpace.esm", localFormId: "00004220", group: "crew", tag: "Shattered Space", manual: false }}
  }}
];
const files = fomod.buildFomodFiles("Ozooma_Companions", entries, {{
  author: "O'Malley & Friends",
  version: "1.0.0",
  summary: "Clean <Sarah> & Sahima pack"
}});
process.stdout.write(JSON.stringify(files));
"""
        proc = subprocess.run(
            ["node", "-e", node_script],
            cwd=str(REPO_ROOT),
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        files = {item["name"]: item["data"] for item in json.loads(proc.stdout)}
        self.assertEqual(sorted(files.keys()), ["fomod/ModuleConfig.xml", "fomod/info.xml"])

        info_root = ET.fromstring(files["fomod/info.xml"])
        self.assertEqual(info_root.tag, "fomod")
        self.assertEqual(info_root.findtext("Name"), "Ozooma_Companions")
        self.assertEqual(info_root.findtext("Author"), "O'Malley & Friends")
        self.assertEqual(info_root.find("Version").attrib.get("MachineVersion"), "1.0.0.0")

        cfg_root = ET.fromstring(files["fomod/ModuleConfig.xml"])
        self.assertEqual(cfg_root.tag, "config")
        self.assertEqual([c.tag for c in cfg_root], ["moduleName", "requiredInstallFiles", "installSteps"])
        self.assertEqual(cfg_root.findtext("moduleName"), "Ozooma_Companions")

        req_files = cfg_root.findall("requiredInstallFiles/file")
        self.assertEqual(len(req_files), 1)
        self.assertEqual(req_files[0].attrib["source"], r"SFSE\Plugins\OSF\Identity\Packs\Ozooma_Companions\README.txt")
        self.assertEqual(req_files[0].attrib["destination"], req_files[0].attrib["source"])

        groups = cfg_root.findall("installSteps/installStep/optionalFileGroups/group")
        self.assertEqual(len(groups), 2)
        self.assertEqual([g.attrib["type"] for g in groups], ["SelectAny", "SelectAny"])

        plugins = cfg_root.findall(".//plugin")
        self.assertEqual([p.attrib["name"] for p in plugins], ["Sarah Morgan", "Sahima Ka'dic"])
        for plugin in plugins:
            self.assertEqual([c.tag for c in plugin], ["description", "files", "typeDescriptor"])
            self.assertEqual(plugin.find("typeDescriptor/type").attrib["name"], "Recommended")
            file_nodes = plugin.findall("files/file")
            self.assertEqual(len(file_nodes), 1)
            self.assertEqual(file_nodes[0].attrib["source"], file_nodes[0].attrib["destination"])

    def test_headless_browser_ui_suite(self) -> None:
        if not shutil.which("node"):
            self.skipTest("node is not installed")
        edge_candidates = [
            Path(r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe"),
            Path(r"C:\Program Files\Microsoft\Edge\Application\msedge.exe"),
            Path(r"C:\Program Files\Google\Chrome\Application\chrome.exe"),
        ]
        if not any(p.exists() for p in edge_candidates):
            self.skipTest("No Edge/Chrome binary available for headless UI test")
        proc = subprocess.run(
            ["node", str(REPO_ROOT / "tools" / "tests" / "pack_maker_ui_tests.cjs")],
            cwd=str(REPO_ROOT),
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)

    def test_windows_local_pc_helper(self) -> None:
        if sys.platform != "win32":
            self.skipTest("osf-pack-maker.ps1 targets Windows")
        ps_script = PACK_MAKER_DIR / "osf-pack-maker.ps1"
        shells = [s for s in ("pwsh", "powershell.exe") if shutil.which(s)]
        if not shells:
            self.skipTest("PowerShell not available")

        with tempfile.TemporaryDirectory(prefix="osf-pack-helper-") as tmp:
            tmp_path = Path(tmp)

            # 1. -CheckLog on both PS7 and Windows PS5.1 (including apostrophes, multi-line Glaze error, OverlayRuntime warning, release winner note)
            sample_log = tmp_path / "OSF Identity.log"
            sample_log.write_text(
                "\n".join(
                    [
                        "[08:28:12.499] [54312] [I] OSF Identity v1.0.0.0",
                        "[08:28:49.390] [11372] [W] [PackScanner] preset issue: Bad/Starfield.esm/00005983.json:12: invalid_json (1:12: expected_comma",
                        "   {\"Name\": \"Bad\"}",
                        "         ^)",
                        "[08:28:49.410] [11372] [W] [PackScanner] preset rejected: preset='Sarah_Alt/Starfield.esm/00005983.json' unresolved dependency field='Dependencies' value='ExampleHairMod.esm' code='headpart_not_valid_for_race' detail='head-part's valid-races form list excludes the resolved race'",
                        *(
                            f"[08:28:49.411] [11372] [W] [PackScanner] preset rejected: preset='Sliders/Starfield.esm/00005983.json' unresolved dependency field='FacialBoneRegionDataA.SlidersA.ID' value='{slider}' code='bone_slider_not_found' detail='ID is absent from the race/sex chargen descriptor map'"
                            for slider in (92, 128)
                        ),
                        "[08:28:49.420] [11372] [I] [PackScanner] preset selection overview: 2 valid, 1 winning, 1 shadowed",
                        "[08:28:49.422] [11372] [I] [PackScanner] preset loser: base=0x000059A7 target Starfield.esm:000059A7 pack='Z_Andreja's_Pack' preset='Z_Andreja's_Pack/Starfield.esm/000059A7.npc' is shadowed by alphabetically earlier pack='A_Andreja's_Pack' preset='A_Andreja's_Pack/Starfield.esm/000059A7.npc'",
                        "[08:28:49.431] [11372] [I] [PackScanner] startup scan complete; overlay runtime armed",
                        "[08:29:01.000] [11372] [W] [OverlayRuntime] face-texture composition timed out for base=0x000059A7, disabling base",
                    ]
                ),
                encoding="utf-8",
            )
            for sh in shells:
                proc = subprocess.run(
                    [sh, "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(ps_script), "-CheckLog", "-LogPath", str(sample_log)],
                    cwd=str(REPO_ROOT),
                    capture_output=True,
                    text=True,
                    check=False,
                )
                self.assertEqual(proc.returncode, 0, f"{sh} failed: {proc.stdout}\n{proc.stderr}")
                self.assertIn("Andreja (Starfield.esm:000059A7)", proc.stdout)
                self.assertIn("[SHADOWED]", proc.stdout)
                self.assertIn("A_Andreja's_Pack", proc.stdout)
                self.assertIn("ExampleHairMod.esm", proc.stdout)
                self.assertIn("invalid_json", proc.stdout)
                self.assertEqual(proc.stdout.count("(bone_slider_not_found)"), 1)
                self.assertIn("[92, 128]", proc.stdout)
                self.assertIn("Install the face slider mod", proc.stdout)
                self.assertIn("Runtime Warnings (1):", proc.stdout)
                self.assertIn("Active Winners (1): Release logs record", proc.stdout)

            current_log = tmp_path / "selection.log"
            current_log.write_text(
                sample_log.read_text(encoding="utf-8")
                .replace("2 valid, 1 winning, 1 shadowed", "1 winning, 1 unevaluated")
                .replace("by alphabetically earlier pack=", "by pack=")
                .replace("preset='A_Andreja's_Pack/Starfield.esm/000059A7.npc'", "preset='A_Andreja's_Pack/Starfield.esm/000059A7.npc' reason=priority"),
                encoding="utf-8",
            )
            for sh in shells:
                proc = subprocess.run(
                    [sh, "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(ps_script), "-CheckLog", "-LogPath", str(current_log)],
                    cwd=str(REPO_ROOT), capture_output=True, text=True, check=True,
                )
                self.assertIn("1 winning, 1 unevaluated", proc.stdout)
                self.assertIn("Active Winners (1)", proc.stdout)
                self.assertIn("Pack priority wins", proc.stdout)
                self.assertNotIn("rename", proc.stdout)

            # 2. Fake MO2 environment + Game Data tested on BOTH pwsh and Windows PowerShell 5.1
            for idx, sh in enumerate(shells):
                sh_root = tmp_path / f"env_{idx}"
                fake_data = sh_root / "GameData"
                (fake_data / "SFSE" / "Plugins" / "Chargen" / "Presets").mkdir(parents=True)
                (fake_data / "Starfield.esm").write_bytes(b"TES4")
                (fake_data / "SFSE" / "Plugins" / "Chargen" / "Presets" / "MyExport.json").write_bytes(SARAH_JSON.read_bytes())

                fake_mo2 = sh_root / "MO2" / "mods"
                fake_mo2.mkdir(parents=True)

                # Pre-install an alphabetically earlier Sarah pack
                earlier_dir = fake_mo2 / "EarlierMod" / "SFSE" / "Plugins" / "OSF" / "Identity" / "Packs" / "00_Earlier_Sarah" / "Starfield.esm"
                earlier_dir.mkdir(parents=True)
                (earlier_dir / "00005983.npc").write_bytes(ANDREJA_NPC.read_bytes())

                # -FindPresets finds MyExport.json in fake_data
                proc_find = subprocess.run(
                    [sh, "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(ps_script), "-FindPresets", "-ModsPath", str(fake_mo2), "-GameDataPath", str(fake_data)],
                    cwd=str(REPO_ROOT),
                    capture_output=True,
                    text=True,
                    check=False,
                )
                self.assertEqual(proc_find.returncode, 0, f"{sh}: {proc_find.stdout}\n{proc_find.stderr}")
                self.assertIn("MyExport.json", proc_find.stdout)

                # Build a valid Pack Maker ZIP for Sarah (referencing ExampleHairMod.esm which is absent from fake_data!)
                pack_zip = sh_root / "ZZ_Later_Sarah.zip"
                with zipfile.ZipFile(pack_zip, "w", compression=zipfile.ZIP_DEFLATED) as zf:
                    zf.writestr("SFSE/Plugins/OSF/Identity/Packs/ZZ_Later_Sarah/Starfield.esm/00005983.json", SARAH_JSON.read_bytes())
                    zf.writestr("SFSE/Plugins/OSF/Identity/Packs/ZZ_Later_Sarah/README.txt", "Pack readme")

                # -InstallZip installs cleanly AND immediately catches alphabetical conflict + missing ExampleHairMod.esm!
                proc_install = subprocess.run(
                    [
                        sh, "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(ps_script),
                        "-InstallZip", str(pack_zip),
                        "-ModsPath", str(fake_mo2),
                        "-GameDataPath", str(fake_data),
                    ],
                    cwd=str(REPO_ROOT),
                    capture_output=True,
                    text=True,
                    check=False,
                )
                self.assertEqual(proc_install.returncode, 0, f"{sh}: {proc_install.stdout}\n{proc_install.stderr}")
                installed_file = fake_mo2 / "ZZ_Later_Sarah" / "SFSE" / "Plugins" / "OSF" / "Identity" / "Packs" / "ZZ_Later_Sarah" / "Starfield.esm" / "00005983.json"
                self.assertTrue(installed_file.exists())
                self.assertEqual(installed_file.read_bytes(), SARAH_JSON.read_bytes())
                self.assertIn("[CONFLICT] Sarah Morgan (Starfield.esm:00005983)", proc_install.stdout)
                self.assertIn("WINNER:   00_Earlier_Sarah", proc_install.stdout)
                self.assertIn("SHADOWED: ZZ_Later_Sarah", proc_install.stdout)
                self.assertIn("ExampleHairMod.esm", proc_install.stdout)

                # Cross-check installed preset with real C++ loader if built
                if idx == 0 and PRESET_TEST_EXE.exists():
                    cpp_proc = subprocess.run([str(PRESET_TEST_EXE), str(installed_file)], cwd=str(REPO_ROOT), capture_output=True, text=True, check=False)
                    self.assertEqual(cpp_proc.returncode, 0, cpp_proc.stdout + cpp_proc.stderr)

                # Re-install without -Force must fail closed
                proc_dup = subprocess.run(
                    [sh, "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(ps_script), "-InstallZip", str(pack_zip), "-ModsPath", str(fake_mo2), "-GameDataPath", str(fake_data)],
                    cwd=str(REPO_ROOT),
                    capture_output=True,
                    text=True,
                    check=False,
                )
                self.assertNotEqual(proc_dup.returncode, 0)

                # Malicious pack ZIPs (pack name '.', disallowed binary, outside Packs/, stray fomod file) must fail closed even with -Force
                sentinel = fake_mo2 / "EarlierMod" / "SFSE" / "Plugins" / "OSF" / "Identity" / "Packs" / "00_Earlier_Sarah" / "Starfield.esm" / "00005983.npc"
                for bad_name, bad_entry in [
                    ("dot_pack.zip", "SFSE/Plugins/OSF/Identity/Packs/./Starfield.esm/00005983.json"),
                    ("outside.zip", "evil.txt"),
                    ("dll_leak.zip", "SFSE/Plugins/OSF/Identity/Packs/GoodPack/evil.dll"),
                    ("fomod_stray.zip", "fomod/stray.txt"),
                    ("traversal.zip", "SFSE/Plugins/OSF/Identity/Packs/GoodPack/../../escape.txt"),
                ]:
                    bad_zip = sh_root / bad_name
                    with zipfile.ZipFile(bad_zip, "w", compression=zipfile.ZIP_DEFLATED) as zf:
                        if bad_name != "dot_pack.zip":
                            zf.writestr("SFSE/Plugins/OSF/Identity/Packs/GoodPack/Starfield.esm/00005983.json", SARAH_JSON.read_bytes())
                        zf.writestr(bad_entry, SARAH_JSON.read_bytes())
                    proc_bad = subprocess.run(
                        [sh, "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(ps_script), "-InstallZip", str(bad_zip), "-ModsPath", str(fake_mo2), "-GameDataPath", str(fake_data), "-Force"],
                        cwd=str(REPO_ROOT),
                        capture_output=True,
                        text=True,
                        check=False,
                    )
                    self.assertNotEqual(proc_bad.returncode, 0, f"{sh} should reject {bad_name}")
                    self.assertTrue(sentinel.exists(), f"{sh} must not delete existing mods when rejecting {bad_name}")

                # Valid FOMOD pack ZIP installs all NPCs cleanly without copying fomod/*.xml into MO2 mod root
                fomod_zip = sh_root / "Fomod_Pack.zip"
                with zipfile.ZipFile(fomod_zip, "w", compression=zipfile.ZIP_DEFLATED) as zf:
                    zf.writestr("fomod/info.xml", "<fomod><Name>Fomod_Pack</Name></fomod>")
                    zf.writestr("fomod/ModuleConfig.xml", "<config><moduleName>Fomod_Pack</moduleName></config>")
                    zf.writestr("SFSE/Plugins/OSF/Identity/Packs/Fomod_Pack/Starfield.esm/00005983.json", SARAH_JSON.read_bytes())
                    zf.writestr("SFSE/Plugins/OSF/Identity/Packs/Fomod_Pack/Starfield.esm/000059A7.npc", ANDREJA_NPC.read_bytes())
                    zf.writestr("SFSE/Plugins/OSF/Identity/Packs/Fomod_Pack/README.txt", "FOMOD pack readme")
                proc_fomod = subprocess.run(
                    [sh, "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(ps_script), "-InstallZip", str(fomod_zip), "-ModsPath", str(fake_mo2), "-GameDataPath", str(fake_data)],
                    cwd=str(REPO_ROOT),
                    capture_output=True,
                    text=True,
                    check=False,
                )
                self.assertEqual(proc_fomod.returncode, 0, f"{sh}: {proc_fomod.stdout}\n{proc_fomod.stderr}")
                self.assertIn("includes a FOMOD installer", proc_fomod.stdout)
                self.assertTrue((fake_mo2 / "Fomod_Pack" / "SFSE" / "Plugins" / "OSF" / "Identity" / "Packs" / "Fomod_Pack" / "Starfield.esm" / "00005983.json").exists())
                self.assertFalse((fake_mo2 / "Fomod_Pack" / "fomod").exists(), f"{sh} must not copy fomod/ metadata into MO2 mod dir")

                # Valid .ref Distribution Pack ZIP installs cleanly and participates in conflict checking
                ref_zip = sh_root / "Example_Dist_Pack.zip"
                with zipfile.ZipFile(ref_zip, "w", compression=zipfile.ZIP_DEFLATED) as zf:
                    zf.writestr("SFSE/Plugins/OSF/Identity/Packs/Example_Dist_Pack/Starfield.esm/00005983.ref", "MyExport.json\n")
                    zf.writestr("SFSE/Plugins/OSF/Identity/Packs/Example_Dist_Pack/README.txt", "Distribution pack")
                proc_ref = subprocess.run(
                    [sh, "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(ps_script), "-InstallZip", str(ref_zip), "-ModsPath", str(fake_mo2), "-GameDataPath", str(fake_data)],
                    cwd=str(REPO_ROOT),
                    capture_output=True,
                    text=True,
                    check=False,
                )
                self.assertEqual(proc_ref.returncode, 0, f"{sh}: {proc_ref.stdout}\n{proc_ref.stderr}")
                installed_ref = fake_mo2 / "Example_Dist_Pack" / "SFSE" / "Plugins" / "OSF" / "Identity" / "Packs" / "Example_Dist_Pack" / "Starfield.esm" / "00005983.ref"
                self.assertTrue(installed_ref.exists())
                self.assertEqual(installed_ref.read_text(encoding="utf-8"), "MyExport.json\n")
                self.assertIn("SHADOWED: Example_Dist_Pack", proc_ref.stdout)

                # -CheckConflicts ordinal ASCII ordering matches C++ ManagerConfig.cpp ('a-z' < 'a_z' < 'aa')
                # and JSON without Dependencies property does not crash under Set-StrictMode.
                ord_packs = sh_root / "OrdinalPacks"
                for pname in ("aa_pack", "a_pack", "a-pack"):
                    pdir = ord_packs / pname / "Starfield.esm"
                    pdir.mkdir(parents=True)
                    if pname == "a-pack":
                        (pdir / "00005983.json").write_text('{"Version": 2}', encoding="utf-8")
                    else:
                        (pdir / "00005983.npc").write_bytes(ANDREJA_NPC.read_bytes())
                proc_ord = subprocess.run(
                    [sh, "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(ps_script), "-CheckConflicts", "-PacksPath", str(ord_packs), "-GameDataPath", str(fake_data)],
                    cwd=str(REPO_ROOT),
                    capture_output=True,
                    text=True,
                    check=False,
                )
                self.assertEqual(proc_ord.returncode, 0, f"{sh}: {proc_ord.stdout}\n{proc_ord.stderr}")
                self.assertIn("WINNER:   a-pack", proc_ord.stdout)
                self.assertIn("SHADOWED: a_pack", proc_ord.stdout)
                self.assertIn("SHADOWED: aa_pack", proc_ord.stdout)
                self.assertNotIn("Could not parse JSON", proc_ord.stdout)

                # 3. -ExtractArchive unpacks presets cleanly and skips manifest.json
                nexus_arc = sh_root / "NexusPresetDownload.zip"
                with zipfile.ZipFile(nexus_arc, "w", compression=zipfile.ZIP_DEFLATED) as zf:
                    zf.writestr("Data/SFSE/Plugins/CharGenMenu/Presets/Example_Sarah.json", SARAH_JSON.read_bytes())
                    zf.writestr("Data/manifest.json", '{"ignored": true}')
                out_dir = sh_root / "extracted"
                proc_ext = subprocess.run(
                    [sh, "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(ps_script), "-ExtractArchive", str(nexus_arc), "-OutDir", str(out_dir)],
                    cwd=str(REPO_ROOT),
                    capture_output=True,
                    text=True,
                    check=False,
                )
                self.assertEqual(proc_ext.returncode, 0, f"{sh}: {proc_ext.stdout}\n{proc_ext.stderr}")
                self.assertTrue((out_dir / "Example_Sarah.json").exists())
                self.assertFalse((out_dir / "manifest.json").exists())

            # 4. .cmd wrapper propagates non-zero exit code on failure (both passthrough and drag-and-drop with pause)
            cmd_path = PACK_MAKER_DIR / "OSF-Identity-Pack-Maker.cmd"
            if shutil.which("cmd.exe"):
                proc_cmd = subprocess.run(
                    ["cmd.exe", "/c", str(cmd_path), "-CheckLog", "-LogPath", str(tmp_path / "does-not-exist.log")],
                    cwd=str(REPO_ROOT),
                    capture_output=True,
                    text=True,
                    check=False,
                )
                self.assertNotEqual(proc_cmd.returncode, 0)
                bad_drop_zip = tmp_path / "not-a-pack.zip"
                with zipfile.ZipFile(bad_drop_zip, "w", compression=zipfile.ZIP_DEFLATED) as zf:
                    zf.writestr("readme.txt", "not a pack")
                proc_drop = subprocess.run(
                    ["cmd.exe", "/c", str(cmd_path), str(bad_drop_zip)],
                    cwd=str(REPO_ROOT),
                    input="\n",
                    capture_output=True,
                    text=True,
                    check=False,
                )
                self.assertNotEqual(proc_drop.returncode, 0, f".cmd drop should preserve failure exit code: {proc_drop.stdout}\n{proc_drop.stderr}")

    def test_mo2_live_bridge_server(self) -> None:
        if sys.platform != "win32":
            self.skipTest("osf-pack-maker.ps1 targets Windows")
        ps_script = PACK_MAKER_DIR / "osf-pack-maker.ps1"
        shells = [s for s in ("pwsh", "powershell.exe") if shutil.which(s)]
        if not shells:
            self.skipTest("PowerShell not available")

        sarah_bytes = SARAH_JSON.read_bytes()

        def http_req(url: str, method: str = "GET", headers: dict[str, str] | None = None, body: bytes | None = None) -> tuple[int, bytes]:
            req = urllib.request.Request(url, data=body, headers=headers or {}, method=method)
            try:
                with urllib.request.urlopen(req, timeout=10) as resp:
                    return resp.status, resp.read()
            except urllib.error.HTTPError as exc:
                try:
                    return exc.code, exc.read()
                finally:
                    exc.close()

        with tempfile.TemporaryDirectory(prefix="osf-pack-bridge-") as tmp:
            tmp_path = Path(tmp)
            for idx, sh in enumerate(shells):
                env_root = tmp_path / f"bridge_{idx}"
                fake_data = env_root / "Data"
                (fake_data / "SFSE" / "Plugins" / "Chargen" / "Presets").mkdir(parents=True)
                (fake_data / "SFSE" / "Plugins" / "OSF" / "Identity" / "Packs" / "00_Existing_Sarah" / "Starfield.esm").mkdir(parents=True)
                (fake_data / "Textures" / "actors" / "human" / "faces" / "chargen" / "postblenddetails" / "lipstick1").mkdir(parents=True)
                (fake_data / "Strings").mkdir(parents=True)

                (fake_data / "SFSE" / "Plugins" / "OSF Identity.dll").write_bytes(b"MZ")
                (fake_data / "SFSE" / "Plugins" / "sfee.dll").write_bytes(b"MZ")
                (fake_data / "Starfield.esm").write_bytes(b"TES4")
                (fake_data / "EnabledHair.esm").write_bytes(b"TES4_ENABLED_MOD")
                (fake_data / "Strings" / "EnabledHair_en.strings").write_bytes(b"\x00\x00\x00\x00\x00\x00\x00\x00")
                (fake_data / "DisabledMod.esm").write_bytes(b"TES4_DISABLED_MOD")
                (fake_data / "Textures" / "actors" / "human" / "faces" / "chargen" / "postblenddetails" / "lipstick1" / "present_custom.dds").write_bytes(b"DDS ")
                (fake_data / "SFSE" / "Plugins" / "Chargen" / "Presets" / "MyCharGen.json").write_bytes(sarah_bytes)
                (fake_data / "SFSE" / "Plugins" / "OSF" / "Identity" / "Packs" / "00_Existing_Sarah" / "Starfield.esm" / "00005983.json").write_bytes(sarah_bytes)

                plugins_txt = env_root / "Plugins.txt"
                plugins_txt.write_text("# Starfield Plugins\n*EnabledHair.esm\nDisabledMod.esm\n", encoding="utf-8")
                fake_log = env_root / "OSF Identity.log"
                fake_log.write_text("[08:28:12.499] [1] [I] OSF Identity v1.0.0.0\n[08:28:13.000] [1] [I] [PackScanner] startup scan complete; overlay runtime armed\n", encoding="utf-8")

                proc = subprocess.Popen(
                    [
                        sh, "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(ps_script),
                        "-Serve", "-NoBrowser",
                        "-GameDataPath", str(fake_data),
                        "-PluginsTxtPath", str(plugins_txt),
                        "-LogPath", str(fake_log),
                    ],
                    cwd=str(REPO_ROOT),
                    stdout=subprocess.PIPE,
                    stderr=subprocess.PIPE,
                    text=True,
                )
                try:
                    ready_url = None
                    assert proc.stdout is not None
                    for _ in range(40):
                        line = proc.stdout.readline()
                        if not line:
                            break
                        m = re.search(r"\[OSF-BRIDGE-READY\] url=(http://127\.0\.0\.1:\d+/\?token=[0-9a-f]+)", line)
                        if m:
                            ready_url = m.group(1)
                            break
                    if ready_url is None:
                        err_out = proc.stderr.read() if proc.stderr else ""
                        self.fail(f"{sh} bridge failed to start: {err_out}")
                    base_url, token = ready_url.split("/?token=")
                    auth = {"X-OSF-Token": token}

                    # 1. HTML served on GET /; auth + origin checks enforced on /api/*
                    code, html_body = http_req(base_url + "/")
                    self.assertEqual(code, 200)
                    self.assertIn(b"OSF Identity", html_body)

                    code, _ = http_req(base_url + "/api/status")
                    self.assertEqual(code, 403, f"{sh}: missing token must be rejected")

                    code, _ = http_req(base_url + "/api/status", headers={**auth, "Origin": "https://evil.example"})
                    self.assertEqual(code, 403, f"{sh}: cross-origin header must be rejected")

                    # 2. Live status snapshot
                    code, body = http_req(base_url + "/api/status", headers=auth)
                    self.assertEqual(code, 200, body.decode("utf-8", "replace"))
                    st = json.loads(body.decode("utf-8"))
                    self.assertTrue(st["ok"])
                    self.assertTrue(st["osfIdentityInstalled"])
                    self.assertTrue(st["pluginsTxtFound"])
                    self.assertEqual(st["enabledPluginCount"], 2)  # Starfield.esm + EnabledHair.esm
                    self.assertEqual(st["disabledPluginCount"], 1)  # DisabledMod.esm
                    self.assertEqual(len(st["activePacks"]), 1)
                    self.assertEqual(st["activePacks"][0]["packName"], "00_Existing_Sarah")
                    self.assertTrue(st["logAvailable"])
                    mod_map = {m["name"]: m for m in st["moddedPlugins"]}
                    self.assertEqual(mod_map["EnabledHair.esm"]["status"], "enabled")
                    self.assertTrue(mod_map["EnabledHair.esm"]["hasStrings"])
                    self.assertEqual(mod_map["DisabledMod.esm"]["status"], "disabled")

                    # 3. Live asset & active-pack conflict check
                    check_payload = json.dumps({
                        "packName": "My_Sarah_Pack",
                        "plugins": ["Starfield.esm", "EnabledHair.esm", "DisabledMod.esm", "MissingMod.esm"],
                        "textures": [
                            "textures/actors/human/faces/chargen/postblenddetails/lipstick1/present_custom.dds",
                            "textures/actors/human/faces/chargen/postblenddetails/lipstick1/missing_custom.dds",
                        ],
                        "targets": [{"plugin": "Starfield.esm", "localFormId": "00005983"}],
                    }).encode("utf-8")
                    code, body = http_req(base_url + "/api/check-assets", method="POST", headers={**auth, "Content-Type": "application/json"}, body=check_payload)
                    self.assertEqual(code, 200, body.decode("utf-8", "replace"))
                    chk = json.loads(body.decode("utf-8"))
                    p_status = {x["plugin"]: x["status"] for x in chk["plugins"]}
                    self.assertEqual(p_status, {
                        "Starfield.esm": "enabled",
                        "EnabledHair.esm": "enabled",
                        "DisabledMod.esm": "disabled",
                        "MissingMod.esm": "missing",
                    })
                    t_status = {x["texture"]: x["status"] for x in chk["textures"]}
                    self.assertEqual(t_status["textures/actors/human/faces/chargen/postblenddetails/lipstick1/present_custom.dds"], "found_loose")
                    self.assertEqual(t_status["textures/actors/human/faces/chargen/postblenddetails/lipstick1/missing_custom.dds"], "not_found_loose")
                    self.assertEqual(chk["targets"][0]["shadowedBy"], "00_Existing_Sarah")

                    # Higher-priority pack beats 00_Existing_Sarah
                    beat_payload = json.dumps({
                        "packName": "00_AAA_Override",
                        "plugins": [],
                        "textures": [],
                        "targets": [{"plugin": "Starfield.esm", "localFormId": "00005983"}],
                    }).encode("utf-8")
                    code, body = http_req(base_url + "/api/check-assets", method="POST", headers={**auth, "Content-Type": "application/json"}, body=beat_payload)
                    self.assertEqual(code, 200)
                    beat_chk = json.loads(body.decode("utf-8"))
                    self.assertEqual(beat_chk["targets"][0]["shadowedBy"], "")
                    self.assertEqual(beat_chk["targets"][0]["beatsPacks"], ["00_Existing_Sarah"])

                    # 4. Presets, pack files, plugins, log, and traversal rejection
                    code, body = http_req(base_url + "/api/preset-file?source=data&name=MyCharGen.json", headers=auth)
                    self.assertEqual(code, 200)
                    self.assertEqual(body, sarah_bytes)
                    code, _ = http_req(base_url + "/api/preset-file?source=data&name=../evil.json", headers=auth)
                    self.assertEqual(code, 400)

                    code, body = http_req(base_url + "/api/pack-file?pack=00_Existing_Sarah&plugin=Starfield.esm&file=00005983.json", headers=auth)
                    self.assertEqual(code, 200)
                    self.assertEqual(body, sarah_bytes)

                    code, body = http_req(base_url + "/api/plugin-file?name=EnabledHair.esm", headers=auth)
                    self.assertEqual(code, 200)
                    self.assertEqual(body, b"TES4_ENABLED_MOD")

                    code, body = http_req(base_url + "/api/log", headers=auth)
                    self.assertEqual(code, 200)
                    self.assertIn("overlay runtime armed", json.loads(body.decode("utf-8"))["text"])

                    # 5. Direct save-pack (BOM-free + C++ parser check + 409 overwrite guard + disallowed entry rejection)
                    bad_save = json.dumps({
                        "packName": "Bad_Pack",
                        "files": [{"relPath": "evil.dll", "base64": base64.b64encode(b"MZ").decode("ascii")}],
                    }).encode("utf-8")
                    code, _ = http_req(base_url + "/api/save-pack", method="POST", headers={**auth, "Content-Type": "application/json"}, body=bad_save)
                    self.assertEqual(code, 400)

                    good_save = json.dumps({
                        "packName": "Saved_Live_Pack",
                        "overwrite": False,
                        "files": [
                            {"relPath": "Starfield.esm/00005983.json", "base64": base64.b64encode(sarah_bytes).decode("ascii")},
                            {"relPath": "README.txt", "base64": base64.b64encode(b"Saved from live bridge\n").decode("ascii")},
                        ],
                    }).encode("utf-8")
                    code, body = http_req(base_url + "/api/save-pack", method="POST", headers={**auth, "Content-Type": "application/json"}, body=good_save)
                    self.assertEqual(code, 200, body.decode("utf-8", "replace"))
                    saved_preset = fake_data / "SFSE" / "Plugins" / "OSF" / "Identity" / "Packs" / "Saved_Live_Pack" / "Starfield.esm" / "00005983.json"
                    self.assertTrue(saved_preset.exists())
                    self.assertEqual(saved_preset.read_bytes(), sarah_bytes, f"{sh} must preserve exact BOM-free preset bytes")

                    if idx == 0 and PRESET_TEST_EXE.exists():
                        cpp_proc = subprocess.run([str(PRESET_TEST_EXE), str(saved_preset)], cwd=str(REPO_ROOT), capture_output=True, text=True, check=False)
                        self.assertEqual(cpp_proc.returncode, 0, cpp_proc.stdout + cpp_proc.stderr)

                    # Re-saving without overwrite must return 409 Conflict
                    code, body = http_req(base_url + "/api/save-pack", method="POST", headers={**auth, "Content-Type": "application/json"}, body=good_save)
                    self.assertEqual(code, 409)
                    self.assertTrue(json.loads(body.decode("utf-8"))["alreadyExists"])

                    # 6. Clean shutdown
                    code, _ = http_req(base_url + "/api/shutdown", method="POST", headers=auth)
                    self.assertEqual(code, 200)
                    rc = proc.wait(timeout=10)
                    self.assertEqual(rc, 0, f"{sh} bridge did not exit cleanly after /api/shutdown")
                finally:
                    if proc.poll() is None:
                        proc.kill()
                        proc.wait(timeout=5)
                    if proc.stdout:
                        proc.stdout.close()
                    if proc.stderr:
                        proc.stderr.close()

    def test_mo2_native_python_plugin(self) -> None:
        plugin_path = PACK_MAKER_DIR / "mo2-plugin" / "osf_identity_pack_maker.py"
        html_path = PACK_MAKER_DIR / "OSF-Identity-Pack-Maker.html"
        self.assertTrue(plugin_path.is_file(), f"Missing MO2 plugin: {plugin_path}")
        spec = importlib.util.spec_from_file_location("osf_identity_pack_maker", str(plugin_path))
        assert spec is not None and spec.loader is not None
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)

        # 1. Pure helpers parity & HTML auto-discovery
        self.assertLess(mod.compare_pack_id_ordinal("a-pack", "a_pack"), 0)
        self.assertLess(mod.compare_pack_id_ordinal("a_pack", "aa_pack"), 0)
        self.assertTrue(mod.is_safe_pack_name("00_Custom_Mix"))
        self.assertFalse(mod.is_safe_pack_name("CON"))
        self.assertFalse(mod.is_safe_pack_name("../escape"))
        self.assertTrue(mod.is_plugin_name("Starfield.esm"))
        self.assertFalse(mod.is_plugin_name("bad.dll"))
        self.assertEqual(mod.parse_local_form_id("5983"), 0x5983)
        self.assertIsNone(mod.parse_local_form_id("01000001"))
        found_html = mod.locate_pack_maker_html(None, "", plugin_path)
        self.assertEqual(found_html, html_path.resolve())

        sarah_bytes = SARAH_JSON.read_bytes()

        class FakeDir:
            def __init__(self, p: Path) -> None:
                self._p = p

            def absolutePath(self) -> str:
                return str(self._p)

        class FakeMod:
            def __init__(self, name: str, p: Path) -> None:
                self._name = name
                self._p = p

            def name(self) -> str:
                return self._name

            def absolutePath(self) -> str:
                return str(self._p)

        class FakeModList:
            def __init__(self, mods_root: Path, initial_active: dict[str, bool]) -> None:
                self._mods_root = mods_root
                self._active = dict(initial_active)
                self._order = list(initial_active.keys())
                self.activated_calls: list[tuple[str, bool]] = []

            def rescan(self) -> None:
                if not self._mods_root.is_dir():
                    return
                for child in sorted(self._mods_root.iterdir(), key=lambda x: x.name.lower()):
                    if child.is_dir() and child.name not in self._active:
                        self._active[child.name] = False
                        self._order.append(child.name)

            def allModsByProfilePriority(self) -> list[str]:
                return list(self._order)

            def state(self, name: str) -> int:
                return 0x2 if self._active.get(name, False) else 0x0

            def getMod(self, name: str) -> FakeMod | None:
                p = self._mods_root / name
                if name in self._active and p.is_dir():
                    return FakeMod(name, p)
                return None

            def setActive(self, name: str, active: bool) -> bool:
                self.activated_calls.append((name, active))
                self._active[name] = bool(active)
                if name not in self._order:
                    self._order.append(name)
                return True

        class FakePluginList:
            def __init__(self, states: dict[str, int]) -> None:
                self._states = states

            def pluginNames(self) -> list[str]:
                return list(self._states.keys())

            def state(self, name: str) -> int:
                return self._states.get(name, 0)

        class FakeGame:
            def __init__(self, data_dir: Path, docs_dir: Path) -> None:
                self._data_dir = data_dir
                self._docs_dir = docs_dir

            def dataDirectory(self) -> FakeDir:
                return FakeDir(self._data_dir)

            def documentsDirectory(self) -> FakeDir:
                return FakeDir(self._docs_dir)

        class FakeOrganizer:
            def __init__(self, data_dir: Path, docs_dir: Path, mods_dir: Path, overwrite_dir: Path, profile_dir: Path, mod_list: FakeModList, plugin_list: FakePluginList) -> None:
                self._game = FakeGame(data_dir, docs_dir)
                self._mods_dir = mods_dir
                self._overwrite_dir = overwrite_dir
                self._profile_dir = profile_dir
                self._mod_list = mod_list
                self._plugin_list = plugin_list
                self.refresh_count = 0
                self.mod_data_changed: list[str] = []

            def managedGame(self) -> FakeGame:
                return self._game

            def modsPath(self) -> str:
                return str(self._mods_dir)

            def overwritePath(self) -> str:
                return str(self._overwrite_dir)

            def profilePath(self) -> str:
                return str(self._profile_dir)

            def modList(self) -> FakeModList:
                return self._mod_list

            def pluginList(self) -> FakePluginList:
                return self._plugin_list

            def resolvePath(self, rel: str) -> str:
                parts = rel.replace("\\", "/").lstrip("/").split("/")
                roots = [self._overwrite_dir]
                for m in reversed(self._mod_list.allModsByProfilePriority()):
                    if self._mod_list.state(m) & 0x2:
                        roots.append(self._mods_dir / m)
                roots.append(self._game.dataDirectory()._p)
                for r in roots:
                    cand = r.joinpath(*parts)
                    if cand.is_file():
                        return str(cand)
                return ""

            def modDataChanged(self, mod_obj: FakeMod) -> None:
                self.mod_data_changed.append(mod_obj.name())

            def refresh(self) -> None:
                self.refresh_count += 1
                self._mod_list.rescan()

        def http_req(url: str, method: str = "GET", headers: dict[str, str] | None = None, body: bytes | None = None) -> tuple[int, bytes]:
            req = urllib.request.Request(url, data=body, headers=headers or {}, method=method)
            try:
                with urllib.request.urlopen(req, timeout=10) as resp:
                    return resp.status, resp.read()
            except urllib.error.HTTPError as exc:
                try:
                    return exc.code, exc.read()
                finally:
                    exc.close()

        with tempfile.TemporaryDirectory(prefix="osf-mo2-plugin-") as tmp:
            root = Path(tmp)
            data_dir = root / "GameData"
            docs_dir = root / "Docs"
            mods_dir = root / "MO2" / "mods"
            overwrite_dir = root / "MO2" / "overwrite"
            profile_dir = root / "MO2" / "profiles" / "Default"
            for d in (data_dir, docs_dir, mods_dir, overwrite_dir, profile_dir):
                d.mkdir(parents=True)

            (data_dir / "Starfield.esm").write_bytes(b"TES4")

            # Active mod 1: OSF Identity + EnabledHair + loose custom texture + existing pack
            mod_active = mods_dir / "ActiveMods"
            (mod_active / "SFSE" / "Plugins").mkdir(parents=True)
            (mod_active / "SFSE" / "Plugins" / "OSF Identity.dll").write_bytes(b"MZ")
            (mod_active / "EnabledHair.esm").write_bytes(b"TES4_ENABLED")
            (mod_active / "Strings").mkdir(parents=True)
            (mod_active / "Strings" / "EnabledHair_en.strings").write_bytes(b"\x00" * 8)
            (mod_active / "DisabledMod.esm").write_bytes(b"TES4_DISABLED")
            tex_rel = "textures/actors/human/faces/chargen/postblenddetails/lipstick1/mo2_loose.dds"
            tex_file = mod_active.joinpath(*tex_rel.split("/"))
            tex_file.parent.mkdir(parents=True)
            tex_file.write_bytes(b"DDS ")
            (mod_active / "SFSE" / "Plugins" / "OSF" / "Identity" / "Packs" / "00_Existing_Sarah" / "Starfield.esm").mkdir(parents=True)
            (mod_active / "SFSE" / "Plugins" / "OSF" / "Identity" / "Packs" / "00_Existing_Sarah" / "Starfield.esm" / "00005983.json").write_bytes(sarah_bytes)
            (overwrite_dir / "SFSE" / "Plugins" / "Chargen" / "Presets").mkdir(parents=True)
            (overwrite_dir / "SFSE" / "Plugins" / "Chargen" / "Presets" / "OverwritePreset.json").write_bytes(sarah_bytes)

            # Inactive mod: must be ignored by VFS snapshot
            mod_inactive = mods_dir / "DisabledPackMod"
            (mod_inactive / "SFSE" / "Plugins" / "OSF" / "Identity" / "Packs" / "00_Inactive_Pack" / "Starfield.esm").mkdir(parents=True)
            (mod_inactive / "SFSE" / "Plugins" / "OSF" / "Identity" / "Packs" / "00_Inactive_Pack" / "Starfield.esm" / "00005983.json").write_bytes(sarah_bytes)

            (docs_dir / "SFSE" / "Logs").mkdir(parents=True)
            (docs_dir / "SFSE" / "Logs" / "OSF Identity.log").write_text(
                "[08:28:12.499] [1] [I] OSF Identity v1.0.0.0\n"
                "[08:28:13.000] [1] [I] [PackScanner] startup scan complete; overlay runtime armed\n",
                encoding="utf-8",
            )

            mod_list = FakeModList(mods_dir, {"ActiveMods": True, "DisabledPackMod": False})
            plugin_list = FakePluginList({"Starfield.esm": 2, "EnabledHair.esm": 2, "DisabledMod.esm": 1})
            organizer = FakeOrganizer(data_dir, docs_dir, mods_dir, overwrite_dir, profile_dir, mod_list, plugin_list)

            settings = {"save-as-mo2-mod": True, "auto-enable-saved-mod": True}
            main_calls = 0
            main_lock = threading.Lock()

            def run_on_main(fn):
                nonlocal main_calls
                with main_lock:
                    main_calls += 1
                    return fn()

            backend = mod.MO2BridgeBackend(
                organizer,
                html_path,
                run_on_main=run_on_main,
                get_setting=lambda k, d: settings.get(k, d),
            )
            server = mod.MO2BridgeServer(backend, port=0)
            url = server.start()
            try:
                base_url, token = url.split("/?token=")
                auth = {"X-OSF-Token": token}

                # Security checks
                self.assertEqual(http_req(base_url + "/")[0], 200)
                self.assertEqual(http_req(base_url + "/api/status")[0], 403)
                self.assertEqual(http_req(base_url + "/api/status", headers={**auth, "Origin": "https://evil.example"})[0], 403)

                # Live status snapshot (inactive mod excluded)
                code, body = http_req(base_url + "/api/status", headers=auth)
                self.assertEqual(code, 200)
                st = json.loads(body.decode("utf-8"))
                self.assertTrue(st["nativeMo2Plugin"])
                self.assertTrue(st["saveAsMo2Mod"])
                self.assertEqual(st["modeLabel"], "MO2 Native Plugin Connected")
                self.assertTrue(st["osfIdentityInstalled"])
                self.assertEqual(st["enabledPluginCount"], 2)
                self.assertEqual(st["disabledPluginCount"], 1)
                self.assertEqual([p["packName"] for p in st["activePacks"]], ["00_Existing_Sarah"])
                self.assertEqual(st["charGenPresetCount"], 1)
                self.assertTrue(st["logAvailable"])

                # Asset & conflict checks
                chk_body = json.dumps({
                    "packName": "My_Sarah_Pack",
                    "plugins": ["Starfield.esm", "EnabledHair.esm", "DisabledMod.esm", "MissingMod.esm"],
                    "textures": [tex_rel, "textures/actors/human/faces/missing.dds"],
                    "targets": [{"plugin": "Starfield.esm", "localFormId": "00005983"}],
                }).encode("utf-8")
                code, body = http_req(base_url + "/api/check-assets", method="POST", headers={**auth, "Content-Type": "application/json"}, body=chk_body)
                self.assertEqual(code, 200)
                chk = json.loads(body.decode("utf-8"))
                self.assertEqual({x["plugin"]: x["status"] for x in chk["plugins"]}, {
                    "Starfield.esm": "enabled",
                    "EnabledHair.esm": "enabled",
                    "DisabledMod.esm": "disabled",
                    "MissingMod.esm": "missing",
                })
                self.assertEqual({x["texture"]: x["status"] for x in chk["textures"]}, {
                    tex_rel: "found_loose",
                    "textures/actors/human/faces/missing.dds": "not_found_loose",
                })
                self.assertEqual(chk["targets"][0]["shadowedBy"], "00_Existing_Sarah")

                # Presets, pack files, plugins, strings, log, traversal checks
                self.assertEqual(http_req(base_url + "/api/preset-file?source=data&name=OverwritePreset.json", headers=auth), (200, sarah_bytes))
                self.assertEqual(http_req(base_url + "/api/preset-file?source=data&name=../evil.json", headers=auth)[0], 400)
                self.assertEqual(http_req(base_url + "/api/pack-file?pack=00_Existing_Sarah&plugin=Starfield.esm&file=00005983.json", headers=auth), (200, sarah_bytes))
                self.assertEqual(http_req(base_url + "/api/plugin-file?name=EnabledHair.esm", headers=auth), (200, b"TES4_ENABLED"))
                self.assertEqual(http_req(base_url + "/api/plugin-strings?name=EnabledHair.esm", headers=auth), (200, b"\x00" * 8))
                code, log_body = http_req(base_url + "/api/log", headers=auth)
                self.assertEqual(code, 200)
                self.assertIn("overlay runtime armed", json.loads(log_body.decode("utf-8"))["text"])

                # Save as standalone MO2 mod (creates meta.ini, enables mod, preserves meta.ini on overwrite)
                bad_save = json.dumps({"packName": "Bad", "files": [{"relPath": "bad.dll", "base64": base64.b64encode(b"MZ").decode("ascii")}]}).encode("utf-8")
                self.assertEqual(http_req(base_url + "/api/save-pack", method="POST", headers={**auth, "Content-Type": "application/json"}, body=bad_save)[0], 400)

                save_req = {
                    "packName": "Native_MO2_Pack",
                    "overwrite": False,
                    "files": [
                        {"relPath": "Starfield.esm/00005983.json", "base64": base64.b64encode(sarah_bytes).decode("ascii")},
                        {"relPath": "README.txt", "base64": base64.b64encode(b"Created via MO2 plugin\n").decode("ascii")},
                    ],
                }
                code, body = http_req(base_url + "/api/save-pack", method="POST", headers={**auth, "Content-Type": "application/json"}, body=json.dumps(save_req).encode("utf-8"))
                self.assertEqual(code, 200, body.decode("utf-8", "replace"))
                save_res = json.loads(body.decode("utf-8"))
                self.assertTrue(save_res["mo2ModCreated"])
                self.assertTrue(save_res["mo2ModEnabled"])
                self.assertIn(("Native_MO2_Pack", True), mod_list.activated_calls)
                self.assertGreaterEqual(organizer.refresh_count, 1)

                mod_meta_ini = mods_dir / "Native_MO2_Pack" / "meta.ini"
                saved_preset = mods_dir / "Native_MO2_Pack" / "SFSE" / "Plugins" / "OSF" / "Identity" / "Packs" / "Native_MO2_Pack" / "Starfield.esm" / "00005983.json"
                self.assertTrue(mod_meta_ini.is_file())
                self.assertEqual(saved_preset.read_bytes(), sarah_bytes)

                # Re-save without overwrite -> 409; with overwrite -> preserves user meta.ini!
                code, body = http_req(base_url + "/api/save-pack", method="POST", headers={**auth, "Content-Type": "application/json"}, body=json.dumps(save_req).encode("utf-8"))
                self.assertEqual(code, 409)
                self.assertTrue(json.loads(body.decode("utf-8"))["alreadyExists"])

                mod_meta_ini.write_text("[General]\nmodid=424242\nnotes=keep me\n", encoding="utf-8")
                save_req["overwrite"] = True
                code, _ = http_req(base_url + "/api/save-pack", method="POST", headers={**auth, "Content-Type": "application/json"}, body=json.dumps(save_req).encode("utf-8"))
                self.assertEqual(code, 200)
                self.assertIn("notes=keep me", mod_meta_ini.read_text(encoding="utf-8"))

                # Save a .ref distribution pack as a standalone MO2 mod and read it back via /api/pack-file
                ref_save_req = {
                    "packName": "Example_Dist_MO2",
                    "overwrite": False,
                    "files": [
                        {
                            "relPath": "Starfield.esm/00005983.ref",
                            "base64": base64.b64encode(b"OverwritePreset.json\n").decode("ascii"),
                        },
                        {
                            "relPath": "README.txt",
                            "base64": base64.b64encode(b"Distribution pack\n").decode("ascii"),
                        },
                    ],
                }
                code, body = http_req(base_url + "/api/save-pack", method="POST", headers={**auth, "Content-Type": "application/json"}, body=json.dumps(ref_save_req).encode("utf-8"))
                self.assertEqual(code, 200, body.decode("utf-8", errors="replace"))
                saved_ref = mods_dir / "Example_Dist_MO2" / "SFSE" / "Plugins" / "OSF" / "Identity" / "Packs" / "Example_Dist_MO2" / "Starfield.esm" / "00005983.ref"
                self.assertEqual(saved_ref.read_text(encoding="utf-8"), "OverwritePreset.json\n")
                code, body = http_req(base_url + "/api/pack-file?pack=Example_Dist_MO2&plugin=Starfield.esm&file=00005983.ref", headers=auth)
                self.assertEqual(code, 200)
                self.assertEqual(body, b"OverwritePreset.json\n")

                # Overwrite fallback when save-as-mo2-mod is False
                settings["save-as-mo2-mod"] = False
                ow_req = dict(save_req, packName="Overwrite_Only_Pack", overwrite=False)
                code, body = http_req(base_url + "/api/save-pack", method="POST", headers={**auth, "Content-Type": "application/json"}, body=json.dumps(ow_req).encode("utf-8"))
                self.assertEqual(code, 200)
                self.assertFalse(json.loads(body.decode("utf-8"))["mo2ModCreated"])
                self.assertTrue((overwrite_dir / "SFSE" / "Plugins" / "OSF" / "Identity" / "Packs" / "Overwrite_Only_Pack" / "Starfield.esm" / "00005983.json").is_file())

                # Shutdown stops server cleanly
                code, _ = http_req(base_url + "/api/shutdown", method="POST", headers=auth)
                self.assertEqual(code, 200)
                deadline = time.monotonic() + 5.0
                while server.is_running and time.monotonic() < deadline:
                    time.sleep(0.05)
                self.assertFalse(server.is_running)
                self.assertGreater(main_calls, 5, "IOrganizer calls must be routed through run_on_main dispatcher")

                # Plugin entry point metadata
                plugin_inst = mod.createPlugin()
                self.assertTrue(plugin_inst.init(organizer))
                self.assertEqual(plugin_inst.name(), "OSF Identity Pack Maker")
                self.assertEqual(plugin_inst.displayName(), "OSF Identity Pack Maker")
                self.assertEqual(plugin_inst.author(), "ozooma10")

                # Verify virtualFileTree() primary code path matches fallback snapshot
                class FakeTreeEntry:
                    def __init__(self, name: str, children: list["FakeTreeEntry"] | None = None) -> None:
                        self._name = name
                        self._children = children

                    def name(self) -> str:
                        return self._name

                    def isDir(self) -> bool:
                        return self._children is not None

                    def isFile(self) -> bool:
                        return self._children is None

                    def __iter__(self):
                        return iter(self._children or [])

                    def find(self, rel: str) -> "FakeTreeEntry | None":
                        cur: FakeTreeEntry | None = self
                        for part in rel.replace("\\", "/").strip("/").split("/"):
                            if cur is None or cur._children is None:
                                return None
                            nxt = None
                            for c in cur._children:
                                if c._name.lower() == part.lower():
                                    nxt = c
                                    break
                            cur = nxt
                        return cur

                vtree = FakeTreeEntry("", [
                    FakeTreeEntry("SFSE", [
                        FakeTreeEntry("Plugins", [
                            FakeTreeEntry("OSF", [
                                FakeTreeEntry("Identity", [
                                    FakeTreeEntry("Packs", [
                                        FakeTreeEntry("00_Existing_Sarah", [
                                            FakeTreeEntry("Starfield.esm", [FakeTreeEntry("00005983.json")])
                                        ])
                                    ])
                                ])
                            ]),
                            FakeTreeEntry("Chargen", [
                                FakeTreeEntry("Presets", [FakeTreeEntry("OverwritePreset.json")])
                            ])
                        ])
                    ])
                ])
                organizer.virtualFileTree = lambda: vtree  # type: ignore[attr-defined]
                vtree_status = backend.get_status()
                self.assertEqual([p["packName"] for p in vtree_status["activePacks"]], ["00_Existing_Sarah"])
                self.assertEqual(vtree_status["charGenPresetCount"], 1)
            finally:
                server.stop()


if __name__ == "__main__":
    unittest.main()
