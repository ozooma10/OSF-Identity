"""End-to-end automated verification for OSF Identity Pack Maker (HTML, JS modules, catalog, Windows local-PC helper, and C++ parity)."""

from __future__ import annotations

import json
import shutil
import subprocess
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ET
import zipfile
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
PACK_MAKER_DIR = REPO_ROOT / "tools" / "pack-maker"
SARAH_JSON = REPO_ROOT / "fixtures" / "osf-identity" / "Packs" / "lovely-companions" / "Starfield.esm" / "00005983.json"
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
        self.assertEqual(req_files[0].attrib["source"], r"SFSE\Plugins\OSFIdentity\Packs\Ozooma_Companions\README.txt")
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
                        "[08:28:49.410] [11372] [W] [PackScanner] preset rejected: preset='Sarah's_Hana/Starfield.esm/00005983.json' unresolved dependency field='Dependencies' value='IDG_Elegant_HairCollection.esm' code='headpart_not_valid_for_race' detail='head-part's valid-races form list excludes the resolved race'",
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
                self.assertIn("IDG_Elegant_HairCollection.esm", proc.stdout)
                self.assertIn("invalid_json", proc.stdout)
                self.assertEqual(proc.stdout.count("(bone_slider_not_found)"), 1)
                self.assertIn("[92, 128]", proc.stdout)
                self.assertIn("Install the face slider mod", proc.stdout)
                self.assertIn("Runtime Warnings (1):", proc.stdout)
                self.assertIn("Active Winners (1): Release logs record", proc.stdout)

            # 2. Fake MO2 environment + Game Data tested on BOTH pwsh and Windows PowerShell 5.1
            for idx, sh in enumerate(shells):
                sh_root = tmp_path / f"env_{idx}"
                fake_data = sh_root / "GameData"
                (fake_data / "SFSE" / "Plugins" / "CharGenMenu" / "Presets").mkdir(parents=True)
                (fake_data / "Starfield.esm").write_bytes(b"TES4")
                (fake_data / "SFSE" / "Plugins" / "CharGenMenu" / "Presets" / "MyExport.json").write_bytes(SARAH_JSON.read_bytes())

                fake_mo2 = sh_root / "MO2" / "mods"
                fake_mo2.mkdir(parents=True)

                # Pre-install an alphabetically earlier Sarah pack
                earlier_dir = fake_mo2 / "EarlierMod" / "SFSE" / "Plugins" / "OSFIdentity" / "Packs" / "00_Earlier_Sarah" / "Starfield.esm"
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

                # Build a valid Pack Maker ZIP for Sarah (referencing Starfield_Hair+Beards_Z.esm which is absent from fake_data!)
                pack_zip = sh_root / "ZZ_Later_Sarah.zip"
                with zipfile.ZipFile(pack_zip, "w", compression=zipfile.ZIP_DEFLATED) as zf:
                    zf.writestr("SFSE/Plugins/OSFIdentity/Packs/ZZ_Later_Sarah/Starfield.esm/00005983.json", SARAH_JSON.read_bytes())
                    zf.writestr("SFSE/Plugins/OSFIdentity/Packs/ZZ_Later_Sarah/README.txt", "Pack readme")

                # -InstallZip installs cleanly AND immediately catches alphabetical conflict + missing Starfield_Hair+Beards_Z.esm!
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
                installed_file = fake_mo2 / "ZZ_Later_Sarah" / "SFSE" / "Plugins" / "OSFIdentity" / "Packs" / "ZZ_Later_Sarah" / "Starfield.esm" / "00005983.json"
                self.assertTrue(installed_file.exists())
                self.assertEqual(installed_file.read_bytes(), SARAH_JSON.read_bytes())
                self.assertIn("[CONFLICT] Sarah Morgan (Starfield.esm:00005983)", proc_install.stdout)
                self.assertIn("WINNER:   00_Earlier_Sarah", proc_install.stdout)
                self.assertIn("SHADOWED: ZZ_Later_Sarah", proc_install.stdout)
                self.assertIn("Starfield_Hair+Beards_Z.esm", proc_install.stdout)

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
                sentinel = fake_mo2 / "EarlierMod" / "SFSE" / "Plugins" / "OSFIdentity" / "Packs" / "00_Earlier_Sarah" / "Starfield.esm" / "00005983.npc"
                for bad_name, bad_entry in [
                    ("dot_pack.zip", "SFSE/Plugins/OSFIdentity/Packs/./Starfield.esm/00005983.json"),
                    ("outside.zip", "evil.txt"),
                    ("dll_leak.zip", "SFSE/Plugins/OSFIdentity/Packs/GoodPack/evil.dll"),
                    ("fomod_stray.zip", "fomod/stray.txt"),
                    ("traversal.zip", "SFSE/Plugins/OSFIdentity/Packs/GoodPack/../../escape.txt"),
                ]:
                    bad_zip = sh_root / bad_name
                    with zipfile.ZipFile(bad_zip, "w", compression=zipfile.ZIP_DEFLATED) as zf:
                        if bad_name != "dot_pack.zip":
                            zf.writestr("SFSE/Plugins/OSFIdentity/Packs/GoodPack/Starfield.esm/00005983.json", SARAH_JSON.read_bytes())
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
                    zf.writestr("SFSE/Plugins/OSFIdentity/Packs/Fomod_Pack/Starfield.esm/00005983.json", SARAH_JSON.read_bytes())
                    zf.writestr("SFSE/Plugins/OSFIdentity/Packs/Fomod_Pack/Starfield.esm/000059A7.npc", ANDREJA_NPC.read_bytes())
                    zf.writestr("SFSE/Plugins/OSFIdentity/Packs/Fomod_Pack/README.txt", "FOMOD pack readme")
                proc_fomod = subprocess.run(
                    [sh, "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(ps_script), "-InstallZip", str(fomod_zip), "-ModsPath", str(fake_mo2), "-GameDataPath", str(fake_data)],
                    cwd=str(REPO_ROOT),
                    capture_output=True,
                    text=True,
                    check=False,
                )
                self.assertEqual(proc_fomod.returncode, 0, f"{sh}: {proc_fomod.stdout}\n{proc_fomod.stderr}")
                self.assertIn("includes a FOMOD installer", proc_fomod.stdout)
                self.assertTrue((fake_mo2 / "Fomod_Pack" / "SFSE" / "Plugins" / "OSFIdentity" / "Packs" / "Fomod_Pack" / "Starfield.esm" / "00005983.json").exists())
                self.assertFalse((fake_mo2 / "Fomod_Pack" / "fomod").exists(), f"{sh} must not copy fomod/ metadata into MO2 mod dir")

                # -CheckConflicts ordinal ASCII ordering matches C++ AssignmentSelection.cpp ('a-z' < 'a_z' < 'aa')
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
                    zf.writestr("Data/SFSE/Plugins/CharGenMenu/Presets/Stella.json", SARAH_JSON.read_bytes())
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
                self.assertTrue((out_dir / "Stella.json").exists())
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


if __name__ == "__main__":
    unittest.main()
