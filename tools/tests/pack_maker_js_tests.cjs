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
const editor = require(path.join(srcDir, "editor.js"));
const fomod = require(path.join(srcDir, "fomod.js"));
const mixer = require(path.join(srcDir, "mixer.js"));
const bridge = require(path.join(srcDir, "bridge.js"));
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
  const sarahJsonPath = path.join(repoRoot, "fixtures", "osf-identity", "Packs", "osf.identity-chargen-smoke", "Starfield.esm", "00005983.json");
  const sarahJsonBytes = fs.readFileSync(sarahJsonPath);
  const sarahJsonRes = validator.validatePresetFile("00005983.json", sarahJsonBytes, catalog);
  assert.equal(sarahJsonRes.ok, true, "real CharGenMenu .json should validate");
  assert.equal(sarahJsonRes.meta.sex, "F");
  assert.equal(sarahJsonRes.meta.isHumanRace, true);
  assert.deepEqual(sarahJsonRes.meta.thirdPartyDeps, ["ExampleHairMod.esm"]);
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
  assert.match(bbcode, /ExampleHairMod\.esm/);
  assert.match(bbcode, /my_modded_glam_mask\.dds/);
  assert.match(bbcode, /Sarah Morgan/);
  assert.ok(validator.checkPackNameHygiene("Sarah", [{}]).length > 0);
  assert.equal(validator.checkPackNameHygiene("Ozooma_Sarah_Overhaul", [{}]).length, 0);
  console.log("PASS custom loose texture detection, pack hygiene, and Nexus BBCode export");

  // 2b. Face sliders the base game lacks for this sex (Identity rejects the preset without them)
  const withSliders = (sliders, changes = {}) => validator.validatePresetFile("Sliders.json",
    Buffer.from(JSON.stringify({ ...sarahObj, ...changes, AdditionalSliders: sliders })), catalog);
  assert.deepEqual(withSliders({ "2": 0.5, "79": -0.5 }).meta.extraFaceSliders, []);
  for (const ambiguous of [
    { AdditionalSliders: { "0108": -0.5, "108": 0.5 } },
    { Morphs: { "1": { Chin: 0.1 }, "01": { Eyes: 0.2 } } }
  ]) {
    const bytes = Buffer.from(JSON.stringify({ ...sarahObj, ...ambiguous }));
    assert.equal(validator.validatePresetFile("Sarah.json", bytes, catalog).issues[0]?.code, "duplicate_numeric_id");
    assert.equal(editor.updateBodyWeights("Sarah.json", bytes, catalog, { thin: 0.23 }).ok, false);
  }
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
  const missingGroup = structuredClone(ckSliderObj);
  missingGroup.FacialBoneRegionDataA[0].SlidersA.push({ GroupName: "", ID: 0, Value: 0.1 });
  const badGroup = validator.validatePresetFile("Ck.npc", Buffer.from(JSON.stringify(missingGroup)), catalog);
  assert.equal(badGroup.issues[0]?.code, "missing_slider_group");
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
    ["Missing Race plugin in Dependencies rejected", "dep.json", Buffer.from(JSON.stringify({ ...sarahObj, Dependencies: ["ExampleHairMod.esm"] })), "missing_dependency"],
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
  assert.equal(validator.validatePackName("Sarah_Overhaul").ok, true);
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
    { name: "SFSE/Plugins/OSF/Identity/Packs/Author..Sarah/Starfield.esm/00005983.json", data: sarahJsonBytes },
    { name: "SFSE/Plugins/OSF/Identity/Packs/Author..Sarah/README.txt", data: "Hello" }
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
    zip.parseIdentityPackEntryPath("MyMo2Mod/SFSE/Plugins/OSF/Identity/Packs/Ozooma_Pack/Starfield.esm/00005983.json"),
    { packName: "Ozooma_Pack", plugin: "Starfield.esm", localFormId: "00005983", ext: "json" }
  );
  assert.deepEqual(
    zip.parseIdentityPackEntryPath("OptionalVersion/Data/SFSE/Plugins/OSF/Identity/Packs/Ozooma_Pack/Starfield.esm/000059A7.npc"),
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
    "[08:28:49.410] [11372] [W] [PackScanner] preset rejected: preset='Sarah_Alt/Starfield.esm/00005983.json' unresolved dependency field='HeadParts[0]' value='Starfield.esm|123' code='headpart_not_valid_for_race' detail='head-part's valid-races form list excludes the resolved race'",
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
  assert.equal(report.shadowed[0].reason, "unknown");
  assert.doesNotMatch(report.shadowed[0].hint, /rename|00_/);
  for (const [reason, advice] of [["pin", /NPC pin/], ["priority", /Pack priority/], ["alphabetical", /Folder names/]]) {
    const current = sampleLog
      .replace("2 valid, 1 winning, 1 shadowed", "1 winning, 1 unevaluated")
      .replace("by alphabetically earlier pack=", "by pack=")
      .replace(/(is shadowed by pack=.*)$/m, "$1 reason=" + reason);
    const parsed = logInspector.parseIdentityLog(current, catalog);
    assert.deepEqual(parsed.overview, { winning: 1, shadowed: 1 });
    assert.equal(parsed.shadowed[0].reason, reason);
    assert.equal(parsed.shadowed[0].winningPreset, report.shadowed[0].winningPreset);
    assert.match(parsed.shadowed[0].hint, advice);
  }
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

  // 9. Improved NPC auto-match (titles like Supervisor Lin, short names like Sam, DLC hex IDs, EditorID, filename precedence)
  assert.equal(validator.suggestNpcForPreset("Lin.json", { sex: "F", presetName: "Octavia" }, catalog.npcs).n, "Supervisor Lin");
  assert.equal(validator.suggestNpcForPreset("Sam.json", { sex: "M", presetName: "" }, catalog.npcs).n, "Sam Coe");
  assert.equal(validator.suggestNpcForPreset("SamCoe_Look.json", { sex: "M", presetName: "" }, catalog.npcs).n, "Sam Coe");
  assert.equal(validator.suggestNpcForPreset("00004220.json", { sex: "F", presetName: "" }, catalog.npcs).n, "Sahima Ka'dic");
  assert.equal(validator.suggestNpcForPreset("MyExport.npc", { sex: "F", presetName: "UC_NA_AmoliBava" }, catalog.npcs).n, "Amoli Bava");
  assert.equal(validator.suggestNpcForPreset("Andreja_Reimagined.npc", { sex: "F", presetName: "Companion_SarahMorgan" }, catalog.npcs).n, "Andreja");
  console.log("PASS NPC auto-suggest (Supervisor Lin, Sam, DLC FormID, EditorID, filename precedence)");

  // 10. Preset Inspector (CharGen .json + CK .npc + CharGen .npc)
  const sarahIns = editor.inspectPreset("00005983.json", sarahJsonBytes, catalog);
  assert.ok(sarahIns);
  assert.equal(sarahIns.summary.hairColor, "Blonde");
  assert.equal(sarahIns.summary.eyeColor, "Green");
  assert.equal(sarahIns.summary.skinTone, 2);
  assert.equal(sarahIns.bodyMorphs.length, 5);
  assert.equal(sarahIns.headParts.filter(h => h.isThirdParty).length, 2);
  assert.equal(sarahIns.headParts.filter(h => !h.isThirdParty && h.removable).length, 0);
  assert.equal(sarahIns.layers[0].colorMode, "untinted"); // Dermaesthetic
  assert.equal(sarahIns.layers[8].group, "Eyeliner1");
  assert.equal(sarahIns.layers[8].hex, "#0b0b0b");
  assert.equal(sarahIns.layers[8].packedIntensity, 64);
  assert.deepEqual(sarahIns.extraSliders.zeroIds, [108], "float-noise 1e-9 extra slider should classify as unused/zero");
  assert.equal(sarahIns.extraSliders.nonZero.length, 1);

  const ckSarahBytes = fs.readFileSync(ckSarahPath);
  const ckIns = editor.inspectPreset("Sarah.npc", ckSarahBytes, catalog);
  assert.ok(ckIns);
  assert.equal(ckIns.isCharGenMenuNpc, false);
  assert.equal(ckIns.layers[0].intensityScale, 64);
  assert.equal(ckIns.layers[0].colorMode, "named");
  assert.equal(ckIns.headParts.find(h => h.slotLabel === "Face").removable, false);
  assert.equal(ckIns.headParts.find(h => h.slotLabel === "Jewelry").removable, true);

  const cgSarahBytes = fs.readFileSync(cgSarahPath);
  const cgIns = editor.inspectPreset("Sarah.npc", cgSarahBytes, catalog);
  assert.ok(cgIns);
  assert.equal(cgIns.isCharGenMenuNpc, true);
  assert.equal(cgIns.layers[0].intensityScale, 128);
  console.log("PASS Preset Inspector for CharGen .json, CK .npc, and CharGen .npc");

  // 11. 1-click safe fixes (BOM, wrong extension, sync/dedupe deps, dedupe headparts, tint quantization)
  const bomBytes = Buffer.concat([Buffer.from([0xef, 0xbb, 0xbf]), sarahJsonBytes]);
  const bomVal = validator.validatePresetFile("bom.json", bomBytes, catalog);
  assert.equal(editor.diagnoseFixableIssues("bom.json", bomBytes, bomVal, catalog)[0].id, "strip_bom");
  const bomFixed = editor.applyQuickFix("bom.json", bomBytes, "strip_bom", catalog);
  assert.equal(bomFixed.ok, true);
  assert.equal(bomFixed.validation.ok, true);

  const wrongExtVal = validator.validatePresetFile("renamed.json", ckSarahBytes, catalog);
  assert.equal(editor.diagnoseFixableIssues("renamed.json", ckSarahBytes, wrongExtVal, catalog)[0].id, "fix_extension");
  const extFixed = editor.applyQuickFix("renamed.json", ckSarahBytes, "fix_extension", catalog);
  assert.equal(extFixed.fileName, "renamed.npc");
  assert.equal(extFixed.validation.ok, true);

  const wrongNpcVal = validator.validatePresetFile("renamed.npc", sarahJsonBytes, catalog);
  const extFixed2 = editor.applyQuickFix("renamed.npc", sarahJsonBytes, "fix_extension", catalog);
  assert.equal(extFixed2.fileName, "renamed.json");
  assert.equal(extFixed2.validation.ok, true);

  const missingDepBytes = Buffer.from(JSON.stringify({ ...sarahObj, Dependencies: ["ExampleHairMod.esm", "ExampleHairMod.esm"] }));
  const missingDepVal = validator.validatePresetFile("dep.json", missingDepBytes, catalog);
  assert.equal(editor.diagnoseFixableIssues("dep.json", missingDepBytes, missingDepVal, catalog)[0].id, "sync_dependencies");
  const depFixed = editor.applyQuickFix("dep.json", missingDepBytes, "sync_dependencies", catalog);
  assert.equal(depFixed.validation.ok, true);

  const dupHpBytes = Buffer.from(JSON.stringify({ ...sarahObj, HeadParts: ["Starfield.esm|00012203", ...sarahObj.HeadParts] }));
  const dupHpVal = validator.validatePresetFile("dup.json", dupHpBytes, catalog);
  assert.equal(editor.diagnoseFixableIssues("dup.json", dupHpBytes, dupHpVal, catalog)[0].id, "dedupe_headparts");
  const dupFixed = editor.applyQuickFix("dup.json", dupHpBytes, "dedupe_headparts", catalog);
  assert.equal(dupFixed.validation.ok, true);

  const badTintBytes = Buffer.from(JSON.stringify({ ...sarahObj, HeadPartData: [{ ...sarahObj.HeadPartData[0], Intensity: 0.29 }, ...sarahObj.HeadPartData.slice(1)] }));
  const badTintVal = validator.validatePresetFile("tint.json", badTintBytes, catalog);
  assert.equal(editor.diagnoseFixableIssues("tint.json", badTintBytes, badTintVal, catalog)[0].id, "quantize_intensities");
  const tintFixed = editor.applyQuickFix("tint.json", badTintBytes, "quantize_intensities", catalog);
  assert.equal(tintFixed.validation.ok, true);
  console.log("PASS 1-click safe fixes (BOM, wrong extension, dependencies, duplicate headparts, tint quantization)");

  // 12. Extra slider stripping + safe preset edits (.json and .npc)
  const strippedZero = editor.stripExtraFaceSliders("00005983.json", sarahJsonBytes, catalog, { onlyZero: true });
  assert.equal(strippedZero.ok, true);
  assert.equal(strippedZero.validation.meta.extraFaceSliders.length, 1);
  assert.ok(!strippedZero.validation.meta.extraFaceSliders.includes(108));

  const strippedAll = editor.stripExtraFaceSliders("00005983.json", sarahJsonBytes, catalog, { onlyZero: false });
  assert.equal(strippedAll.ok, true);
  assert.deepEqual(strippedAll.validation.meta.extraFaceSliders, []);

  const ckWithExtra = JSON.parse(ckSarahBytes.toString("utf8"));
  ckWithExtra.FacialBoneRegionDataA[0].SlidersA.push({ GroupName: "", ID: 95, Value: 0.0 }, { GroupName: "", ID: -1, Value: 0.25 });
  const ckWithExtraBytes = Buffer.from(JSON.stringify(ckWithExtra));
  const ckStrippedZero = editor.stripExtraFaceSliders("Ck.npc", ckWithExtraBytes, catalog, { onlyZero: true });
  assert.deepEqual(ckStrippedZero.validation.meta.extraFaceSliders, [4294967295]);
  const ckStrippedAll = editor.stripExtraFaceSliders("Ck.npc", ckStrippedZero.bytes, catalog, { onlyZero: false });
  assert.deepEqual(ckStrippedAll.validation.meta.extraFaceSliders, []);

  // Face layer edits + removal
  const editedLayer = editor.updateFaceLayer("00005983.json", sarahJsonBytes, catalog, 8, { hex: "#204080", a: 120, packedIntensity: 64 });
  assert.equal(editedLayer.ok, true);
  const editedIns = editor.inspectPreset("00005983.json", editedLayer.bytes, catalog);
  assert.equal(editedIns.layers[8].hex, "#204080");
  assert.equal(editedIns.layers[8].color.a, 120);
  assert.equal(editedIns.layers[8].intensity, 0.5);

  const customTexBytes = Buffer.from(JSON.stringify(customTexObj));
  const removedCustomLayer = editor.removeFaceLayer("Custom.json", customTexBytes, catalog, 0);
  assert.equal(removedCustomLayer.ok, true);
  assert.deepEqual(removedCustomLayer.validation.meta.customTextures, []);

  // Modded HeadParts removal auto-prunes Dependencies; vanilla HeadPart removal refused
  assert.equal(editor.removeHeadPart("00005983.json", sarahJsonBytes, catalog, { bucket: "chargen", index: 2 }).ok, false);
  const rmHp1 = editor.removeHeadPart("00005983.json", sarahJsonBytes, catalog, { bucket: "chargen", index: 0 });
  assert.equal(rmHp1.ok, true);
  assert.deepEqual(rmHp1.validation.meta.thirdPartyDeps, ["ExampleHairMod.esm"]);
  const rmHp2 = editor.removeHeadPart("00005983.json", rmHp1.bytes, catalog, { bucket: "chargen", index: 0 });
  assert.equal(rmHp2.ok, true);
  assert.deepEqual(rmHp2.validation.meta.thirdPartyDeps, []);

  // CK .npc layer CustomColorValue, headpart slot clearing (keeps 14 slots!), body weights & regions
  const ckRgb = editor.updateFaceLayer("Sarah.npc", ckSarahBytes, catalog, 0, { hex: "#112233", a: 200, packedIntensity: 32 });
  assert.equal(ckRgb.ok, true);
  assert.equal(editor.inspectPreset("Sarah.npc", ckRgb.bytes, catalog).layers[0].colorMode, "custom");
  const ckRgbCleared = editor.updateFaceLayer("Sarah.npc", ckRgb.bytes, catalog, 0, { clearCustomColor: true });
  assert.equal(ckRgbCleared.ok, true);
  assert.equal(editor.inspectPreset("Sarah.npc", ckRgbCleared.bytes, catalog).layers[0].colorMode, "named");

  assert.equal(editor.removeHeadPart("Sarah.npc", ckSarahBytes, catalog, { bucket: "unique", index: 1 }).ok, false);
  const ckJewelryCleared = editor.removeHeadPart("Sarah.npc", ckSarahBytes, catalog, { bucket: "unique", index: 7 });
  assert.equal(ckJewelryCleared.ok, true);
  const ckJewelryDoc = JSON.parse(Buffer.from(ckJewelryCleared.bytes).toString("utf8"));
  assert.equal(ckJewelryDoc.UniqueHeadPartsA.length, 14);
  assert.equal(ckJewelryDoc.UniqueHeadPartsA[7], "");

  const bodyW = editor.updateBodyWeights("00005983.json", sarahJsonBytes, catalog, { thin: 0.4, muscular: 0.25, heavy: 0.1 });
  assert.equal(bodyW.ok, true);
  const bodyRCleared = editor.updateBodyMorphRegions("00005983.json", bodyW.bytes, catalog, []);
  assert.equal(bodyRCleared.ok, true);
  assert.equal(bodyRCleared.validation.meta.hasBodyMorphs, false);
  const bodyRInit = editor.updateBodyMorphRegions("00005983.json", bodyRCleared.bytes, catalog, [-1.5, -0.25, 0, 0.5, 1.5]);
  assert.equal(bodyRInit.ok, true);
  assert.equal(bodyRInit.validation.meta.hasBodyMorphs, true);
  assert.deepEqual(editor.inspectPreset("00005983.json", bodyRInit.bytes, catalog).bodyMorphs, [-1, -0.25, 0, 0.5, 1]);
  const badBodyObj = JSON.parse(Buffer.from(bodyRInit.bytes).toString("utf8"));
  badBodyObj.BodyMorphRegionValues[0] = -1.01;
  assert.equal(validator.validatePresetFile("00005983.json", Buffer.from(JSON.stringify(badBodyObj)), catalog).ok, false);
  const ckSignedBody = editor.updateBodyMorphRegions("Sarah.npc", ckSarahBytes, catalog, [-1, -0.5, 0, 0.25, 1]);
  assert.equal(ckSignedBody.ok, true);
  assert.deepEqual(editor.inspectPreset("Sarah.npc", ckSignedBody.bytes, catalog).bodyMorphs, [-1, -0.5, 0, 0.25, 1]);
  console.log("PASS extra slider strip and safe preset edits (.json and .npc)");

  // 13. FOMOD 5.0 XML generator, README/BBCode FOMOD note, and ZIP FOMOD round-trip detection
  assert.equal(fomod.escapeXml("A & B <C> \"D\" 'E'\x01"), "A &amp; B &lt;C&gt; &quot;D&quot; &apos;E&apos;");

  const fomodEntriesMultiGroup = [
    {
      sourceFileName: "00005983.json",
      meta: sarahJsonRes.meta,
      inspection: sarahIns,
      target: { name: "Sarah Morgan", plugin: "Starfield.esm", localFormId: "00005983", group: "companion", tag: "Constellation", manual: false }
    },
    {
      sourceFileName: "Lin.json",
      meta: strippedAll.validation.meta,
      inspection: editor.inspectPreset("00005983.json", strippedAll.bytes, catalog),
      target: { name: "Supervisor Lin", plugin: "Starfield.esm", localFormId: "00005638", group: "crew", tag: "Elite Crew", manual: false }
    },
    {
      sourceFileName: "Sahima.npc",
      meta: ckSarahRes.meta,
      inspection: ckIns,
      target: { name: "Sahima Ka'dic", plugin: "ShatteredSpace.esm", localFormId: "00004220", group: "crew", tag: "Shattered Space", manual: false }
    }
  ];
  const fomodFiles = fomod.buildFomodFiles("Ozooma_Companions", fomodEntriesMultiGroup, {
    author: "ozooma10",
    version: "1.2.0",
    summary: "Companions & Crew overhaul"
  });
  assert.deepEqual(fomodFiles.map(f => f.name), ["fomod/info.xml", "fomod/ModuleConfig.xml"]);
  assert.match(fomodFiles[0].data, /<Name>Ozooma_Companions<\/Name>/);
  assert.match(fomodFiles[0].data, /<Version MachineVersion="1\.2\.0\.0">1\.2\.0<\/Version>/);
  assert.match(fomodFiles[1].data, /<group name="Constellation &amp; Companions" type="SelectAny">/);
  assert.match(fomodFiles[1].data, /<group name="Elite Crew" type="SelectAny">/);
  assert.match(fomodFiles[1].data, /<plugin name="Sahima Ka&apos;dic">/);
  assert.match(fomodFiles[1].data, /ExampleHairMod\.esm/);
  assert.match(fomodFiles[1].data, /SFSE\\Plugins\\OSF\\Identity\\Packs\\Ozooma_Companions\\Starfield\.esm\\00005983\.json/);

  // Single-group pack uses SelectAtLeastOne & disambiguates duplicate names
  const dupNameEntries = [
    {
      sourceFileName: "ClientF.json",
      meta: sarahJsonRes.meta,
      target: { name: "Client", plugin: "Starfield.esm", localFormId: "0039113E", group: "named", tag: "Neon", manual: false }
    },
    {
      sourceFileName: "ClientM.npc",
      meta: ckSarahRes.meta,
      target: { name: "Client", plugin: "Starfield.esm", localFormId: "0039113F", group: "named", tag: "Neon", manual: false }
    }
  ];
  const singleGroupXml = fomod.buildFomodModuleConfigXml("Ozooma_Clients", dupNameEntries, {});
  assert.match(singleGroupXml, /<group name="Included NPCs" type="SelectAtLeastOne">/);
  assert.match(singleGroupXml, /<plugin name="Client \(Starfield\.esm:0039113E\)">/);
  assert.match(singleGroupXml, /<plugin name="Client \(Starfield\.esm:0039113F\)">/);

  // README & BBCode note FOMOD when requested
  assert.match(validator.buildPackReadme("Ozooma_Companions", fomodEntriesMultiGroup, { includeFomod: true }), /FOMOD installer/);
  assert.match(validator.buildNexusBbcode("Ozooma_Companions", fomodEntriesMultiGroup, { includeFomod: true }), /FOMOD installer/);

  // ZIP round-trip detects FOMOD while preserving preset packInfo
  const fomodZipBytes = await zip.createZip([
    ...fomodFiles,
    { name: "SFSE/Plugins/OSF/Identity/Packs/Ozooma_Companions/Starfield.esm/00005983.json", data: sarahJsonBytes },
    { name: "SFSE/Plugins/OSF/Identity/Packs/Ozooma_Companions/Starfield.esm/00005638.json", data: strippedAll.bytes },
    { name: "SFSE/Plugins/OSF/Identity/Packs/Ozooma_Companions/README.txt", data: "Readme" }
  ]);
  const fomodArc = await zip.extractPackArchive(fomodZipBytes);
  assert.equal(fomodArc.hasFomod, true);
  assert.equal(fomodArc.presets.length, 2);
  assert.equal(fomodArc.presets[0].packInfo.packName, "Ozooma_Companions");
  const plainArc = await zip.extractPackArchive(packZip);
  assert.equal(plainArc.hasFomod, false);
  console.log("PASS FOMOD 5.0 XML generator, README/BBCode notes, and ZIP round-trip FOMOD detection");

  // 14. Per-dependency NPC attribution + sanitized Nexus URL links in BBCode & README
  assert.equal(validator.sanitizeDependencyUrl("https://www.nexusmods.com/starfield/mods/12345"), "https://www.nexusmods.com/starfield/mods/12345");
  assert.equal(validator.sanitizeDependencyUrl("javascript:alert(1)"), "");
  assert.equal(validator.sanitizeDependencyUrl("https://example.com/bad]bracket"), "");
  assert.equal(validator.formatNpcAttribution(["Sarah Morgan"], 2), "only Sarah Morgan");
  assert.equal(validator.formatNpcAttribution(["Sarah Morgan", "Supervisor Lin"], 2), "all 2 NPCs");
  assert.equal(validator.formatNpcAttribution(["A", "B", "C", "D"], 5), "A, B, C +1 more");

  const attrEntries = [
    {
      sourceFileName: "00005983.json",
      meta: sarahJsonRes.meta,
      target: { name: "Sarah Morgan", plugin: "Starfield.esm", localFormId: "00005983" }
    },
    {
      sourceFileName: "Andreja.npc",
      meta: ckSarahRes.meta,
      target: { name: "Andreja", plugin: "Starfield.esm", localFormId: "000059A7" }
    }
  ];
  const attrAudit = validator.collectPackAudit(attrEntries);
  const hairReq = attrAudit.requirements.find(r => r.key === "plugin:examplehairmod.esm");
  assert.ok(hairReq);
  assert.deepEqual(hairReq.npcs, ["Sarah Morgan"]);
  const sliderReq = attrAudit.requirements.find(r => r.key === "extra_sliders");
  assert.ok(sliderReq);
  assert.deepEqual(sliderReq.npcs, ["Sarah Morgan"]);

  const depUrls = {
    "framework:osf_identity": "https://www.nexusmods.com/starfield/mods/99999",
    "plugin:examplehairmod.esm": "https://www.nexusmods.com/starfield/mods/8364",
    "extra_sliders": "https://www.nexusmods.com/starfield/mods/6510"
  };
  const linkedBbcode = validator.buildNexusBbcode("Ozooma_Companions", attrEntries, { dependencyUrls: depUrls });
  assert.match(linkedBbcode, /\[url=https:\/\/www\.nexusmods\.com\/starfield\/mods\/99999\]\[b\]OSF Identity\[\/b\]\[\/url\]/);
  assert.match(linkedBbcode, /\[url=https:\/\/www\.nexusmods\.com\/starfield\/mods\/8364\]\[font=Courier New\]ExampleHairMod\.esm\[\/font\]\[\/url\] \(required hair\/headpart mod — needed for only Sarah Morgan\)/);
  assert.match(linkedBbcode, /\[url=https:\/\/www\.nexusmods\.com\/starfield\/mods\/6510\]The face slider mod.*needed for only Sarah Morgan/);
  const linkedReadme = validator.buildPackReadme("Ozooma_Companions", attrEntries, { dependencyUrls: depUrls });
  assert.match(linkedReadme, /ExampleHairMod\.esm \[needed for: only Sarah Morgan\] — https:\/\/www\.nexusmods\.com\/starfield\/mods\/8364/);
  console.log("PASS per-dependency NPC attribution and sanitized Nexus URL links in BBCode & README");

  // 15. Multi-pack conflict analyzer (exact ManagerConfig.cpp ordinal ASCII ordering)
  const mixSlots = [
    { id: 1, sourcePackName: "aa_pack", target: { name: "Sarah Morgan", plugin: "Starfield.esm", localFormId: "00005983" } },
    { id: 2, sourcePackName: "a_pack", target: { name: "Sarah Morgan", plugin: "Starfield.esm", localFormId: "00005983" } },
    { id: 3, sourcePackName: "a-pack", target: { name: "Sarah Morgan", plugin: "Starfield.esm", localFormId: "00005983" } },
    { id: 4, sourcePackName: "a_pack", target: { name: "Andreja", plugin: "Starfield.esm", localFormId: "000059A7" } }
  ];
  const mixState = mixer.analyzeMultiPackState(mixSlots);
  assert.equal(mixState.isMultiPack, true);
  assert.deepEqual(mixState.sourcePacks, ["a-pack", "a_pack", "aa_pack"], "ordinal ASCII order: '-' < '_' < 'a'");
  assert.equal(mixState.conflicts.length, 1);
  assert.equal(mixState.conflicts[0].hasPackPrecedence, true);
  assert.equal(mixState.conflicts[0].winnerSlotId, 3);
  assert.equal(mixState.conflicts[0].winnerPackId, "a-pack");
  assert.deepEqual(mixState.conflicts[0].candidates.map(c => c.packId), ["a-pack", "a_pack", "aa_pack"]);
  assert.equal(mixState.conflicts[0].candidates[0].isAlphabeticalWinner, true);
  assert.equal(mixState.conflicts[0].candidates[1].shadowedByPack, "a-pack");

  // Loose files without sourcePackName still report conflict without claiming alphabetical precedence
  const looseConflict = mixer.analyzeMultiPackState([
    { id: 10, sourcePackName: "", target: { name: "Sarah Morgan", plugin: "Starfield.esm", localFormId: "00005983" } },
    { id: 11, sourcePackName: "Z_Pack", target: { name: "Sarah Morgan", plugin: "Starfield.esm", localFormId: "00005983" } }
  ]);
  assert.equal(looseConflict.conflicts.length, 1);
  assert.equal(looseConflict.conflicts[0].hasPackPrecedence, false);

  assert.equal(mixer.suggestOverridePackName("a-pack", ["a-pack", "a_pack"], ""), "00_Custom_Mix");
  assert.equal(mixer.suggestOverridePackName("a-pack", ["a-pack", "a_pack"], "ozooma10"), "00_ozooma10_Custom_Mix");
  assert.equal(mixer.suggestOverridePackName("My_Roster", ["a-pack", "a_pack"], ""), "00_My_Roster");
  console.log("PASS multi-pack conflict analyzer (ManagerConfig.cpp ordinal ASCII parity)");

  // 16. Live MO2 / USVFS loopback bridge client (offline gating, token stripping, base64, badges)
  assert.equal(bridge.initFromLocation({ hostname: "", search: "?token=0123456789abcdef0123456789abcdef" }, null), false);
  assert.equal(bridge.isActive(), false, "file:// URL must never activate bridge");
  assert.equal(bridge.initFromLocation({ hostname: "ozooma10.github.io", search: "?token=0123456789abcdef0123456789abcdef" }, null), false);
  assert.equal(bridge.isActive(), false, "remote web origin must never activate bridge");
  assert.equal(bridge.initFromLocation({ hostname: "127.0.0.1", search: "?token=short" }, null), false);
  assert.equal(bridge.isActive(), false, "invalid token must not activate bridge");

  let replacedUrl = null;
  const fakeHist = { replaceState: (_s, _t, u) => { replacedUrl = u; } };
  assert.equal(
    bridge.initFromLocation({ hostname: "127.0.0.1", pathname: "/", search: "?token=0123456789abcdef0123456789abcdef&keep=1", hash: "#top" }, fakeHist),
    true
  );
  assert.equal(bridge.isActive(), true);
  assert.equal(bridge.wasConnected(), true);
  assert.equal(replacedUrl, "/?keep=1#top", "session token must be stripped from browser address bar");

  // Reset to inactive for cleanliness
  assert.equal(bridge.initFromLocation({ hostname: "", search: "" }, null), false);
  assert.equal(bridge.bytesToBase64(new Uint8Array([79, 83, 70, 33])), "T1NGIQ==");
  assert.equal(bridge.summarizePluginStatus("enabled").cls, "ok");
  assert.equal(bridge.summarizePluginStatus("disabled").cls, "warn");
  assert.equal(bridge.summarizePluginStatus("missing").cls, "err");
  assert.equal(bridge.summarizePluginStatus("unknown"), null);
  assert.equal(bridge.summarizeTextureStatus("found_loose").cls, "ok");
  assert.equal(bridge.summarizeTextureStatus("not_found_loose").cls, "warn");
  console.log("PASS MO2 loopback bridge client (origin gating, token stripping, base64, status badges)");

  // 17. Distribution packs (.ref validation, ZIP CharGen preset detection, FOMOD/README/BBCode, Log Inspector)
  assert.deepEqual(validator.validateReferencePath("\uFEFFExample Sarah.json\r\n"), {
    ok: true,
    path: "Example Sarah.json",
    fileName: "Example Sarah.json",
    targetFormat: "json"
  });
  assert.deepEqual(validator.validateReferencePath("Sub\\Example Andreja.npc"), {
    ok: true,
    path: "Sub/Example Andreja.npc",
    fileName: "Example Andreja.npc",
    targetFormat: "npc"
  });
  for (const badRef of ["", "  \n", "../escape.json", "/abs.json", "C:\\abs.json", "a.json\nb.json", "chain.ref", "readme.txt", "sub//a.json"]) {
    assert.equal(validator.validateReferencePath(badRef).ok, false, `Expected invalid reference: ${JSON.stringify(badRef)}`);
  }

  const refFileRes = validator.validatePresetFile("00005983.ref", Buffer.from("Example Sarah.json\n", "utf8"), catalog);
  assert.equal(refFileRes.ok, true);
  assert.equal(refFileRes.meta.isReference, true);
  assert.equal(refFileRes.meta.format, "ref");
  assert.equal(refFileRes.meta.referencePath, "Example Sarah.json");
  assert.equal(refFileRes.meta.presetName, "Example Sarah");
  assert.equal(validator.suggestNpcForPreset("00005983.ref", refFileRes.meta, catalog.npcs).n, "Sarah Morgan");
  assert.equal(validator.checkTargetCompatibility(refFileRes.meta, { plugin: "Starfield.esm", localFormId: "00005983", sex: "F", race: "HumanRace" }).ok, true);

  // ZIP extraction detects SFSE/Plugins/Chargen/Presets/ paths AND .ref pack entries
  assert.equal(zip.parseCharGenPresetEntryPath("SFSE/Plugins/Chargen/Presets/Example Sarah.json"), "Example Sarah.json");
  assert.equal(zip.parseCharGenPresetEntryPath("Data/SFSE/Plugins/Chargen/Presets/Pack/Example Sarah.json"), "Pack/Example Sarah.json");
  assert.equal(zip.parseIdentityPackEntryPath("SFSE/Plugins/OSF/Identity/Packs/Example_Dist/Starfield.esm/00005983.ref").ext, "ref");

  const cgZip = await zip.createZip([
    { name: "SFSE/Plugins/Chargen/Presets/Example Sarah.json", data: sarahJsonBytes }
  ]);
  const cgExtracted = await zip.extractPackArchive(cgZip);
  assert.equal(cgExtracted.presets.length, 1);
  assert.equal(cgExtracted.presets[0].charGenRefPath, "Example Sarah.json");

  const refPackZip = await zip.createZip([
    { name: "SFSE/Plugins/OSF/Identity/Packs/Example_Dist/Starfield.esm/00005983.ref", data: "Example Sarah.json\n" }
  ]);
  const refExtracted = await zip.extractPackArchive(refPackZip);
  assert.equal(refExtracted.presets.length, 1);
  assert.equal(refExtracted.presets[0].packInfo.packName, "Example_Dist");
  assert.equal(refExtracted.presets[0].packInfo.ext, "ref");

  // Distribution pack audit, README, BBCode, and FOMOD
  const distEntries = [
    {
      sourceFileName: "Example Sarah.json",
      meta: sarahJsonRes.meta,
      target: { name: "Sarah Morgan", plugin: "Starfield.esm", localFormId: "00005983", group: "companion" },
      referencePath: "Example Sarah.json"
    },
    {
      sourceFileName: "Example Andreja.json",
      meta: sarahJsonRes.meta,
      target: { name: "Andreja", plugin: "Starfield.esm", localFormId: "000059A7", group: "companion" },
      referencePath: "Example Andreja.json"
    }
  ];
  const distAudit = validator.collectPackAudit(distEntries);
  assert.deepEqual(distAudit.referencedPresets, ["Example Andreja.json", "Example Sarah.json"]);
  assert.ok(distAudit.requirements.some(r => r.key === "chargen_presets"));

  const distReadme = validator.buildPackReadme("Example_Dist", distEntries, {
    includeFomod: true,
    dependencyUrls: { chargen_presets: "https://www.nexusmods.com/starfield/mods/14100" }
  });
  assert.match(distReadme, /SFSE\\Plugins\\Chargen\\Presets\\Example Sarah\.json/);
  assert.match(distReadme, /https:\/\/www\.nexusmods\.com\/starfield\/mods\/14100/);
  assert.match(distReadme, /ref: Example Sarah\.json/);

  const distBbcode = validator.buildNexusBbcode("Example_Dist", distEntries, {
    dependencyUrls: { chargen_presets: "https://www.nexusmods.com/starfield/mods/14100" }
  });
  assert.match(distBbcode, /\[url=https:\/\/www\.nexusmods\.com\/starfield\/mods\/14100\]\[b\]Original CharGenMenu preset mod\[\/b\]\[\/url\]/);
  assert.match(distBbcode, /Example Sarah\.json/);

  const distFomod = fomod.buildFomodModuleConfigXml("Example_Dist", distEntries, {});
  assert.match(distFomod, /SFSE\\Plugins\\OSF\\Identity\\Packs\\Example_Dist\\Starfield\.esm\\00005983\.ref/);
  assert.match(distFomod, /CharGenMenu preset file: SFSE\\Plugins\\Chargen\\Presets\\Example Sarah\.json/);

  // Log Inspector handles .ref warnings and arrows
  const refLog = [
    "[08:28:12.499] [1] [W] [PackScanner] discovery issue: Example_Dist\\Starfield.esm\\00005983.ref:0: referenced_preset_missing (referenced preset 'Example Sarah.json' was not found under SFSE/Plugins/Chargen/Presets/)",
    "[08:28:12.500] [1] [W] [PackScanner] preset rejected: preset='Example_Dist\\Starfield.esm\\000059A7.ref -> Example Andreja.json' unresolved dependency field='Dependencies' value='ExampleHairMod.esm' code='plugin_not_loaded' detail='plugin not loaded'"
  ].join("\n");
  const refLogReport = logInspector.parseIdentityLog(refLog, catalog);
  assert.equal(refLogReport.issues.length, 2);
  assert.equal(refLogReport.issues[0].npcName, "Sarah Morgan");
  assert.equal(refLogReport.issues[0].code, "referenced_preset_missing");
  assert.match(refLogReport.issues[0].hint, /Chargen\/Presets/);
  assert.equal(refLogReport.issues[1].npcName, "Andreja");

  // Log Inspector handles empty armed startup, studio discovery issues, reserved pack name, and compositor warnings
  const v11Log = [
    "[08:28:12.400] [1] [I] OSF Identity v1.1.0",
    "[08:28:12.410] [1] [W] [PackScanner] discovery issue: Packs\\CharUI Studio:0: reserved_pack_name (pack folder name 'CharUI Studio' is reserved for CharUI Studio edits)",
    "[08:28:12.415] [1] [W] [PackScanner] studio discovery issue: CharUI Studio\\Starfield.esm\\00005983.npc:0: invalid_preset (empty file)",
    "[08:28:12.420] [1] [I] [PackScanner] startup scan found no active assignments; overlay runtime armed for Studio/Manager",
    "[08:28:12.430] [1] [W] [FaceTextureCompositor] publication fence pending"
  ].join("\n");
  const v11Report = logInspector.parseIdentityLog(v11Log, catalog);
  assert.equal(v11Report.version, "1.1.0");
  assert.equal(v11Report.armed, true);
  assert.equal(v11Report.noValidAssignments, true);
  assert.equal(v11Report.issues.length, 2);
  assert.equal(v11Report.issues[0].code, "reserved_pack_name");
  assert.match(v11Report.issues[0].hint, /CharUI Studio/);
  assert.equal(v11Report.issues[1].kind, "studio discovery");
  assert.equal(v11Report.issues[1].npcName, "Sarah Morgan");
  assert.equal(v11Report.runtimeWarnings.length, 1);
  console.log("PASS distribution packs (.ref validation, ZIP extraction, FOMOD/README/BBCode, Log Inspector)");
}

run().catch(err => {
  console.error(err);
  process.exitCode = 1;
});
