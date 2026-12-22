/* OSF Identity Pack Maker — Preset & Pack Validator
 * Mirrors src/Config/Preset.cpp, src/Config/JsonSchema.h, src/Config/ConfigDetail.cpp,
 * and src/Config/PackDiscovery.cpp so invalid presets are caught before launching Starfield.
 */
(function (root) {
  "use strict";

  const MAX_PRESET_BYTES = 32 * 1024 * 1024;
  const MAX_REFERENCE_BYTES = 4096;
  const BODY_MORPH_REGION_COUNT = 5;
  const MIN_SIGNED_32 = -2147483648;
  const MAX_UINT_32 = 4294967295;
  const TINT_QUANT_SCALE = 128.0;
  const TINT_QUANT_TOLERANCE = 1e-6;
  const HUMAN_RACE_REF = "starfield.esm|347d";

  const WINDOWS_RESERVED_NAMES = new Set([
    "CON", "PRN", "AUX", "NUL",
    "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7", "COM8", "COM9",
    "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9"
  ]);

  const CHARGEN_REQUIRED_KEYS = [
    "AdditionalSliders", "Dependencies", "EyeColor", "EyebrowColor",
    "FacialHairColor", "Gender", "HairColor", "HeadPartData", "HeadParts",
    "JewelryColor", "Morphs", "Name", "Pronoun", "Race", "ShapeBlendData",
    "SkinTone", "Teeth", "Version", "Weight", "unk470"
  ];
  const CHARGEN_ALLOWED_KEYS = new Set([...CHARGEN_REQUIRED_KEYS, "BodyMorphRegionValues"]);
  const CHARGEN_WEIGHT_KEYS = ["Heavy", "Muscular", "Thin"];
  const CHARGEN_HPD_KEYS = ["Color", "Group", "Intensity", "Name", "Texture", "Type", "unk04"];
  const CHARGEN_COLOR_KEYS = ["a", "b", "g", "r"];

  const CK_REQUIRED_KEYS = [
    "BodyMorphRegionValuesA", "BrowHairColor", "EyeColor", "FacialBoneRegionDataA",
    "FacialHairColor", "FacialMorphSliderDataA", "HairColor", "JewelryColor",
    "MiscHeadPartsA", "MorphWeights", "NPCFormEditorID", "PostBlendFaceCustomization",
    "RaceFormID", "Sex", "SkinTone", "TeethCustomization", "UniqueHeadPartsA"
  ];
  const CK_WEIGHT_KEYS = ["x", "y", "z"];
  const CK_MORPH_KEYS = ["Name", "Value"];
  const CK_REGION_KEYS = ["RegionID", "SlidersA"];
  const CK_SLIDER_KEYS = ["GroupName", "ID", "Value"];
  const CK_POST_BLEND_KEYS = ["LayersA"];
  const CK_LAYER_KEYS = ["Intensity", "ModulationValue", "Name", "Value"];
  const CK_VALUE_KEYS = ["Value"];
  const CK_MODULATION_REQUIRED = ["Value"];
  const CK_MODULATION_ALLOWED = new Set(["Value", "CustomColorValue"]);
  const CK_CUSTOM_COLOR_KEYS = ["Blue", "Green", "Red", "Rough"];

  function foldAscii(str) {
    let out = "";
    for (let i = 0; i < str.length; i++) {
      const code = str.charCodeAt(i);
      out += (code >= 65 && code <= 90) ? String.fromCharCode(code + 32) : str[i];
    }
    return out;
  }

  function fnv1a32Hex(text) {
    const bytes = new TextEncoder().encode(text);
    let h = 0x811c9dc5;
    for (let i = 0; i < bytes.length; i++) {
      h ^= bytes[i];
      h = Math.imul(h, 0x01000193) >>> 0;
    }
    return h.toString(16).padStart(8, "0");
  }

  function ensureTextureLookup(catalog) {
    if (!catalog || !Array.isArray(catalog.vanillaFaceTexHashes)) return false;
    if (!catalog._vanillaTexSet) {
      catalog._vanillaTexSet = new Set(catalog.vanillaFaceTexHashes);
      catalog._dlcTexMap = new Map();
      for (const [plugin, hashes] of Object.entries(catalog.dlcFaceTexHashes || {})) {
        for (const hash of hashes) catalog._dlcTexMap.set(hash, plugin);
      }
    }
    return true;
  }

  function classifySingleFaceTexture(texturePath, catalog) {
    const norm = foldAscii(String(texturePath || "")).replace(/\\/g, "/");
    if (!norm || !ensureTextureLookup(catalog)) {
      return { status: "unknown", plugin: null };
    }
    const h = fnv1a32Hex(norm);
    if (catalog._vanillaTexSet.has(h)) {
      return { status: "vanilla", plugin: "Starfield.esm" };
    }
    if (catalog._dlcTexMap.has(h)) {
      return { status: "dlc", plugin: catalog._dlcTexMap.get(h) };
    }
    return { status: "custom", plugin: null };
  }

  function classifyFaceTextures(texturePaths, catalog) {
    const unique = [];
    const seen = new Set();
    for (const raw of texturePaths || []) {
      const norm = foldAscii(String(raw || "")).replace(/\\/g, "/");
      if (!norm || seen.has(norm)) continue;
      seen.add(norm);
      unique.push({ raw, norm });
    }
    if (!ensureTextureLookup(catalog)) {
      return { vanillaCount: 0, dlcPlugins: [], customTextures: [] };
    }
    let vanillaCount = 0;
    const dlcPlugins = new Set();
    const customTextures = [];
    for (const item of unique) {
      const h = fnv1a32Hex(item.norm);
      if (catalog._vanillaTexSet.has(h)) {
        vanillaCount++;
      } else if (catalog._dlcTexMap.has(h)) {
        dlcPlugins.add(catalog._dlcTexMap.get(h));
      } else {
        customTextures.push(item.raw);
      }
    }
    return {
      vanillaCount,
      dlcPlugins: [...dlcPlugins].sort(),
      customTextures
    };
  }

  // Face sliders the base game does not define for this sex. Identity rejects the whole
  // preset if any is missing, even at value 0 (Resolver.cpp, bone_slider_not_found).
  function findExtraFaceSliders(sliderIds, sex, catalog) {
    const known = catalog && catalog.vanillaFaceSliders && catalog.vanillaFaceSliders[sex];
    if (!Array.isArray(known)) return [];
    const vanilla = new Set(known);
    return [...new Set(sliderIds || [])].filter(id => id !== 0 && !vanilla.has(id)).sort((a, b) => a - b);
  }

  function isPlainObject(v) {
    return v !== null && typeof v === "object" && !Array.isArray(v);
  }

  function isSemanticString(v, allowEmpty) {
    if (typeof v !== "string") return false;
    if (!allowEmpty && v.length === 0) return false;
    for (let i = 0; i < v.length; i++) {
      const c = v.charCodeAt(i);
      if (c < 0x20 || c === 0x7f) return false;
    }
    return true;
  }

  function isIntInRange(v, min, max) {
    return typeof v === "number" && Number.isInteger(v) && v >= min && v <= max;
  }

  function isFiniteInRange(v, min, max) {
    return typeof v === "number" && Number.isFinite(v) && v >= min && v <= max;
  }

  function checkExactKeys(obj, requiredKeys, allowedSet, context, issues) {
    if (!isPlainObject(obj)) {
      issues.push({ code: "invalid_type", message: `${context} must be a JSON object.` });
      return false;
    }
    const keys = Object.keys(obj);
    const allowed = allowedSet || new Set(requiredKeys);
    for (const k of requiredKeys) {
      if (!Object.prototype.hasOwnProperty.call(obj, k)) {
        issues.push({ code: "missing_key", message: `${context} is missing required field "${k}".` });
        return false;
      }
    }
    for (const k of keys) {
      if (!allowed.has(k)) {
        issues.push({ code: "unknown_key", message: `${context} contains unsupported field "${k}".` });
        return false;
      }
    }
    return true;
  }

  function isPluginName(name) {
    if (typeof name !== "string" || name.length <= 4 || name.length > 260) return false;
    if (/[<>:"/\\|?*]/.test(name)) return false;
    if (!isSemanticString(name, false)) return false;
    if (name === "." || name === ".." || name.startsWith(".") || name.endsWith(".")) return false;
    const stem = name.split(".")[0].toUpperCase();
    if (WINDOWS_RESERVED_NAMES.has(stem)) return false;
    const folded = foldAscii(name);
    return folded.endsWith(".esm") || folded.endsWith(".esp") || folded.endsWith(".esl");
  }

  function parseLocalFormId(text) {
    if (typeof text !== "string" || text.length === 0 || text.length > 8) return null;
    if (!/^[0-9A-Fa-f]{1,8}$/.test(text)) return null;
    const val = parseInt(text, 16);
    if (!Number.isFinite(val) || val > 0x00ffffff) return null;
    return val;
  }

  function formatLocalFormId(num) {
    return (num >>> 0).toString(16).toUpperCase().padStart(8, "0");
  }

  function parseDecimalUint32(text) {
    if (typeof text !== "string" || !/^[0-9]+$/.test(text)) return null;
    const val = Number(text);
    if (!Number.isInteger(val) || val < 0 || val > MAX_UINT_32) return null;
    return val;
  }

  function parseFormReference(text, context, issues) {
    if (typeof text !== "string") {
      issues.push({ code: "invalid_form_reference", message: `${context} must be a Plugin.esm|LocalFormID string.` });
      return null;
    }
    const sep = text.indexOf("|");
    if (sep <= 0 || sep === text.length - 1 || text.indexOf("|", sep + 1) !== -1) {
      issues.push({ code: "invalid_form_reference", message: `${context} must use Plugin.esm|LocalFormID format.` });
      return null;
    }
    const plugin = text.slice(0, sep);
    const localText = text.slice(sep + 1);
    const localFormId = parseLocalFormId(localText);
    if (!isPluginName(plugin) || localFormId === null) {
      issues.push({ code: "invalid_form_reference", message: `${context} ("${text}") has an invalid plugin name or local FormID.` });
      return null;
    }
    return { plugin, localFormId };
  }

  function decodePresetBytes(bytes) {
    if (!(bytes instanceof Uint8Array)) {
      bytes = new Uint8Array(bytes);
    }
    if (bytes.byteLength === 0 || bytes.byteLength > MAX_PRESET_BYTES) {
      return { error: { code: "invalid_size", message: "Preset is empty or exceeds the 32 MiB OSF Identity safety limit." } };
    }
    if (bytes.byteLength >= 3 && bytes[0] === 0xef && bytes[1] === 0xbb && bytes[2] === 0xbf) {
      return { error: { code: "utf8_bom", message: "Preset starts with a UTF-8 BOM. Re-save as plain UTF-8 without BOM so OSF Identity can parse it." } };
    }
    let text;
    try {
      text = new TextDecoder("utf-8", { fatal: true }).decode(bytes);
    } catch (_e) {
      return { error: { code: "invalid_utf8", message: "Preset file is not valid UTF-8 text." } };
    }
    let doc;
    try {
      doc = JSON.parse(text);
    } catch (e) {
      return { error: { code: "invalid_json", message: `Invalid JSON syntax: ${e.message}` } };
    }
    return { doc, byteLength: bytes.byteLength };
  }

  function validateCharGenJson(doc, issues) {
    if (!isPlainObject(doc)) {
      issues.push({ code: "invalid_json", message: "Preset root must be a JSON object." });
      return null;
    }

    // Friendly early hint for common mistakes before strict schema keys
    if (Object.prototype.hasOwnProperty.call(doc, "Version") && doc.Version !== 2) {
      issues.push({
        code: "unsupported_version",
        message: `CharGenMenu preset Version is ${JSON.stringify(doc.Version)}, but OSF Identity requires CharGenMenu Version 2.`
      });
      return null;
    }
    if (Object.prototype.hasOwnProperty.call(doc, "RaceFormID") && !Object.prototype.hasOwnProperty.call(doc, "Version")) {
      issues.push({
        code: "wrong_extension",
        message: "This file uses Creation Kit .npc fields, not CharGenMenu .json fields. Rename it to .npc before packing."
      });
      return null;
    }

    if (!checkExactKeys(doc, CHARGEN_REQUIRED_KEYS, CHARGEN_ALLOWED_KEYS, "CharGenMenu preset", issues)) {
      return null;
    }

    const strFields = ["Name", "EyeColor", "EyebrowColor", "FacialHairColor", "HairColor", "JewelryColor", "Teeth", "unk470"];
    for (const f of strFields) {
      if (!isSemanticString(doc[f], true)) {
        issues.push({ code: "invalid_string", message: `${f} must be a valid string without control characters.` });
        return null;
      }
    }
    if (!isIntInRange(doc.Pronoun, 0, 255)) {
      issues.push({ code: "invalid_integer", message: "Pronoun must be an integer between 0 and 255." });
      return null;
    }
    if (!isIntInRange(doc.SkinTone, 0, 255)) {
      issues.push({ code: "invalid_integer", message: "SkinTone must be an integer between 0 and 255." });
      return null;
    }
    if (doc.Gender !== "Female" && doc.Gender !== "Male") {
      issues.push({ code: "unsupported_value", message: 'Gender must be exactly "Male" or "Female".' });
      return null;
    }

    if (!Array.isArray(doc.Dependencies) || doc.Dependencies.length === 0) {
      issues.push({ code: "missing_dependency", message: "Dependencies must list every plugin referenced by Race and HeadParts." });
      return null;
    }
    const depSet = new Set();
    for (const plugin of doc.Dependencies) {
      if (!isPluginName(plugin)) {
        issues.push({ code: "invalid_plugin_name", message: `Dependencies contains invalid plugin filename "${plugin}".` });
        return null;
      }
      const key = foldAscii(plugin);
      if (depSet.has(key)) {
        issues.push({ code: "duplicate_dependency", message: `Dependencies lists "${plugin}" more than once.` });
        return null;
      }
      depSet.add(key);
    }

    const race = parseFormReference(doc.Race, "Race", issues);
    if (!race) return null;
    if (!depSet.has(foldAscii(race.plugin))) {
      issues.push({ code: "missing_dependency", message: `Race plugin "${race.plugin}" is missing from Dependencies.` });
      return null;
    }

    if (!Array.isArray(doc.HeadParts)) {
      issues.push({ code: "invalid_type", message: "HeadParts must be an array." });
      return null;
    }
    const headPartKeys = new Set();
    for (let i = 0; i < doc.HeadParts.length; i++) {
      const ref = parseFormReference(doc.HeadParts[i], `HeadParts[${i}]`, issues);
      if (!ref) return null;
      if (!depSet.has(foldAscii(ref.plugin))) {
        issues.push({ code: "missing_dependency", message: `HeadParts[${i}] plugin "${ref.plugin}" is missing from Dependencies.` });
        return null;
      }
      const key = `${foldAscii(ref.plugin)}:${ref.localFormId}`;
      if (headPartKeys.has(key)) {
        issues.push({ code: "duplicate_headpart", message: `HeadParts contains duplicate form "${doc.HeadParts[i]}".` });
        return null;
      }
      headPartKeys.add(key);
    }

    let hasBodyMorphs = false;
    if (Object.prototype.hasOwnProperty.call(doc, "BodyMorphRegionValues") && doc.BodyMorphRegionValues !== null) {
      if (!Array.isArray(doc.BodyMorphRegionValues)) {
        issues.push({ code: "invalid_type", message: "BodyMorphRegionValues must be an array of 0 or 5 numbers." });
        return null;
      }
      if (doc.BodyMorphRegionValues.length !== 0 && doc.BodyMorphRegionValues.length !== BODY_MORPH_REGION_COUNT) {
        issues.push({ code: "count_out_of_range", message: "BodyMorphRegionValues must be empty or contain exactly 5 values." });
        return null;
      }
      for (const val of doc.BodyMorphRegionValues) {
        if (!isFiniteInRange(val, -1.0, 1.0)) {
          issues.push({ code: "number_out_of_range", message: "BodyMorphRegionValues entries must be between -1 and 1." });
          return null;
        }
      }
      hasBodyMorphs = doc.BodyMorphRegionValues.length === BODY_MORPH_REGION_COUNT;
    }

    if (!checkExactKeys(doc.Weight, CHARGEN_WEIGHT_KEYS, null, "Weight", issues)) return null;
    for (const k of CHARGEN_WEIGHT_KEYS) {
      if (!isFiniteInRange(doc.Weight[k], 0.0, 1.0)) {
        issues.push({ code: "number_out_of_range", message: `Weight.${k} must be between 0 and 1.` });
        return null;
      }
    }

    if (!isPlainObject(doc.ShapeBlendData)) {
      issues.push({ code: "invalid_type", message: "ShapeBlendData must be an object." });
      return null;
    }
    for (const [k, v] of Object.entries(doc.ShapeBlendData)) {
      if (!isSemanticString(k, false) || !isFiniteInRange(v, 0.0, 1.0)) {
        issues.push({ code: "number_out_of_range", message: `ShapeBlendData["${k}"] must be a valid name and value in [0, 1].` });
        return null;
      }
    }

    if (!isPlainObject(doc.Morphs)) {
      issues.push({ code: "invalid_type", message: "Morphs must be an object." });
      return null;
    }
    const regionIds = new Set();
    for (const [regionKey, sliders] of Object.entries(doc.Morphs)) {
      const id = parseDecimalUint32(regionKey);
      if (id === null) {
        issues.push({ code: "invalid_integer", message: `Morphs region key "${regionKey}" must be an unsigned 32-bit decimal integer.` });
        return null;
      }
      if (regionIds.has(id)) {
        issues.push({ code: "duplicate_numeric_id", message: `Morphs contains more than one spelling of region ID ${id}.` });
        return null;
      }
      regionIds.add(id);
      if (!isPlainObject(sliders)) {
        issues.push({ code: "invalid_type", message: `Morphs["${regionKey}"] must be an object.` });
        return null;
      }
      for (const [group, val] of Object.entries(sliders)) {
        if (!isSemanticString(group, false) || !isFiniteInRange(val, -1.0, 1.0)) {
          issues.push({ code: "number_out_of_range", message: `Morphs["${regionKey}"]["${group}"] must be in [-1, 1].` });
          return null;
        }
      }
    }

    if (!isPlainObject(doc.AdditionalSliders)) {
      issues.push({ code: "invalid_type", message: "AdditionalSliders must be an object." });
      return null;
    }
    const sliderIds = new Set();
    for (const [idKey, val] of Object.entries(doc.AdditionalSliders)) {
      const id = parseDecimalUint32(idKey);
      if (id === null || id === 0) {
        issues.push({ code: "invalid_integer", message: `AdditionalSliders key "${idKey}" must be a non-zero unsigned 32-bit decimal integer.` });
        return null;
      }
      if (sliderIds.has(id)) {
        issues.push({ code: "duplicate_numeric_id", message: `AdditionalSliders contains more than one spelling of slider ID ${id}.` });
        return null;
      }
      sliderIds.add(id);
      if (!isFiniteInRange(val, -1.0, 1.0)) {
        issues.push({ code: "number_out_of_range", message: `AdditionalSliders["${idKey}"] must be in [-1, 1].` });
        return null;
      }
    }

    if (!Array.isArray(doc.HeadPartData)) {
      issues.push({ code: "invalid_type", message: "HeadPartData must be an array." });
      return null;
    }
    for (let i = 0; i < doc.HeadPartData.length; i++) {
      const item = doc.HeadPartData[i];
      if (!checkExactKeys(item, CHARGEN_HPD_KEYS, null, `HeadPartData[${i}]`, issues)) return null;
      if (!isSemanticString(item.Group, false) || !isSemanticString(item.Name, false) || !isSemanticString(item.Texture, false)) {
        issues.push({ code: "invalid_string", message: `HeadPartData[${i}] has an empty or invalid Group, Name, or Texture.` });
        return null;
      }
      if (!isIntInRange(item.Type, 1, 2)) {
        issues.push({ code: "unsupported_value", message: `HeadPartData[${i}].Type must be 1 (simple) or 2 (complex).` });
        return null;
      }
      if (!isFiniteInRange(item.Intensity, 0.0, 1.0)) {
        issues.push({ code: "number_out_of_range", message: `HeadPartData[${i}].Intensity must be between 0 and 1.` });
        return null;
      }
      const scaled = item.Intensity * TINT_QUANT_SCALE;
      if (Math.abs(scaled - Math.round(scaled)) > TINT_QUANT_TOLERANCE) {
        issues.push({ code: "invalid_char_gen_tint_intensity", message: `HeadPartData[${i}].Intensity must be a 1/128-quantized value from 0 to 1.` });
        return null;
      }
      const normTex = foldAscii(item.Texture).replace(/\\/g, "/");
      if (!normTex.startsWith("textures/") || !normTex.endsWith(".dds") ||
          /[:*?"<>|]/.test(normTex) || normTex.includes("/../") || normTex.includes("/./") || normTex.includes("//")) {
        issues.push({ code: "invalid_texture_path", message: `HeadPartData[${i}].Texture ("${item.Texture}") must be a relative textures/...dds path.` });
        return null;
      }
      if (!checkExactKeys(item.Color, CHARGEN_COLOR_KEYS, null, `HeadPartData[${i}].Color`, issues)) return null;
      for (const ch of CHARGEN_COLOR_KEYS) {
        if (!isIntInRange(item.Color[ch], 0, 255)) {
          issues.push({ code: "invalid_integer", message: `HeadPartData[${i}].Color.${ch} must be an integer in 0..255.` });
          return null;
        }
      }
      if (!isIntInRange(item.unk04, 0, MAX_UINT_32)) {
        issues.push({ code: "invalid_integer", message: `HeadPartData[${i}].unk04 must be an unsigned 32-bit integer.` });
        return null;
      }
    }

    const raceCanon = `${foldAscii(race.plugin)}|${race.localFormId.toString(16)}`;
    const thirdPartyDeps = doc.Dependencies.filter(p => foldAscii(p) !== "starfield.esm");
    const faceTextures = doc.HeadPartData.map(h => h.Texture);
    const faceSliderIds = Object.keys(doc.AdditionalSliders).map(parseDecimalUint32);

    return {
      format: "json",
      formatLabel: "CharGenMenu v2 (.json)",
      presetName: doc.Name.trim(),
      sex: doc.Gender === "Female" ? "F" : "M",
      sexLabel: doc.Gender,
      raceRef: `${race.plugin}|${race.localFormId.toString(16).toUpperCase()}`,
      isHumanRace: raceCanon === HUMAN_RACE_REF,
      dependencies: [...doc.Dependencies],
      thirdPartyDeps,
      faceTextures,
      textureDlcPlugins: [],
      customTextures: [],
      faceSliderIds,
      extraFaceSliders: [],
      headPartCount: doc.HeadParts.length,
      tintLayerCount: doc.HeadPartData.length,
      hasBodyMorphs,
      warnings: []
    };
  }

  function validateCkNpc(doc, issues) {
    if (!isPlainObject(doc)) {
      issues.push({ code: "invalid_json", message: "Preset root must be a JSON object." });
      return null;
    }
    if (Object.prototype.hasOwnProperty.call(doc, "Version") && !Object.prototype.hasOwnProperty.call(doc, "RaceFormID")) {
      issues.push({
        code: "wrong_extension",
        message: "This file uses CharGenMenu .json fields, not Creation Kit .npc fields. Rename it to .json before packing."
      });
      return null;
    }
    if (!checkExactKeys(doc, CK_REQUIRED_KEYS, null, "CK .npc preset", issues)) {
      return null;
    }

    const strFields = [
      "BrowHairColor", "EyeColor", "FacialHairColor", "HairColor",
      "JewelryColor", "NPCFormEditorID", "TeethCustomization"
    ];
    for (const f of strFields) {
      if (!isSemanticString(doc[f], true)) {
        issues.push({ code: "invalid_string", message: `${f} must be a valid string without control characters.` });
        return null;
      }
    }
    if (!isSemanticString(doc.RaceFormID, false)) {
      issues.push({ code: "invalid_string", message: "RaceFormID must be a non-empty string." });
      return null;
    }
    const isCharGenMenuNpc = doc.NPCFormEditorID.length === 0;
    if (!isIntInRange(doc.SkinTone, 0, isCharGenMenuNpc ? MAX_UINT_32 : 255)) {
      issues.push({ code: "invalid_integer", message: "SkinTone is outside the accepted integer range." });
      return null;
    }
    if (doc.Sex !== "Female" && doc.Sex !== "Male") {
      issues.push({ code: "unsupported_value", message: 'Sex must be exactly "Male" or "Female".' });
      return null;
    }

    if (!Array.isArray(doc.BodyMorphRegionValuesA)) {
      issues.push({ code: "invalid_type", message: "BodyMorphRegionValuesA must be an array." });
      return null;
    }
    if (doc.BodyMorphRegionValuesA.length !== 0 && doc.BodyMorphRegionValuesA.length !== BODY_MORPH_REGION_COUNT) {
      issues.push({ code: "count_out_of_range", message: "BodyMorphRegionValuesA must be empty or contain exactly 5 values." });
      return null;
    }
    for (const v of doc.BodyMorphRegionValuesA) {
      if (!isFiniteInRange(v, -1.0, 1.0)) {
        issues.push({ code: "number_out_of_range", message: "BodyMorphRegionValuesA entries must be between -1 and 1." });
        return null;
      }
    }

    if (!checkExactKeys(doc.MorphWeights, CK_WEIGHT_KEYS, null, "MorphWeights", issues)) return null;
    for (const k of CK_WEIGHT_KEYS) {
      if (!isFiniteInRange(doc.MorphWeights[k], 0.0, 1.0)) {
        issues.push({ code: "number_out_of_range", message: `MorphWeights.${k} must be between 0 and 1.` });
        return null;
      }
    }

    for (const arrField of ["MiscHeadPartsA", "UniqueHeadPartsA"]) {
      if (!Array.isArray(doc[arrField])) {
        issues.push({ code: "invalid_type", message: `${arrField} must be an array.` });
        return null;
      }
      for (const s of doc[arrField]) {
        if (!isSemanticString(s, true)) {
          issues.push({ code: "invalid_string", message: `${arrField} contains an invalid string.` });
          return null;
        }
      }
    }

    if (!Array.isArray(doc.FacialMorphSliderDataA)) {
      issues.push({ code: "invalid_type", message: "FacialMorphSliderDataA must be an array." });
      return null;
    }
    for (let i = 0; i < doc.FacialMorphSliderDataA.length; i++) {
      const m = doc.FacialMorphSliderDataA[i];
      if (!checkExactKeys(m, CK_MORPH_KEYS, null, `FacialMorphSliderDataA[${i}]`, issues)) return null;
      if (!isSemanticString(m.Name, false) || !isFiniteInRange(m.Value, 0.0, 1.0)) {
        issues.push({ code: "number_out_of_range", message: `FacialMorphSliderDataA[${i}] has invalid Name or Value.` });
        return null;
      }
    }

    if (!Array.isArray(doc.FacialBoneRegionDataA)) {
      issues.push({ code: "invalid_type", message: "FacialBoneRegionDataA must be an array." });
      return null;
    }
    for (let i = 0; i < doc.FacialBoneRegionDataA.length; i++) {
      const r = doc.FacialBoneRegionDataA[i];
      if (!checkExactKeys(r, CK_REGION_KEYS, null, `FacialBoneRegionDataA[${i}]`, issues)) return null;
      if (!isIntInRange(r.RegionID, MIN_SIGNED_32, MAX_UINT_32)) {
        issues.push({ code: "invalid_integer", message: `FacialBoneRegionDataA[${i}].RegionID must fit a serialized 32-bit ID.` });
        return null;
      }
      if (!Array.isArray(r.SlidersA)) {
        issues.push({ code: "invalid_type", message: `FacialBoneRegionDataA[${i}].SlidersA must be an array.` });
        return null;
      }
      for (let j = 0; j < r.SlidersA.length; j++) {
        const s = r.SlidersA[j];
        if (!checkExactKeys(s, CK_SLIDER_KEYS, null, `FacialBoneRegionDataA[${i}].SlidersA[${j}]`, issues)) return null;
        if (!isSemanticString(s.GroupName, true) || !isIntInRange(s.ID, MIN_SIGNED_32, MAX_UINT_32) || !isFiniteInRange(s.Value, -1.0, 1.0)) {
          issues.push({ code: "number_out_of_range", message: `FacialBoneRegionDataA[${i}].SlidersA[${j}] has an invalid value.` });
          return null;
        }
        if (s.ID === 0 && !s.GroupName) {
          issues.push({ code: "missing_slider_group", message: `FacialBoneRegionDataA[${i}].SlidersA[${j}] needs a GroupName when ID is 0.` });
          return null;
        }
      }
    }

    if (!checkExactKeys(doc.PostBlendFaceCustomization, CK_POST_BLEND_KEYS, null, "PostBlendFaceCustomization", issues)) return null;
    if (!Array.isArray(doc.PostBlendFaceCustomization.LayersA)) {
      issues.push({ code: "invalid_type", message: "PostBlendFaceCustomization.LayersA must be an array." });
      return null;
    }
    for (let i = 0; i < doc.PostBlendFaceCustomization.LayersA.length; i++) {
      const layer = doc.PostBlendFaceCustomization.LayersA[i];
      if (!checkExactKeys(layer, CK_LAYER_KEYS, null, `LayersA[${i}]`, issues)) return null;
      if (!isSemanticString(layer.Name, false) || !isFiniteInRange(layer.Intensity, 0.0, 1.0)) {
        issues.push({ code: "number_out_of_range", message: `LayersA[${i}] has invalid Name or Intensity.` });
        return null;
      }
      if (!checkExactKeys(layer.Value, CK_VALUE_KEYS, null, `LayersA[${i}].Value`, issues) || !isSemanticString(layer.Value.Value, true)) {
        issues.push({ code: "invalid_string", message: `LayersA[${i}].Value.Value must be a valid string.` });
        return null;
      }
      if (!checkExactKeys(layer.ModulationValue, CK_MODULATION_REQUIRED, CK_MODULATION_ALLOWED, `LayersA[${i}].ModulationValue`, issues) ||
          !isSemanticString(layer.ModulationValue.Value, true)) {
        issues.push({ code: "invalid_string", message: `LayersA[${i}].ModulationValue.Value must be a valid string.` });
        return null;
      }
      if (layer.ModulationValue.CustomColorValue !== undefined && layer.ModulationValue.CustomColorValue !== null) {
        const cc = layer.ModulationValue.CustomColorValue;
        if (!checkExactKeys(cc, CK_CUSTOM_COLOR_KEYS, null, `LayersA[${i}].ModulationValue.CustomColorValue`, issues)) return null;
        for (const ch of CK_CUSTOM_COLOR_KEYS) {
          if (!isIntInRange(cc[ch], 0, 255)) {
            issues.push({ code: "invalid_integer", message: `LayersA[${i}].CustomColorValue.${ch} must be an integer in 0..255.` });
            return null;
          }
        }
      }
      if (isCharGenMenuNpc) {
        const scaled = layer.Intensity * TINT_QUANT_SCALE;
        if (Math.abs(scaled - Math.round(scaled)) > TINT_QUANT_TOLERANCE) {
          issues.push({ code: "invalid_char_gen_tint_intensity", message: `LayersA[${i}].Intensity must be a 1/128-quantized value for CharGenMenu .npc exports.` });
          return null;
        }
      }
    }

    const headPartCount = doc.UniqueHeadPartsA.filter(Boolean).length + doc.MiscHeadPartsA.filter(Boolean).length;
    return {
      format: "npc",
      formatLabel: isCharGenMenuNpc ? "CharGenMenu (.npc)" : "Creation Kit (.npc)",
      presetName: doc.NPCFormEditorID.trim(),
      sex: doc.Sex === "Female" ? "F" : "M",
      sexLabel: doc.Sex,
      raceRef: doc.RaceFormID,
      isHumanRace: foldAscii(doc.RaceFormID) === "humanrace",
      dependencies: [],
      thirdPartyDeps: [],
      faceTextures: [],
      textureDlcPlugins: [],
      customTextures: [],
      // The producer writes 32-bit IDs as signed integers.
      faceSliderIds: doc.FacialBoneRegionDataA.flatMap(r => r.SlidersA.map(s => s.ID >>> 0)),
      extraFaceSliders: [],
      headPartCount,
      tintLayerCount: doc.PostBlendFaceCustomization.LayersA.length,
      hasBodyMorphs: doc.BodyMorphRegionValuesA.length === BODY_MORPH_REGION_COUNT,
      warnings: []
    };
  }

  function validateReferencePath(raw) {
    let text = String(raw == null ? "" : raw);
    if (text.charCodeAt(0) === 0xfeff) {
      text = text.slice(1);
    }
    text = text.replace(/^[ \t\r\n]+|[ \t\r\n]+$/g, "");
    if (!text) {
      return { ok: false, error: "Preset reference path cannot be empty." };
    }
    if (text.startsWith("/") || text.startsWith("\\")) {
      return { ok: false, error: "Preset reference must be a relative path under SFSE/Plugins/Chargen/Presets/." };
    }
    for (let i = 0; i < text.length; i++) {
      const code = text.charCodeAt(i);
      if (code < 0x20 || code === 0x7f) {
        return { ok: false, error: "Preset reference must be a single line without control characters." };
      }
      const ch = text[i];
      if (ch === ":" || ch === "<" || ch === ">" || ch === '"' || ch === "|" || ch === "?" || ch === "*") {
        return { ok: false, error: "Preset reference contains an invalid path character." };
      }
    }
    const rawSegs = text.split(/[\\/]/);
    for (const seg of rawSegs) {
      if (!seg) {
        return { ok: false, error: "Preset reference contains an empty path segment." };
      }
      if (seg === "." || seg === "..") {
        return { ok: false, error: "Preset reference cannot contain '.' or '..' segments." };
      }
      if (seg.endsWith(" ") || seg.endsWith(".")) {
        return { ok: false, error: "Preset reference path segment cannot end with a space or dot." };
      }
    }
    const lastSeg = rawSegs[rawSegs.length - 1];
    const extMatch = lastSeg.toLowerCase().match(/\.(json|npc)$/);
    if (!extMatch) {
      return { ok: false, error: "Referenced preset path must end with .json or .npc (chaining .ref is not allowed)." };
    }
    return {
      ok: true,
      path: rawSegs.join("/"),
      fileName: lastSeg,
      targetFormat: extMatch[1]
    };
  }

  function parseReferenceFileBytes(bytes) {
    const arr = bytes instanceof Uint8Array ? bytes : new Uint8Array(bytes || []);
    if (arr.byteLength === 0) {
      return { ok: false, error: { code: "invalid_reference", message: "Reference file is empty." } };
    }
    if (arr.byteLength > MAX_REFERENCE_BYTES) {
      return { ok: false, error: { code: "invalid_reference", message: "Reference file exceeds the 4 KiB safety limit." } };
    }
    let text;
    try {
      text = new TextDecoder("utf-8", { fatal: true }).decode(arr);
    } catch (_e) {
      return { ok: false, error: { code: "invalid_reference", message: "Reference file is not valid UTF-8 text." } };
    }
    const parsed = validateReferencePath(text);
    if (!parsed.ok) {
      return { ok: false, error: { code: "invalid_reference", message: parsed.error } };
    }
    return { ok: true, ref: parsed };
  }

  function validatePresetFile(fileName, bytes, catalog) {
    const extMatch = String(fileName || "").toLowerCase().match(/\.([a-z0-9]+)$/);
    const ext = extMatch ? extMatch[1] : "";
    if (ext === "ref") {
      const refRes = parseReferenceFileBytes(bytes);
      if (!refRes.ok) {
        return { ok: false, issues: [refRes.error], meta: null };
      }
      const ref = refRes.ref;
      return {
        ok: true,
        issues: [],
        meta: {
          format: "ref",
          formatLabel: `CharGen Reference (.ref → .${ref.targetFormat})`,
          isReference: true,
          referencePath: ref.path,
          referencedFormat: ref.targetFormat,
          presetName: ref.fileName.replace(/\.(json|npc)$/i, ""),
          sex: null,
          sexLabel: null,
          raceRef: "",
          isHumanRace: true,
          dependencies: [],
          thirdPartyDeps: [],
          faceTextures: [],
          textureDlcPlugins: [],
          customTextures: [],
          faceSliderIds: [],
          extraFaceSliders: [],
          headPartCount: 0,
          tintLayerCount: 0,
          hasBodyMorphs: true,
          warnings: []
        }
      };
    }
    if (ext !== "json" && ext !== "npc") {
      return {
        ok: false,
        issues: [{ code: "invalid_extension", message: "Unsupported file type. Drop a CharGenMenu .json, Creation Kit .npc, .ref pointer, or preset .zip archive." }],
        meta: null
      };
    }

    const decoded = decodePresetBytes(bytes);
    if (decoded.error) {
      return { ok: false, issues: [decoded.error], meta: null };
    }

    const issues = [];
    const meta = ext === "json"
      ? validateCharGenJson(decoded.doc, issues)
      : validateCkNpc(decoded.doc, issues);

    if (!meta || issues.length > 0) {
      return { ok: false, issues, meta: null };
    }

    if (meta.faceTextures && meta.faceTextures.length > 0 && catalog) {
      const classified = classifyFaceTextures(meta.faceTextures, catalog);
      meta.textureDlcPlugins = classified.dlcPlugins;
      meta.customTextures = classified.customTextures;
    }

    if (meta.isHumanRace) {
      meta.extraFaceSliders = findExtraFaceSliders(meta.faceSliderIds, meta.sex, catalog);
    }

    if (!meta.hasBodyMorphs) {
      meta.warnings.push("No body morph regions included — target NPC body sliders will reset to neutral.");
    }
    if (!meta.isHumanRace) {
      meta.warnings.push(`Uses custom/non-Human race (${meta.raceRef}). Target NPC must use the exact same race.`);
    }

    return { ok: true, issues: [], meta };
  }

  function checkPackNameHygiene(packName, entries) {
    const hints = [];
    if (!packName) return hints;
    const stripped = packName.replace(/^(00_|zzz_)/i, "");
    const lower = stripped.toLowerCase();
    const genericNames = new Set([
      "pack", "mypack", "my_pack", "my_identity_pack", "identity_pack", "npc_pack",
      "overhaul", "companions", "companion_pack", "sarah", "sarah_morgan",
      "andreja", "sam", "sam_coe", "barrett", "preset", "presets", "test"
    ]);
    if (/^[0-9a-f]{4,8}$/i.test(stripped)) {
      hints.push("Pack folder looks like a raw FormID. Give it a memorable author-prefixed name (e.g. AuthorName_Sarah_Look).");
    } else if (genericNames.has(lower) || stripped.length < 5) {
      hints.push("Publishing on Nexus? Add your handle or mod prefix (e.g. YourHandle_" + (stripped || "Pack") + ") so it won't collide with other authors' packs.");
    }
    if (/^00_/i.test(packName) && entries && entries.length > 0) {
      hints.push("High-priority 00_ prefix is great for personal overrides, but Nexus packs should usually use Normal priority so players can override them easily.");
    }
    return hints;
  }

  function sanitizePackName(raw) {
    let s = String(raw || "").trim();
    s = s.replace(/[<>:"/\\|?*\x00-\x1f\x7f]+/g, "_");
    s = s.replace(/\s+/g, "_");
    s = s.replace(/_{2,}/g, "_");
    s = s.replace(/^[._]+|[._]+$/g, "");
    if (!s) s = "My_Identity_Pack";
    if (s.length > 80) s = s.slice(0, 80).replace(/[._]+$/g, "") || "My_Identity_Pack";
    const stem = s.split(".")[0].toUpperCase();
    if (WINDOWS_RESERVED_NAMES.has(stem)) {
      s = `${s}_Pack`;
    }
    return s;
  }

  function validatePackName(name) {
    if (typeof name !== "string" || !name.trim()) {
      return { ok: false, error: "Pack name cannot be empty." };
    }
    if (name !== name.trim()) {
      return { ok: false, error: "Pack name cannot start or end with spaces." };
    }
    if (name.startsWith(".") || name.endsWith(".")) {
      return { ok: false, error: "Pack name cannot start or end with a dot." };
    }
    if (/[<>:"/\\|?*\x00-\x1f\x7f]/.test(name)) {
      return { ok: false, error: 'Pack name cannot contain path characters (< > : " / \\ | ? *).' };
    }
    if (name.length > 100) {
      return { ok: false, error: "Pack name must be 100 characters or fewer." };
    }
    const stem = name.split(".")[0].toUpperCase();
    if (WINDOWS_RESERVED_NAMES.has(stem)) {
      return { ok: false, error: `"${name}" is a reserved Windows folder name.` };
    }
    return { ok: true, error: null };
  }

  function checkTargetCompatibility(presetMeta, npcTarget) {
    const errors = [];
    const warnings = [];
    if (!presetMeta || !npcTarget) return { ok: false, errors, warnings };

    if (!isPluginName(npcTarget.plugin)) {
      errors.push(`Invalid owning plugin name "${npcTarget.plugin}" (must end in .esm, .esp, or .esl).`);
    }
    const parsedId = parseLocalFormId(npcTarget.localFormId);
    if (parsedId === null) {
      errors.push(`Invalid plugin-local FormID "${npcTarget.localFormId}" (must be 1–8 hex digits up to 00FFFFFF).`);
    }
    if (npcTarget.sex && presetMeta.sex && npcTarget.sex !== presetMeta.sex) {
      const targetSexLabel = npcTarget.sex === "F" ? "Female" : "Male";
      errors.push(`Sex mismatch: preset is ${presetMeta.sexLabel}, but ${npcTarget.name || "this NPC"} is ${targetSexLabel}. OSF Identity skips sex mismatches.`);
    }
    if (npcTarget.race && npcTarget.race === "HumanRace" && !presetMeta.isHumanRace) {
      errors.push(`Race mismatch: preset race is ${presetMeta.raceRef}, but ${npcTarget.name || "this NPC"} uses HumanRace. OSF Identity skips race mismatches.`);
    }
    if (npcTarget.race && npcTarget.race !== "HumanRace" && presetMeta.isHumanRace && !presetMeta.isReference) {
      warnings.push(`${npcTarget.name || "This NPC"} uses race ${npcTarget.race}, while the preset targets HumanRace. Make sure their races match.`);
    }
    return { ok: errors.length === 0, errors, warnings };
  }

  function sanitizeDependencyUrl(raw) {
    const text = String(raw || "").trim();
    if (!text) return "";
    // Require explicit http(s) scheme without whitespace, quotes, angle brackets, or BBCode brackets
    if (!/^https?:\/\/[^\s\[\]"'<>]+$/i.test(text)) return "";
    for (let i = 0; i < text.length; i++) {
      const c = text.charCodeAt(i);
      if (c < 0x21 || c === 0x7f) return "";
    }
    return text;
  }

  function formatNpcLabelForAudit(item) {
    if (item && item.target) {
      if (item.target.name && String(item.target.name).trim()) {
        return String(item.target.name).trim();
      }
      const fid = parseLocalFormId(item.target.localFormId);
      const hex = fid !== null ? formatLocalFormId(fid) : String(item.target.localFormId || "");
      return `${item.target.plugin}:${hex}`;
    }
    return String((item && item.sourceFileName) || "Unassigned preset");
  }

  function formatNpcAttribution(npcs, totalEntries) {
    const list = Array.isArray(npcs) ? npcs : [];
    const total = Number(totalEntries) || 0;
    if (list.length === 0) return "";
    if (total > 1 && list.length === total) {
      return `all ${total} NPCs`;
    }
    if (list.length === 1) {
      return total > 1 ? `only ${list[0]}` : list[0];
    }
    if (list.length <= 3) {
      return list.join(", ");
    }
    return `${list.slice(0, 3).join(", ")} +${list.length - 3} more`;
  }

  function collectPackAudit(entries) {
    const list = entries || [];
    const targetPlugins = new Set();
    const assetPlugins = new Set();
    const textureDlcPlugins = new Set();
    const customTextures = new Set();
    const extraFaceSliders = new Set();
    const referencedPresets = new Set();

    const targetPluginNpcs = new Map();
    const assetPluginNpcs = new Map();
    const textureDlcNpcs = new Map();
    const customTexNpcs = new Set();
    const extraSliderNpcs = new Set();
    const missingBodyNpcs = new Set();
    const referencedPresetNpcs = new Set();

    let extraSliderPresetCount = 0;
    let missingBodyCount = 0;
    let npcFormatCount = 0;

    const addMapNpc = (map, key, npcName) => {
      if (!map.has(key)) map.set(key, new Set());
      map.get(key).add(npcName);
    };

    for (const item of list) {
      const npcName = formatNpcLabelForAudit(item);
      if (item.target && foldAscii(item.target.plugin) !== "starfield.esm") {
        targetPlugins.add(item.target.plugin);
        addMapNpc(targetPluginNpcs, item.target.plugin, npcName);
      }
      const refPath = String(item.referencePath || (item.meta && item.meta.referencePath) || "").trim();
      if (refPath) {
        referencedPresets.add(refPath);
        referencedPresetNpcs.add(npcName);
      }
      if (item.meta) {
        if (item.meta.format === "npc") npcFormatCount++;
        for (const dep of item.meta.thirdPartyDeps || []) {
          assetPlugins.add(dep);
          addMapNpc(assetPluginNpcs, dep, npcName);
        }
        for (const dlc of item.meta.textureDlcPlugins || []) {
          textureDlcPlugins.add(dlc);
          addMapNpc(textureDlcNpcs, dlc, npcName);
        }
        if ((item.meta.customTextures || []).length > 0) {
          for (const tex of item.meta.customTextures) customTextures.add(tex);
          customTexNpcs.add(npcName);
        }
        if ((item.meta.extraFaceSliders || []).length > 0) {
          for (const id of item.meta.extraFaceSliders) extraFaceSliders.add(id);
          extraSliderPresetCount++;
          extraSliderNpcs.add(npcName);
        }
        if (!item.meta.hasBodyMorphs) {
          missingBodyCount++;
          missingBodyNpcs.add(npcName);
        }
      }
    }

    const sortedTargetPlugins = [...targetPlugins].sort();
    const sortedAssetPlugins = [...assetPlugins].sort();
    const sortedTextureDlcPlugins = [...textureDlcPlugins].sort();
    const sortedCustomTextures = [...customTextures].sort();
    const sortedExtraSliders = [...extraFaceSliders].sort((a, b) => a - b);
    const sortedMissingBodyNpcs = [...missingBodyNpcs].sort();
    const sortedReferencedPresets = [...referencedPresets].sort();

    const requirements = [];
    if (sortedReferencedPresets.length > 0) {
      const npcs = [...referencedPresetNpcs].sort();
      requirements.push({
        key: "chargen_presets",
        kind: "chargen_presets",
        label: `Original CharGenMenu preset mod (${sortedReferencedPresets.length} referenced preset${sortedReferencedPresets.length === 1 ? "" : "s"})`,
        role: "required CharGenMenu preset files",
        filterToken: "",
        npcs,
        count: npcs.length,
        details: sortedReferencedPresets
      });
    }
    for (const p of sortedTargetPlugins) {
      const npcs = [...(targetPluginNpcs.get(p) || [])].sort();
      requirements.push({
        key: `target:${foldAscii(p)}`,
        kind: "target_plugin",
        label: p,
        role: "target NPC plugin",
        filterToken: p,
        npcs,
        count: npcs.length,
        details: []
      });
    }
    for (const p of sortedAssetPlugins) {
      const npcs = [...(assetPluginNpcs.get(p) || [])].sort();
      requirements.push({
        key: `plugin:${foldAscii(p)}`,
        kind: "asset_plugin",
        label: p,
        role: "hair/headpart mod",
        filterToken: p,
        npcs,
        count: npcs.length,
        details: []
      });
    }
    for (const p of sortedTextureDlcPlugins) {
      const npcs = [...(textureDlcNpcs.get(p) || [])].sort();
      requirements.push({
        key: `texdlc:${foldAscii(p)}`,
        kind: "texture_dlc",
        label: p,
        role: "face texture DLC",
        filterToken: p,
        npcs,
        count: npcs.length,
        details: []
      });
    }
    if (sortedCustomTextures.length > 0) {
      const npcs = [...customTexNpcs].sort();
      requirements.push({
        key: "custom_textures",
        kind: "custom_textures",
        label: `${sortedCustomTextures.length} custom loose face texture${sortedCustomTextures.length === 1 ? "" : "s"}`,
        role: "custom skin/makeup texture mod",
        filterToken: "",
        npcs,
        count: npcs.length,
        details: sortedCustomTextures
      });
    }
    if (sortedExtraSliders.length > 0) {
      const npcs = [...extraSliderNpcs].sort();
      requirements.push({
        key: "extra_sliders",
        kind: "extra_sliders",
        label: `Face slider mod, such as Facial Preset Settings (${extraSliderPresetCount} preset${extraSliderPresetCount === 1 ? "" : "s"})`,
        role: `${sortedExtraSliders.length} extra slider ID${sortedExtraSliders.length === 1 ? "" : "s"}`,
        filterToken: "",
        npcs,
        count: npcs.length,
        details: sortedExtraSliders.map(String)
      });
    }

    return {
      totalEntries: list.length,
      targetPlugins: sortedTargetPlugins,
      assetPlugins: sortedAssetPlugins,
      textureDlcPlugins: sortedTextureDlcPlugins,
      customTextures: sortedCustomTextures,
      extraFaceSliders: sortedExtraSliders,
      extraSliderPresetCount,
      missingBodyCount,
      missingBodyNpcs: sortedMissingBodyNpcs,
      referencedPresets: sortedReferencedPresets,
      npcFormatCount,
      requirements
    };
  }

  function buildPackReadme(packName, entries, authorMeta) {
    const info = authorMeta || {};
    const depUrls = info.dependencyUrls || {};
    const getUrl = key => sanitizeDependencyUrl(depUrls[key]);
    const audit = collectPackAudit(entries);
    const total = (entries || []).length;
    const reqByKey = new Map(audit.requirements.map(r => [r.key, r]));
    const subsetNote = key => {
      const req = reqByKey.get(key);
      if (!req || total <= 1 || req.npcs.length >= total) return "";
      return ` [needed for: ${formatNpcAttribution(req.npcs, total)}]`;
    };
    const urlSuffix = key => {
      const u = getUrl(key);
      return u ? ` — ${u}` : "";
    };

    const titleBits = [packName];
    if (info.version && info.version.trim()) titleBits.push(`v${info.version.trim()}`);
    const titleLine = `${titleBits.join(" ")} - OSF Identity Appearance Pack`;

    const lines = [
      titleLine,
      "=".repeat(Math.min(72, titleLine.length)),
      ""
    ];
    if (info.author && info.author.trim()) {
      lines.push(`Author: ${info.author.trim()}`);
    }
    if (info.summary && info.summary.trim()) {
      lines.push(info.summary.trim());
    }
    lines.push("Packaged with OSF Identity Pack Maker.", "");

    lines.push(
      "Requirements",
      "------------",
      `- OSF Identity (main framework) installed and enabled${urlSuffix("framework:osf_identity")}`,
      "- Starfield Steam Edition with SFSE and Address Library for SFSE Plugins"
    );
    if (audit.referencedPresets.length > 0) {
      lines.push(`- Original CharGenMenu preset mod providing the referenced preset file(s) under Data\\SFSE\\Plugins\\Chargen\\Presets\\${subsetNote("chargen_presets")}${urlSuffix("chargen_presets")}:`);
      for (const refPath of audit.referencedPresets) {
        lines.push(`    SFSE\\Plugins\\Chargen\\Presets\\${refPath.replace(/\//g, "\\")}`);
      }
      lines.push("  (This pack ships .ref pointers only — updates to the original preset mod carry forward automatically.)");
    }
    for (const p of audit.targetPlugins) {
      const key = `target:${foldAscii(p)}`;
      lines.push(`- Target NPC plugin enabled: ${p}${subsetNote(key)}${urlSuffix(key)}`);
    }
    for (const p of audit.assetPlugins) {
      const key = `plugin:${foldAscii(p)}`;
      lines.push(`- Required asset mod plugin: ${p}${subsetNote(key)}${urlSuffix(key)}`);
    }
    for (const p of audit.textureDlcPlugins) {
      const key = `texdlc:${foldAscii(p)}`;
      lines.push(`- Required face texture DLC/plugin: ${p}${subsetNote(key)}${urlSuffix(key)}`);
    }
    if (audit.extraFaceSliders.length > 0) {
      lines.push(
        `- The face slider mod used to make these presets (such as Facial Preset Settings)${subsetNote("extra_sliders")}${urlSuffix("extra_sliders")}`,
        `    Slider IDs: ${audit.extraFaceSliders.join(", ")}`
      );
    }
    if (audit.customTextures.length > 0) {
      lines.push(`- Custom loose face textures referenced (ensure their texture mod is installed)${subsetNote("custom_textures")}${urlSuffix("custom_textures")}:`);
      for (const tex of audit.customTextures) {
        lines.push(`    ${tex}`);
      }
    }

    lines.push("", "Included NPCs", "-------------");
    for (const item of entries) {
      const fid = formatLocalFormId(parseLocalFormId(item.target.localFormId));
      const label = item.target.name ? `${item.target.name} (${item.target.plugin}:${fid})` : `${item.target.plugin}:${fid}`;
      const notes = [];
      if (item.meta.thirdPartyDeps && item.meta.thirdPartyDeps.length) {
        notes.push(`mods: ${item.meta.thirdPartyDeps.join(", ")}`);
      }
      if (item.meta.customTextures && item.meta.customTextures.length) {
        notes.push(`${item.meta.customTextures.length} custom face texture${item.meta.customTextures.length === 1 ? "" : "s"}`);
      }
      if (item.meta.extraFaceSliders && item.meta.extraFaceSliders.length) {
        notes.push("extra face sliders");
      }
      const suffix = notes.length ? ` [${notes.join("; ")}]` : "";
      const refPath = String(item.referencePath || (item.meta && item.meta.referencePath) || "").trim();
      const sourceLabel = refPath ? `ref: ${refPath}` : item.sourceFileName;
      lines.push(`- ${label}  <-  ${sourceLabel}${suffix}`);
    }

    lines.push(
      "",
      "How to install",
      "--------------",
      info.includeFomod
        ? "1. Install this ZIP with Mod Organizer 2 or Vortex — the built-in FOMOD installer lets you pick which NPCs to include by name."
        : "1. Install this ZIP with Mod Organizer 2 or Vortex and enable it.",
      "2. Make sure OSF Identity and any required mods listed above are enabled.",
      "3. Fully exit Starfield if it is running, then launch through SFSE.",
      "",
      "How to uninstall or override",
      "----------------------------",
      "- Disable or remove this mod in MO2/Vortex and fully restart Starfield.",
      "- Choose a look in People or set the pack order in Packs. Otherwise",
      "  Identity tries pack folders alphabetically.",
      ""
    );
    return lines.join("\n");
  }

  function buildNexusBbcode(packName, entries, authorMeta) {
    const info = authorMeta || {};
    const depUrls = info.dependencyUrls || {};
    const getUrl = key => sanitizeDependencyUrl(depUrls[key]);
    const wrapLink = (key, innerBbcode) => {
      const u = getUrl(key);
      return u ? `[url=${u}]${innerBbcode}[/url]` : innerBbcode;
    };
    const audit = collectPackAudit(entries);
    const total = (entries || []).length;
    const reqByKey = new Map(audit.requirements.map(r => [r.key, r]));
    const subsetNote = key => {
      const req = reqByKey.get(key);
      if (!req || total <= 1 || req.npcs.length >= total) return "";
      return ` — needed for ${formatNpcAttribution(req.npcs, total)}`;
    };
    const lines = [];

    lines.push(`[size=4][b]${packName}${info.version && info.version.trim() ? ` v${info.version.trim()}` : ""}[/b][/size]`);
    if (info.summary && info.summary.trim()) {
      lines.push("", info.summary.trim());
    }
    lines.push(
      "",
      "[size=3][b]Requirements[/b][/size]",
      "[list]",
      `[*]${wrapLink("framework:osf_identity", "[b]OSF Identity[/b]")} (main framework — drop-in runtime NPC appearance loader; no patch plugin needed)[/*]`,
      "[*]Starfield Steam Edition with SFSE and Address Library for SFSE Plugins[/*]"
    );
    if (audit.referencedPresets.length > 0) {
      lines.push(`[*]${wrapLink("chargen_presets", "[b]Original CharGenMenu preset mod[/b]")} providing: ${audit.referencedPresets.map(r => `[font=Courier New]${r}[/font]`).join(", ")} under [font=Courier New]SFSE\\Plugins\\Chargen\\Presets\\[/font] (distribution pack — no preset files copied; updates carry forward automatically${subsetNote("chargen_presets")})[/*]`);
    }
    for (const p of audit.targetPlugins) {
      const key = `target:${foldAscii(p)}`;
      lines.push(`[*]${wrapLink(key, `[font=Courier New]${p}[/font]`)} (target NPC plugin${subsetNote(key)})[/*]`);
    }
    for (const p of audit.assetPlugins) {
      const key = `plugin:${foldAscii(p)}`;
      lines.push(`[*]${wrapLink(key, `[font=Courier New]${p}[/font]`)} (required hair/headpart mod${subsetNote(key)})[/*]`);
    }
    for (const p of audit.textureDlcPlugins) {
      const key = `texdlc:${foldAscii(p)}`;
      lines.push(`[*]${wrapLink(key, `[font=Courier New]${p}[/font]`)} (required face texture asset${subsetNote(key)})[/*]`);
    }
    if (audit.extraFaceSliders.length > 0) {
      lines.push(`[*]${wrapLink("extra_sliders", "The face slider mod used to make these presets (such as Facial Preset Settings)")}${subsetNote("extra_sliders")}[/*]`);
    }
    if (audit.customTextures.length > 0) {
      lines.push(`[*]${wrapLink("custom_textures", "Custom face texture mod(s)")} providing: ${audit.customTextures.map(t => `[font=Courier New]${t}[/font]`).join(", ")}${subsetNote("custom_textures")}[/*]`);
    }
    lines.push("[/list]");

    lines.push("", `[size=3][b]Included NPCs (${entries.length})[/b][/size]`, "[list]");
    for (const item of entries) {
      const fid = formatLocalFormId(parseLocalFormId(item.target.localFormId));
      const npcLabel = item.target.name
        ? `[b]${item.target.name}[/b] ([font=Courier New]${item.target.plugin}:${fid}[/font])`
        : `[font=Courier New]${item.target.plugin}:${fid}[/font]`;
      lines.push(`[*]${npcLabel}[/*]`);
    }
    lines.push("[/list]");

    lines.push(
      "",
      "[size=3][b]Install & Conflicts[/b][/size]",
      "[list=1]",
      info.includeFomod
        ? "[*]Install this archive with Mod Organizer 2 or Vortex alongside OSF Identity — the included FOMOD installer lets you choose which NPCs to install by name.[/*]"
        : "[*]Install this archive with Mod Organizer 2 or Vortex alongside OSF Identity.[/*]",
      "[*]Fully quit and relaunch Starfield through SFSE.[/*]",
      `[*]Pack folder ID: [font=Courier New]${packName}[/font]. Use the in-game manager to choose a look or set pack priority. The default order is alphabetical by pack folder.[/*]`,
      "[*]To uninstall, disable the mod and fully restart Starfield.[/*]",
      "[/list]"
    );
    return lines.join("\n");
  }

  const GENERIC_NPC_TITLES = new Set([
    "supervisor", "captain", "commander", "admiral", "doctor", "dr", "chief",
    "general", "director", "sergeant", "corporal", "lieutenant", "deputy",
    "agent", "ambassador", "brother", "sister", "administrator", "cdr",
    "exam", "proctor", "crew", "engineer", "purser", "diplomat", "functionary"
  ]);

  function escapeRegex(s) {
    return s.replace(/[.*+?^${}()|[\]\\]/g, "\\$&");
  }

  function matchNpcByQueryText(rawText, candidates) {
    const clean = String(rawText || "").trim();
    if (!clean) return null;

    // Exact EditorID match
    const folded = foldAscii(clean);
    const edidMatch = candidates.find(n => n.e && foldAscii(n.e) === folded);
    if (edidMatch) return edidMatch;

    // Display-name matching (Companions/Constellation/Crew first, then Named/Modded)
    const hay = clean.toLowerCase().replace(/[_\-.]+/g, " ").trim();
    const compactHay = hay.replace(/[^a-z0-9]+/g, "");
    const priorityOrder = candidates.filter(n => n.g === "companion" || n.g === "constellation" || n.g === "crew");

    for (const npc of priorityOrder) {
      const full = npc.n.toLowerCase();
      const compactFull = full.replace(/[^a-z0-9]+/g, "");
      if (hay.includes(full) || (compactFull.length >= 5 && compactHay.includes(compactFull))) {
        return npc;
      }
      const tokens = full.split(/\s+/).map(t => t.replace(/[^a-z0-9']+$/g, "").replace(/^[^a-z0-9']+/g, "")).filter(Boolean);
      const given = tokens.find(t => !GENERIC_NPC_TITLES.has(t)) || tokens[0];
      if (given && given.length >= 3 && new RegExp(`\\b${escapeRegex(given)}\\b`).test(hay)) {
        return npc;
      }
    }

    for (const npc of candidates) {
      if (npc.g !== "named" && npc.g !== "mod") continue;
      const full = npc.n.toLowerCase();
      const compactFull = full.replace(/[^a-z0-9]+/g, "");
      if ((full.length >= 5 && hay.includes(full)) || (compactFull.length >= 6 && compactHay.includes(compactFull))) {
        return npc;
      }
    }
    return null;
  }

  function suggestNpcForPreset(fileName, meta, npcs) {
    if (!meta || !Array.isArray(npcs) || npcs.length === 0) return null;
    const stem = String(fileName || "").replace(/\.(json|npc|ref)$/i, "").trim();
    const candidates = npcs.filter(n => !meta.sex || n.s === meta.sex);

    // 1. Exact local FormID filename match (e.g. 00005983.json or DLC 00004220.json)
    const parsedHex = parseLocalFormId(stem);
    if (parsedHex !== null && parsedHex > 0) {
      const fidHex = formatLocalFormId(parsedHex);
      const exactSf = candidates.find(n => foldAscii(n.p) === "starfield.esm" && String(n.id).toUpperCase() === fidHex);
      if (exactSf) return exactSf;
      const anyPluginMatches = candidates.filter(n => String(n.id).toUpperCase() === fidHex);
      if (anyPluginMatches.length === 1) return anyPluginMatches[0];
    }

    // 2. Filename takes precedence over internal template metadata (e.g. Andreja_Reimagined.npc exported from Sarah's template)
    const byFile = matchNpcByQueryText(stem, candidates);
    if (byFile) return byFile;

    // 3. Fallback to internal preset Name / CK NPCFormEditorID
    return matchNpcByQueryText(meta.presetName, candidates);
  }

  const api = {
    MAX_PRESET_BYTES,
    MAX_REFERENCE_BYTES,
    foldAscii,
    fnv1a32Hex,
    classifySingleFaceTexture,
    classifyFaceTextures,
    findExtraFaceSliders,
    isPluginName,
    parseLocalFormId,
    formatLocalFormId,
    validateReferencePath,
    parseReferenceFileBytes,
    validatePresetFile,
    sanitizePackName,
    validatePackName,
    checkPackNameHygiene,
    checkTargetCompatibility,
    suggestNpcForPreset,
    sanitizeDependencyUrl,
    formatNpcAttribution,
    collectPackAudit,
    buildPackReadme,
    buildNexusBbcode
  };

  if (typeof module !== "undefined" && module.exports) {
    module.exports = api;
  } else {
    root.OSFPackMaker = Object.assign(root.OSFPackMaker || {}, { validator: api });
  }
})(typeof globalThis !== "undefined" ? globalThis : this);
