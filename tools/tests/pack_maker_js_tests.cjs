// Offline Node unit tests for Pack Maker JS modules (validator.js, zip.js, esm.js, log_inspector.js).
"use strict";

const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const zlib = require("node:zlib");

const repoRoot = path.resolve(__dirname, "..", "..");
const packMakerDir = path.join(repoRoot, "tools", "pack-maker");
const srcDir = path.join(packMakerDir, "src");
const catalog = JSON.parse(fs.readFileSync(path.join(packMakerDir, "catalog.json"), "utf8"));
const validator = require(path.join(srcDir, "validator.js"));
const zip = require(path.join(srcDir, "zip.js"));
const esm = require(path.join(srcDir, "esm.js"));
const logInspector = require(path.join(srcDir, "log_inspector.js"));

function u16(v) { const b = Buffer.alloc(2); b.writeUInt16LE(v, 0); return b; }
function u32(v) { const b = Buffer.alloc(4); b.writeUInt32LE(v >>> 0, 0); return b; }
function field(tag, buf) { return Buffer.concat([Buffer.from(tag, "ascii"), u16(buf.length), buf]); }
function record(tag, formId, payload, flags = 0) {
  let body = payload;
  if (flags & 0x40000) {
    body = Buffer.concat([u32(payload.length), zlib.deflateSync(payload)]);
  }
  const hdr = Buffer.alloc(24);
  hdr.write(tag, 0, 4, "ascii");
  hdr.writeUInt32LE(body.length, 4);
  hdr.writeUInt32LE(flags >>> 0, 8);
  hdr.writeUInt32LE(formId >>> 0, 12);
  hdr.writeUInt16LE(582, 20);
  return Buffer.concat([hdr, body]);
}
function grup(label, records) {
  const body = Buffer.concat(records);
  const hdr = Buffer.alloc(24);
  hdr.write("GRUP", 0, 4, "ascii");
  hdr.writeUInt32LE(24 + body.length, 4);
  hdr.write(label, 8, 4, "ascii");
  return Buffer.concat([hdr, body]);
}
function buildSyntheticPlugin({ flags, masters, groups }) {
  const hdrFields = [field("HEDR", Buffer.concat([Buffer.alloc(4), u32(10), u32(0x01000800)]))];
  for (const m of masters) {
    hdrFields.push(field("MAST", Buffer.from(m + "\0", "utf8")));
    hdrFields.push(field("DATA", Buffer.alloc(8)));
  }
  const tes4 = record("TES4", 0, Buffer.concat(hdrFields), flags);
  return Buffer.concat([tes4, ...groups.map(([lbl, recs]) => grup(lbl, recs))]);
}
function buildStringsTable(entries) {
  const count = entries.length;
  const dir = Buffer.alloc(8 + count * 8);
  dir.writeUInt32LE(count, 0);
  const chunks = [];
  let offset = 0;
  for (let i = 0; i < count; i++) {
    const [id, text] = entries[i];
    const encoded = Buffer.from(text + "\0", "utf8");
    dir.writeUInt32LE(id >>> 0, 8 + i * 8);
    dir.writeUInt32LE(offset >>> 0, 12 + i * 8);
    chunks.push(encoded);
    offset += encoded.length;
  }
  dir.writeUInt32LE(offset >>> 0, 4);
  return Buffer.concat([dir, ...chunks]);
}

async function run() {
  // 1. Real CharGenMenu .json fixture passes + zero custom face texture false positives
  const sarahJsonPath = path.join(repoRoot, "fixtures", "osf-identity", "Packs", "lovely-companions", "Starfield.esm", "00005983.json");
  const sarahJsonBytes = fs.readFileSync(sarahJsonPath);
  const sarahJsonRes = validator.validatePresetFile("00005983.json", sarahJsonBytes, catalog);
  assert.equal(sarahJsonRes.ok, true, "real CharGenMenu .json should validate");
  assert.equal(sarahJsonRes.meta.sex, "F");
  assert.equal(sarahJsonRes.meta.isHumanRace, true);
  assert.deepEqual(sarahJsonRes.meta.thirdPartyDeps, ["Starfield_Hair+Beards_Z.esm"]);
  assert.deepEqual(sarahJsonRes.meta.customTextures, [], "vanilla face textures should not be flagged as custom");
  console.log("PASS real CharGenMenu .json validates with zero false-positive texture flags");

  // 2. Custom loose face texture detection + Nexus BBCode export
  const sarahObj = JSON.parse(sarahJsonBytes.toString("utf8"));
  const customTexPath = "textures/actors/human/faces/chargen/postblenddetails/lipstick1/my_modded_glam_mask.dds";
  const customTexObj = {
    ...sarahObj,
    HeadPartData: [{ ...sarahObj.HeadPartData[0], Texture: customTexPath }, ...sarahObj.HeadPartData.slice(1)]
  };
  const customTexRes = validator.validatePresetFile("Custom.json", Buffer.from(JSON.stringify(customTexObj)), catalog);
  assert.equal(customTexRes.ok, true);
  assert.deepEqual(customTexRes.meta.customTextures, [customTexPath]);

  const bbcode = validator.buildNexusBbcode(
    "Ozooma_Companions",
    [{
      sourceFileName: "Custom.json",
      meta: customTexRes.meta,
      target: { name: "Sarah Morgan", plugin: "Starfield.esm", localFormId: "00005983" }
    }],
    { author: "ozooma10", version: "1.2.0", summary: "Clean Sarah overhaul" }
  );
  assert.match(bbcode, /Ozooma_Companions v1\.2\.0/);
  assert.match(bbcode, /Starfield_Hair\+Beards_Z\.esm/);
  assert.match(bbcode, /my_modded_glam_mask\.dds/);
  assert.match(bbcode, /Sarah Morgan/);
  assert.ok(validator.checkPackNameHygiene("Sarah", [{}]).length > 0);
  assert.equal(validator.checkPackNameHygiene("Ozooma_Sarah_Overhaul", [{}]).length, 0);
  console.log("PASS custom loose texture detection, pack hygiene, and Nexus BBCode export");

  // 2b. Face sliders the base game lacks for this sex (Identity rejects the preset without them)
  const withSliders = (sliders, changes = {}) => validator.validatePresetFile("Sliders.json",
    Buffer.from(JSON.stringify({ ...sarahObj, ...changes, AdditionalSliders: sliders })), catalog);
  assert.deepEqual(withSliders({ "2": 0.5, "79": -0.5 }).meta.extraFaceSliders, []);
  const extraRes = withSliders({ "128": -0.2, "2": 0.5, "92": 0 });
  assert.equal(extraRes.ok, true, "extra sliders are a requirement, not an invalid preset");
  assert.deepEqual(extraRes.meta.extraFaceSliders, [92, 128], "zero-value sliders still count");
  assert.deepEqual(withSliders({ "2": 0.5, "8": 0.5 }, { Gender: "Male" }).meta.extraFaceSliders, [2], "IDs differ by sex");
  assert.deepEqual(withSliders({ "128": 0.5 }, { Race: "Starfield.esm|1234" }).meta.extraFaceSliders, [],
    "custom races define their own sliders");

  const sliderEntry = { sourceFileName: "Sliders.json", meta: extraRes.meta, target: { name: "Sarah Morgan", plugin: "Starfield.esm", localFormId: "00005983" } };
  const sliderAudit = validator.collectPackAudit([sliderEntry, sliderEntry]);
  assert.deepEqual(sliderAudit.extraFaceSliders, [92, 128]);
  assert.equal(sliderAudit.extraSliderPresetCount, 2);
  const sliderReadme = validator.buildPackReadme("Ozooma_Sliders", [sliderEntry], {});
  assert.match(sliderReadme, /face slider mod/);
  assert.match(sliderReadme, /Slider IDs: 92, 128/);
  assert.match(validator.buildNexusBbcode("Ozooma_Sliders", [sliderEntry], {}), /face slider mod/);

  const ckSliderObj = JSON.parse(fs.readFileSync(path.join(repoRoot, "fixtures", "osf-identity", "Presets", "CK", "Sarah.npc"), "utf8"));
  const ckVanilla = validator.validatePresetFile("Ck.npc", Buffer.from(JSON.stringify(ckSliderObj)), catalog).meta;
  assert.ok(ckVanilla.faceSliderIds.some(id => id !== 0));
  assert.deepEqual(ckVanilla.extraFaceSliders, [], "real CK export needs no slider mod");
  assert.doesNotMatch(validator.buildPackReadme("Ozooma_Ck", [{ ...sliderEntry, meta: ckVanilla }], {}), /face slider mod/);
  ckSliderObj.FacialBoneRegionDataA[0].SlidersA.push({ GroupName: "", ID: 95, Value: 0.1 }, { GroupName: "", ID: -1, Value: 0.1 });
  assert.deepEqual(validator.validatePresetFile("Ck.npc", Buffer.from(JSON.stringify(ckSliderObj)), catalog).meta.extraFaceSliders, [95, 4294967295]);
  console.log("PASS extra face slider detection, pack README and Nexus BBCode");

  // 3. Real CK .npc and CharGenMenu .npc fixtures pass
  const ckSarahPath = path.join(repoRoot, "fixtures", "osf-identity", "Presets", "CK", "Sarah.npc");
  const cgSarahPath = path.join(repoRoot, "fixtures", "osf-identity", "Presets", "CharGenMenu", "Sarah.npc");
  assert.equal(validator.validatePresetFile("Sarah.npc", fs.readFileSync(ckSarahPath), catalog).ok, true);
  assert.equal(validator.validatePresetFile("Sarah.npc", fs.readFileSync(cgSarahPath), catalog).ok, true);
  console.log("PASS real CK and CharGenMenu .npc fixtures validate");

  // 4. Adversarial rejections mirroring Preset.cpp
  const badCases = [
    ["UTF-8 BOM rejected", "bom.json", Buffer.concat([Buffer.from([0xef, 0xbb, 0xbf]), sarahJsonBytes]), "utf8_bom"],
    ["CharGenMenu v1 rejected", "v1.json", Buffer.from(JSON.stringify({ ...sarahObj, Version: 1 })), "unsupported_version"],
    ["Unknown key rejected", "unk.json", Buffer.from(JSON.stringify({ ...sarahObj, ExtraField: 1 })), "unknown_key"],
    ["Renamed JSON as .npc rejected", "wrong.npc", sarahJsonBytes, "wrong_extension"],
    ["Renamed CK .npc as .json rejected", "wrong.json", fs.readFileSync(ckSarahPath), "wrong_extension"],
    ["Invalid Gender rejected", "sex.json", Buffer.from(JSON.stringify({ ...sarahObj, Gender: "Other" })), "unsupported_value"],
    ["Missing Race plugin in Dependencies rejected", "dep.json", Buffer.from(JSON.stringify({ ...sarahObj, Dependencies: ["Starfield_Hair+Beards_Z.esm"] })), "missing_dependency"],
    ["Duplicate HeadParts rejected", "dup.json", Buffer.from(JSON.stringify({ ...sarahObj, HeadParts: [sarahObj.HeadParts[0], sarahObj.HeadParts[0]] })), "duplicate_headpart"],
    ["Non-quantized tint intensity rejected", "tint.json", Buffer.from(JSON.stringify({ ...sarahObj, HeadPartData: [{ ...sarahObj.HeadPartData[0], Intensity: 0.29 }] })), "invalid_char_gen_tint_intensity"],
    ["Traversal texture path rejected", "tex.json", Buffer.from(JSON.stringify({ ...sarahObj, HeadPartData: [{ ...sarahObj.HeadPartData[0], Texture: "textures/../evil.dds" }] })), "invalid_texture_path"],
    ["Bad BodyMorphRegionValues length rejected", "bm.json", Buffer.from(JSON.stringify({ ...sarahObj, BodyMorphRegionValues: [0, 0, 0, 0] })), "count_out_of_range"],
    ["Zero AdditionalSliders key rejected", "as0.json", Buffer.from(JSON.stringify({ ...sarahObj, AdditionalSliders: { "0": 0.1 } })), "invalid_integer"]
  ];
  for (const [label, fn, bytes, expectedCode] of badCases) {
    const res = validator.validatePresetFile(fn, bytes, catalog);
    assert.equal(res.ok, false, label);
    assert.equal(res.issues[0].code, expectedCode, `${label} code mismatch`);
  }
  console.log("PASS 12 adversarial preset rejections match Preset.cpp");

  // 5. Pack name, plugin name, audit & target compatibility checks
  assert.equal(validator.validatePackName("Sarah_Stella").ok, true);
  assert.equal(validator.validatePackName("Sarah..v2").ok, true);
  assert.equal(validator.validatePackName("CON").ok, false);
  assert.equal(validator.validatePackName(".hidden").ok, false);
  assert.equal(validator.validatePackName("bad/name").ok, false);
  assert.equal(validator.sanitizePackName("CON"), "CON_Pack");
  assert.equal(validator.isPluginName("MyMod.esm"), true);
  assert.equal(validator.isPluginName("My..Mod.esm"), true);
  assert.equal(validator.isPluginName("My*Mod.esm"), false);
  assert.equal(validator.isPluginName("CON.esm"), false);
  assert.equal(validator.isPluginName("..esm"), false);
  assert.equal(validator.checkTargetCompatibility(sarahJsonRes.meta, {
    name: "Sam Coe", plugin: "Starfield.esm", localFormId: "00005999", sex: "M", race: "HumanRace"
  }).ok, false);
  // Custom-race preset with unknown (null) manual target race must be allowed
  const ckSarahRes = validator.validatePresetFile("Sarah.npc", fs.readFileSync(ckSarahPath), catalog);
  const customRaceMeta = { ...ckSarahRes.meta, raceRef: "CustomAlienRace", isHumanRace: false };
  assert.equal(validator.checkTargetCompatibility(customRaceMeta, {
    name: "", plugin: "AlienMod.esm", localFormId: "00000801", sex: null, race: null
  }).ok, true);
  assert.equal(validator.collectPackAudit([{ meta: ckSarahRes.meta, target: { plugin: "Starfield.esm" } }]).npcFormatCount, 1);
  console.log("PASS pack name, plugin name, audit, and target compatibility checks");

  // 6. ZIP round-trip + OSF Identity pack structure detection (including wrapped paths & .. in pack name)
  const packZip = await zip.createZip([
    { name: "SFSE/Plugins/OSFIdentity/Packs/Author..Sarah/Starfield.esm/00005983.json", data: sarahJsonBytes },
    { name: "SFSE/Plugins/OSFIdentity/Packs/Author..Sarah/README.txt", data: "Hello" }
  ]);
  const reloaded = await zip.extractPresetsFromZip(packZip);
  assert.equal(reloaded.length, 1);
  assert.deepEqual(reloaded[0].packInfo, {
    packName: "Author..Sarah",
    plugin: "Starfield.esm",
    localFormId: "00005983",
    ext: "json"
  });
  assert.equal(Buffer.compare(Buffer.from(reloaded[0].bytes), sarahJsonBytes), 0);
  await assert.rejects(() => zip.createZip([{ name: "SFSE/../evil.txt", data: "x" }]));
  await assert.rejects(() => zip.createZip([{ name: "SFSE/./evil.txt", data: "x" }]));
  assert.deepEqual(
    zip.parseIdentityPackEntryPath("MyMo2Mod/SFSE/Plugins/OSFIdentity/Packs/Ozooma_Pack/Starfield.esm/00005983.json"),
    { packName: "Ozooma_Pack", plugin: "Starfield.esm", localFormId: "00005983", ext: "json" }
  );
  assert.deepEqual(
    zip.parseIdentityPackEntryPath("OptionalVersion/Data/SFSE/Plugins/OSFIdentity/Packs/Ozooma_Pack/Starfield.esm/000059A7.npc"),
    { packName: "Ozooma_Pack", plugin: "Starfield.esm", localFormId: "000059A7", ext: "npc" }
  );
  console.log("PASS ZIP writer/reader round-trip, path-segment checks & wrapped pack detection");

  // 7. ESM scanner: Small (ESL), Medium, zlib, master override, localized STRINGS, late RACE
  const smallPlugin = buildSyntheticPlugin({
    flags: 0x101,
    masters: ["Starfield.esm"],
    groups: [
      ["NPC_", [
        record("NPC_", 0x01000801, Buffer.concat([
          field("EDID", Buffer.from("Mod_Follower_Aria\0")),
          field("FULL", Buffer.from("Aria Vance\0")),
          field("ACBS", Buffer.concat([u32(0x21), Buffer.alloc(20)])),
          field("RNAM", u32(0x0000347d))
        ]), 0x40000),
        record("NPC_", 0x01000802, Buffer.concat([
          field("EDID", Buffer.from("Mod_Alien_Kael\0")),
          field("FULL", Buffer.from("Kael\0")),
          field("ACBS", Buffer.concat([u32(0x20), Buffer.alloc(20)])),
          field("RNAM", u32(0x01000810))
        ]), 0),
        record("NPC_", 0x00005983, Buffer.concat([
          field("EDID", Buffer.from("Companion_SarahMorgan\0")),
          field("FULL", Buffer.from("Sarah Morgan\0")),
          field("ACBS", Buffer.concat([u32(0x21), Buffer.alloc(20)])),
          field("RNAM", u32(0x0000347d))
        ]), 0)
      ]],
      ["RACE", [
        record("RACE", 0x01000810, Buffer.concat([field("EDID", Buffer.from("CustomStarRace\0"))]), 0)
      ]]
    ]
  });
  const scannedSmall = await esm.scanPluginBuffer("MyFollower.esm", smallPlugin);
  assert.equal(scannedSmall.tier, "small");
  assert.equal(scannedSmall.npcs.find(n => n.n === "Aria Vance").id, "00000801");
  assert.match(scannedSmall.npcs.find(n => n.n === "Kael").race, /CustomStarRace/);
  assert.equal(scannedSmall.npcs.find(n => n.n === "Sarah Morgan").override, true);

  const mediumStrings = buildStringsTable([[42, "Captain Mira"]]);
  const mediumPlugin = buildSyntheticPlugin({
    flags: 0x481,
    masters: ["Starfield.esm"],
    groups: [
      ["NPC_", [
        record("NPC_", 0x01001280, Buffer.concat([
          field("EDID", Buffer.from("Med_CaptainMira\0")),
          field("FULL", u32(42)),
          field("ACBS", Buffer.concat([u32(0x21), Buffer.alloc(20)])),
          field("RNAM", u32(0x0000347d))
        ]), 0)
      ]]
    ]
  });
  const scannedMed = await esm.scanPluginBuffer("MediumMod.esm", mediumPlugin, {
    stringsMap: esm.parseStringsFile(mediumStrings)
  });
  assert.equal(scannedMed.npcs[0].n, "Captain Mira");
  assert.equal(scannedMed.npcs[0].id, "00001280");
  // .esl extension is treated as small tier even if header flag 0x100 is omitted
  const eslNoFlag = buildSyntheticPlugin({
    flags: 0x01,
    masters: ["Starfield.esm"],
    groups: [["NPC_", [
      record("NPC_", 0x01000805, Buffer.concat([
        field("EDID", Buffer.from("Esl_Follower\0")),
        field("FULL", Buffer.from("Juno\0")),
        field("ACBS", Buffer.concat([u32(0x21), Buffer.alloc(20)])),
        field("RNAM", u32(0x0000347d))
      ]), 0)
    ]]]
  });
  const scannedEsl = await esm.scanPluginBuffer("TinyMod.esl", eslNoFlag);
  assert.equal(scannedEsl.tier, "small");
  assert.equal(scannedEsl.npcs[0].id, "00000805");
  console.log("PASS ESM scanner (Small/Medium/.esl, zlib, master override, localized STRINGS, late RACE)");

  // 8. Log Inspector parser (including apostrophes in pack/detail, multi-line Glaze errors, OverlayRuntime warnings)
  const sampleLog = [
    "[08:28:12.499] [54312] [I] OSF Identity v1.0.0.0",
    "[08:28:49.390] [11372] [W] [PackScanner] preset issue: Broken/Starfield.esm/00005983.json:42: invalid_json (1:42: expected_comma",
    "   {\"Name\": \"Broken\"}",
    "               ^)",
    "[08:28:49.400] [11372] [W] [PackScanner] assignment skipped: target ShatteredSpace.esm:16928 plugin not loaded",
    "[08:28:49.410] [11372] [W] [PackScanner] preset rejected: preset='Sarah's_Hana/Starfield.esm/00005983.json' unresolved dependency field='HeadParts[0]' value='Starfield.esm|123' code='headpart_not_valid_for_race' detail='head-part's valid-races form list excludes the resolved race'",
    "[08:28:49.420] [11372] [I] [PackScanner] preset selection overview: 2 valid, 1 winning, 1 shadowed",
    "[08:28:49.421] [11372] [D] [PackScanner] preset winner: base=0x00005983 target Starfield.esm:00005983 pack='A_Sarah's_Pack' preset='A_Sarah's_Pack/Starfield.esm/00005983.json'",
    "[08:28:49.422] [11372] [I] [PackScanner] preset loser: base=0x00005983 target Starfield.esm:00005983 pack='Z_Sarah's_Pack' preset='Z_Sarah's_Pack/Starfield.esm/00005983.json' is shadowed by alphabetically earlier pack='A_Sarah's_Pack' preset='A_Sarah's_Pack/Starfield.esm/00005983.json'",
    "[08:28:49.430] [11372] [I] [OverlayRuntime] startup apply complete: ready=1 awaitingAVM=0 failed=0",
    "[08:28:49.431] [11372] [I] [PackScanner] startup scan complete; overlay runtime armed",
    "[08:29:10.100] [11372] [W] [OverlayRuntime] face-texture composition timed out for base=0x00005983, disabling base"
  ].join("\n");
  const report = logInspector.parseIdentityLog(sampleLog, catalog);
  assert.equal(report.version, "1.0.0.0");
  assert.equal(report.armed, true);
  assert.deepEqual(report.overview, { valid: 2, winning: 1, shadowed: 1 });
  assert.equal(report.winners[0].npcName, "Sarah Morgan");
  assert.equal(report.winners[0].pack, "A_Sarah's_Pack");
  assert.equal(report.shadowed[0].npcName, "Sarah Morgan");
  assert.equal(report.shadowed[0].winningPack, "A_Sarah's_Pack");
  assert.equal(report.shadowed[0].losingPack, "Z_Sarah's_Pack");
  assert.equal(report.issues.length, 3);
  assert.equal(report.issues[0].code, "invalid_json");
  assert.equal(report.issues[0].npcName, "Sarah Morgan");
  assert.equal(report.issues[1].npcName, "Sahima Ka'dic"); // 16928 == 0x4220
  assert.equal(report.issues[2].code, "headpart_not_valid_for_race");
  assert.equal(report.issues[2].npcName, "Sarah Morgan");
  assert.match(report.issues[2].detail, /head-part's valid-races/);
  assert.equal(report.runtimeWarnings.length, 1);
  assert.match(report.runtimeWarnings[0], /composition timed out/);

  const sliderLine = (pack, id) => `[08:28:49.410] [11372] [W] [PackScanner] preset rejected: preset='${pack}/Starfield.esm/00005983.json' unresolved dependency field='FacialBoneRegionDataA.SlidersA.ID' value='${id}' code='bone_slider_not_found' detail='ID is absent from the race/sex chargen descriptor map'`;
  const sliderReport = logInspector.parseIdentityLog([sliderLine("A", 92), sliderLine("A", 128), sliderLine("B", 92)].join("\n"), catalog);
  assert.deepEqual(sliderReport.issues.map(i => i.value), ["92, 128", "92"], "one issue per preset");
  assert.match(sliderReport.issues[0].hint, /face slider mod/);
  console.log("PASS OSF Identity.log inspector parser (apostrophes, multi-line JSON, OverlayRuntime warnings)");
}

run().catch(err => {
  console.error(err);
  process.exitCode = 1;
});
