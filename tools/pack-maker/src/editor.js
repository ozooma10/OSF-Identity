/* OSF Identity Pack Maker — Preset Inspector, 1-Click Repairs & Safe Quick Edits
 * Every mutation preserves strict parity with src/Config/Preset.cpp and re-validates
 * through validator.validatePresetFile before returning new UTF-8 bytes (no BOM).
 */
(function (root) {
  "use strict";

  const validator = (typeof module !== "undefined" && module.exports)
    ? require("./validator.js")
    : root.OSFPackMaker.validator;

  const NEGLIGIBLE_SLIDER_EPS = 1e-4;
  const CK_TINT_SCALE = 64.0;
  const CHARGEN_TINT_SCALE = 128.0;

  // Verified against CommonLibSF RE::BGSHeadPart::HeadPartType (0..13)
  const CK_UNIQUE_HEADPART_SLOTS = [
    { label: "Misc", core: false },
    { label: "Face", core: true },
    { label: "Right Eye", core: true },
    { label: "Hair", core: false },
    { label: "Facial Hair", core: false },
    { label: "Scar", core: false },
    { label: "Eyebrows", core: false },
    { label: "Jewelry", core: false },
    { label: "Meatcaps", core: true },
    { label: "Teeth", core: true },
    { label: "Head Rear", core: true },
    { label: "Extra Hair", core: false },
    { label: "Left Eye", core: true },
    { label: "Eyelashes", core: false }
  ];

  function toUint8Array(bytes) {
    return bytes instanceof Uint8Array ? bytes : new Uint8Array(bytes);
  }

  function hasUtf8Bom(bytes) {
    const arr = toUint8Array(bytes);
    return arr.byteLength >= 3 && arr[0] === 0xef && arr[1] === 0xbb && arr[2] === 0xbf;
  }

  function decodeJsonLoose(bytes) {
    const arr = toUint8Array(bytes);
    const slice = hasUtf8Bom(arr) ? arr.subarray(3) : arr;
    const text = new TextDecoder("utf-8", { fatal: true }).decode(slice);
    return JSON.parse(text);
  }

  function encodeJsonBytes(doc) {
    return new TextEncoder().encode(JSON.stringify(doc, null, 4) + "\n");
  }

  function clampNumber(val, min, max) {
    const n = Number(val);
    if (!Number.isFinite(n)) return min;
    return Math.min(max, Math.max(min, n));
  }

  function clampByte(val) {
    return Math.round(clampNumber(val, 0, 255));
  }

  function quantizeIntensity(val, scale) {
    const steps = Math.round(clampNumber(val, 0, 1) * scale);
    return steps / scale;
  }

  function rgbToHex(r, g, b) {
    const hex = c => clampByte(c).toString(16).padStart(2, "0");
    return `#${hex(r)}${hex(g)}${hex(b)}`;
  }

  function hexToRgb(hex) {
    const m = String(hex || "").trim().match(/^#?([0-9a-f]{6})$/i);
    if (!m) return null;
    const num = parseInt(m[1], 16);
    return {
      r: (num >> 16) & 0xff,
      g: (num >> 8) & 0xff,
      b: num & 0xff
    };
  }

  function parseFormRefParts(raw) {
    if (typeof raw !== "string") return null;
    const sep = raw.indexOf("|");
    if (sep <= 0 || sep === raw.length - 1 || raw.indexOf("|", sep + 1) !== -1) return null;
    const plugin = raw.slice(0, sep);
    const localFormId = validator.parseLocalFormId(raw.slice(sep + 1));
    if (!validator.isPluginName(plugin) || localFormId === null) return null;
    return { plugin, localFormId };
  }

  function syncCharGenDependencies(doc, options) {
    const opts = options || {};
    const pruneUnused = Boolean(opts.pruneUnused);
    const referenced = new Map(); // folded -> canonical plugin name

    const addRef = raw => {
      const ref = parseFormRefParts(raw);
      if (!ref) return;
      const key = validator.foldAscii(ref.plugin);
      if (!referenced.has(key)) referenced.set(key, ref.plugin);
    };

    addRef(doc.Race);
    if (Array.isArray(doc.HeadParts)) {
      for (const hp of doc.HeadParts) addRef(hp);
    }

    const out = [];
    const seen = new Set();

    if (Array.isArray(doc.Dependencies)) {
      for (const p of doc.Dependencies) {
        if (!validator.isPluginName(p)) continue;
        const key = validator.foldAscii(p);
        if (seen.has(key)) continue;
        if (pruneUnused && !referenced.has(key)) continue;
        seen.add(key);
        out.push(p);
      }
    }

    for (const [key, plugin] of referenced.entries()) {
      if (!seen.has(key)) {
        seen.add(key);
        out.push(plugin);
      }
    }

    doc.Dependencies = out;
  }

  function getExtraSlidersDetail(doc, format, sex, isHumanRace, catalog) {
    if (!isHumanRace) {
      return { all: [], zeroIds: [], nonZero: [] };
    }
    const known = catalog && catalog.vanillaFaceSliders && catalog.vanillaFaceSliders[sex];
    if (!Array.isArray(known)) {
      return { all: [], zeroIds: [], nonZero: [] };
    }
    const vanilla = new Set(known);
    const byId = new Map(); // id -> max-abs value entry

    if (format === "json") {
      for (const [idKey, val] of Object.entries(doc.AdditionalSliders || {})) {
        const id = Number(idKey);
        if (!Number.isInteger(id) || id === 0 || vanilla.has(id)) continue;
        byId.set(id, Number(val));
      }
    } else if (format === "npc") {
      for (const region of doc.FacialBoneRegionDataA || []) {
        for (const slider of region.SlidersA || []) {
          const id = slider.ID >>> 0;
          if (id === 0 || vanilla.has(id)) continue;
          const prev = byId.get(id);
          const v = Number(slider.Value);
          if (prev === undefined || Math.abs(v) > Math.abs(prev)) {
            byId.set(id, v);
          }
        }
      }
    }

    const all = [...byId.entries()]
      .sort((a, b) => a[0] - b[0])
      .map(([id, value]) => ({
        id,
        value,
        isZero: Math.abs(value) < NEGLIGIBLE_SLIDER_EPS
      }));

    return {
      all,
      zeroIds: all.filter(x => x.isZero).map(x => x.id),
      nonZero: all.filter(x => !x.isZero).map(({ id, value }) => ({ id, value }))
    };
  }

  function inspectPreset(fileName, bytes, catalog) {
    const validation = validator.validatePresetFile(fileName, bytes, catalog);
    if (!validation.ok || !validation.meta) return null;

    const meta = validation.meta;
    let doc;
    try {
      doc = decodeJsonLoose(bytes);
    } catch (_e) {
      return null;
    }

    if (meta.format === "json") {
      const headParts = (doc.HeadParts || []).map((raw, index) => {
        const ref = parseFormRefParts(raw);
        const plugin = ref ? ref.plugin : "";
        const localFormId = ref ? validator.formatLocalFormId(ref.localFormId) : "";
        const isThirdParty = plugin ? validator.foldAscii(plugin) !== "starfield.esm" : false;
        return {
          index,
          bucket: "chargen",
          slotLabel: isThirdParty ? "Mod HeadPart" : "Vanilla HeadPart",
          raw,
          plugin,
          localFormId,
          isThirdParty,
          removable: isThirdParty
        };
      });

      const layers = (doc.HeadPartData || []).map((item, index) => {
        const texClass = validator.classifySingleFaceTexture(item.Texture, catalog);
        const c = item.Color || { r: 0, g: 0, b: 0, a: 0 };
        const isUntinted = c.r === 0 && c.g === 0 && c.b === 0 && c.a === 0;
        const packed = Math.round(clampNumber(item.Intensity, 0, 1) * CHARGEN_TINT_SCALE);
        return {
          index,
          group: item.Group,
          name: item.Name,
          type: item.Type,
          texture: item.Texture,
          textureFile: String(item.Texture || "").replace(/\\/g, "/").split("/").pop() || item.Texture,
          textureStatus: texClass.status,
          texturePlugin: texClass.plugin,
          intensity: item.Intensity,
          packedIntensity: packed,
          intensityScale: CHARGEN_TINT_SCALE,
          colorMode: isUntinted ? "untinted" : "rgba",
          color: { r: c.r, g: c.g, b: c.b, a: c.a },
          hex: rgbToHex(c.r, c.g, c.b),
          modulationValue: ""
        };
      });

      const bodyMorphs = Array.isArray(doc.BodyMorphRegionValues) && doc.BodyMorphRegionValues.length === 5
        ? doc.BodyMorphRegionValues.map(v => Number(v))
        : [];

      const extraSliders = getExtraSlidersDetail(doc, "json", meta.sex, meta.isHumanRace, catalog);

      return {
        format: "json",
        isCharGenMenuNpc: false,
        requiresQuantizedIntensity: true,
        summary: {
          name: doc.Name || "",
          sex: meta.sex,
          sexLabel: meta.sexLabel,
          race: meta.raceRef,
          isHumanRace: meta.isHumanRace,
          skinTone: doc.SkinTone,
          eyeColor: doc.EyeColor || "",
          hairColor: doc.HairColor || "",
          eyebrowColor: doc.EyebrowColor || "",
          facialHairColor: doc.FacialHairColor || "",
          jewelryColor: doc.JewelryColor || "",
          teeth: doc.Teeth || "",
          shapeBlendCount: Object.keys(doc.ShapeBlendData || {}).length,
          boneRegionCount: Object.keys(doc.Morphs || {}).length,
          additionalSliderCount: Object.keys(doc.AdditionalSliders || {}).length
        },
        weight: {
          thin: Number(doc.Weight.Thin),
          muscular: Number(doc.Weight.Muscular),
          heavy: Number(doc.Weight.Heavy)
        },
        bodyMorphs,
        headParts,
        layers,
        extraSliders
      };
    }

    // CK / CharGenMenu .npc format
    const isCharGenMenuNpc = doc.NPCFormEditorID.length === 0;
    const scale = isCharGenMenuNpc ? CHARGEN_TINT_SCALE : CK_TINT_SCALE;

    const headParts = [];
    for (let i = 0; i < (doc.UniqueHeadPartsA || []).length; i++) {
      const raw = doc.UniqueHeadPartsA[i];
      if (!raw) continue;
      const info = CK_UNIQUE_HEADPART_SLOTS[i] || { label: `Slot ${i}`, core: true };
      headParts.push({
        index: i,
        bucket: "unique",
        slotLabel: info.label,
        raw,
        plugin: "",
        localFormId: "",
        isThirdParty: false,
        removable: !info.core
      });
    }
    for (let i = 0; i < (doc.MiscHeadPartsA || []).length; i++) {
      const raw = doc.MiscHeadPartsA[i];
      if (!raw) continue;
      headParts.push({
        index: i,
        bucket: "misc",
        slotLabel: "Misc",
        raw,
        plugin: "",
        localFormId: "",
        isThirdParty: false,
        removable: true
      });
    }

    const layers = ((doc.PostBlendFaceCustomization && doc.PostBlendFaceCustomization.LayersA) || []).map((layer, index) => {
      const modVal = (layer.ModulationValue && layer.ModulationValue.Value) || "";
      const cc = layer.ModulationValue && layer.ModulationValue.CustomColorValue;
      const hasCustom = cc !== undefined && cc !== null;
      const color = hasCustom ? { r: cc.Red, g: cc.Green, b: cc.Blue, a: cc.Rough } : null;
      const packed = Math.round(clampNumber(layer.Intensity, 0, 1) * scale);
      return {
        index,
        group: layer.Name,
        name: (layer.Value && layer.Value.Value) || "",
        type: null,
        texture: "",
        textureFile: "",
        textureStatus: "npc",
        texturePlugin: null,
        intensity: layer.Intensity,
        packedIntensity: packed,
        intensityScale: scale,
        colorMode: hasCustom ? "custom" : (modVal ? "named" : "untinted"),
        color,
        hex: color ? rgbToHex(color.r, color.g, color.b) : null,
        modulationValue: modVal
      };
    });

    const bodyMorphs = Array.isArray(doc.BodyMorphRegionValuesA) && doc.BodyMorphRegionValuesA.length === 5
      ? doc.BodyMorphRegionValuesA.map(v => Number(v))
      : [];

    const extraSliders = getExtraSlidersDetail(doc, "npc", meta.sex, meta.isHumanRace, catalog);
    const directSliderCount = (doc.FacialBoneRegionDataA || []).reduce(
      (sum, r) => sum + (r.SlidersA || []).filter(s => (s.ID >>> 0) !== 0).length,
      0
    );

    return {
      format: "npc",
      isCharGenMenuNpc,
      requiresQuantizedIntensity: isCharGenMenuNpc,
      summary: {
        name: doc.NPCFormEditorID || "",
        sex: meta.sex,
        sexLabel: meta.sexLabel,
        race: meta.raceRef,
        isHumanRace: meta.isHumanRace,
        skinTone: doc.SkinTone & 0xff,
        eyeColor: doc.EyeColor || "",
        hairColor: doc.HairColor || "",
        eyebrowColor: doc.BrowHairColor || "",
        facialHairColor: doc.FacialHairColor || "",
        jewelryColor: doc.JewelryColor || "",
        teeth: doc.TeethCustomization || "",
        shapeBlendCount: (doc.FacialMorphSliderDataA || []).length,
        boneRegionCount: (doc.FacialBoneRegionDataA || []).length,
        additionalSliderCount: directSliderCount
      },
      weight: {
        thin: Number(doc.MorphWeights.x),
        muscular: Number(doc.MorphWeights.y),
        heavy: Number(doc.MorphWeights.z)
      },
      bodyMorphs,
      headParts,
      layers,
      extraSliders
    };
  }

  function diagnoseFixableIssues(fileName, bytes, validation, _catalog) {
    if (!validation || validation.ok || !Array.isArray(validation.issues) || validation.issues.length === 0) {
      return [];
    }
    const code = validation.issues[0].code;
    const arr = toUint8Array(bytes);
    const fixes = [];

    if (code === "utf8_bom" && hasUtf8Bom(arr)) {
      fixes.push({
        id: "strip_bom",
        label: "Strip UTF-8 BOM",
        description: "Removes the leading EF BB BF byte-order mark without changing any preset data."
      });
      return fixes;
    }

    let doc;
    try {
      doc = decodeJsonLoose(arr);
    } catch (_e) {
      return fixes;
    }
    if (!doc || typeof doc !== "object" || Array.isArray(doc)) return fixes;

    const lower = String(fileName || "").toLowerCase();
    if (code === "wrong_extension") {
      if (lower.endsWith(".json") && Object.prototype.hasOwnProperty.call(doc, "RaceFormID") && !Object.prototype.hasOwnProperty.call(doc, "Version")) {
        fixes.push({
          id: "fix_extension",
          label: "Fix extension to .npc",
          description: "Keeps the preset contents unchanged and renames it to .npc to match its Creation Kit schema."
        });
      } else if (lower.endsWith(".npc") && Object.prototype.hasOwnProperty.call(doc, "Version") && !Object.prototype.hasOwnProperty.call(doc, "RaceFormID")) {
        fixes.push({
          id: "fix_extension",
          label: "Fix extension to .json",
          description: "Keeps the preset contents unchanged and renames it to .json to match its CharGenMenu schema."
        });
      }
    } else if ((code === "missing_dependency" || code === "duplicate_dependency") && lower.endsWith(".json")) {
      if (parseFormRefParts(doc.Race) && Array.isArray(doc.HeadParts)) {
        fixes.push({
          id: "sync_dependencies",
          label: code === "duplicate_dependency" ? "Deduplicate Dependencies" : "Sync Dependencies",
          description: "Updates Dependencies so every plugin referenced by Race and HeadParts is listed once."
        });
      }
    } else if (code === "duplicate_headpart" && lower.endsWith(".json") && Array.isArray(doc.HeadParts)) {
      fixes.push({
        id: "dedupe_headparts",
        label: "Remove duplicate HeadParts",
        description: "Removes duplicate plugin|FormID entries from HeadParts while keeping the first occurrence."
      });
    } else if (code === "invalid_char_gen_tint_intensity") {
      fixes.push({
        id: "quantize_intensities",
        label: "Snap intensities to 1/128 steps",
        description: "Rounds face-layer intensities to the nearest valid 1/128 CharGenMenu step."
      });
    }

    return fixes;
  }

  function applyQuickFix(fileName, bytes, fixId, catalog) {
    const arr = toUint8Array(bytes);

    if (fixId === "strip_bom") {
      if (!hasUtf8Bom(arr)) {
        return { ok: false, error: "File does not start with a UTF-8 BOM." };
      }
      const nextBytes = arr.slice(3);
      const validation = validator.validatePresetFile(fileName, nextBytes, catalog);
      return {
        ok: true,
        fileName,
        bytes: nextBytes,
        validation,
        summary: "Stripped UTF-8 BOM"
      };
    }

    if (fixId === "fix_extension") {
      const lower = String(fileName || "").toLowerCase();
      let nextName = fileName;
      if (lower.endsWith(".json")) nextName = fileName.replace(/\.json$/i, ".npc");
      else if (lower.endsWith(".npc")) nextName = fileName.replace(/\.npc$/i, ".json");
      else return { ok: false, error: "Unsupported file extension." };
      const nextBytes = hasUtf8Bom(arr) ? arr.slice(3) : arr.slice();
      const validation = validator.validatePresetFile(nextName, nextBytes, catalog);
      return {
        ok: true,
        fileName: nextName,
        bytes: nextBytes,
        validation,
        summary: `Renamed to ${nextName}`
      };
    }

    let doc;
    try {
      doc = decodeJsonLoose(arr);
    } catch (e) {
      return { ok: false, error: `Could not parse JSON: ${e.message}` };
    }

    let summary = "";
    if (fixId === "sync_dependencies") {
      syncCharGenDependencies(doc, { pruneUnused: false });
      summary = "Synced Dependencies list";
    } else if (fixId === "dedupe_headparts") {
      const seen = new Set();
      const next = [];
      let removed = 0;
      for (const item of doc.HeadParts || []) {
        const ref = parseFormRefParts(item);
        const key = ref ? `${validator.foldAscii(ref.plugin)}:${ref.localFormId}` : String(item);
        if (seen.has(key)) {
          removed++;
          continue;
        }
        seen.add(key);
        next.push(item);
      }
      doc.HeadParts = next;
      summary = `Removed ${removed} duplicate HeadPart${removed === 1 ? "" : "s"}`;
    } else if (fixId === "quantize_intensities") {
      let fixed = 0;
      if (Array.isArray(doc.HeadPartData)) {
        for (const item of doc.HeadPartData) {
          if (item && typeof item.Intensity === "number" && Number.isFinite(item.Intensity)) {
            const snapped = quantizeIntensity(item.Intensity, CHARGEN_TINT_SCALE);
            if (Math.abs(snapped - item.Intensity) > 1e-9) fixed++;
            item.Intensity = snapped;
          }
        }
      } else if (doc.PostBlendFaceCustomization && Array.isArray(doc.PostBlendFaceCustomization.LayersA)) {
        for (const layer of doc.PostBlendFaceCustomization.LayersA) {
          if (layer && typeof layer.Intensity === "number" && Number.isFinite(layer.Intensity)) {
            const snapped = quantizeIntensity(layer.Intensity, CHARGEN_TINT_SCALE);
            if (Math.abs(snapped - layer.Intensity) > 1e-9) fixed++;
            layer.Intensity = snapped;
          }
        }
      }
      summary = `Quantized ${fixed || "all"} layer intensit${fixed === 1 ? "y" : "ies"} to 1/128 steps`;
    } else {
      return { ok: false, error: `Unknown fix action: ${fixId}` };
    }

    const nextBytes = encodeJsonBytes(doc);
    const validation = validator.validatePresetFile(fileName, nextBytes, catalog);
    return { ok: true, fileName, bytes: nextBytes, validation, summary };
  }

  function mutateValidPreset(fileName, bytes, catalog, mutator) {
    const initial = validator.validatePresetFile(fileName, bytes, catalog);
    if (!initial.ok || !initial.meta) {
      return { ok: false, error: "Preset must be valid before editing." };
    }
    let doc;
    try {
      doc = decodeJsonLoose(bytes);
    } catch (e) {
      return { ok: false, error: `Could not decode preset: ${e.message}` };
    }

    const summary = mutator(doc, initial.meta);
    if (summary === null || summary === false) {
      return { ok: false, error: "No changes were applied." };
    }

    const nextBytes = encodeJsonBytes(doc);
    const validation = validator.validatePresetFile(fileName, nextBytes, catalog);
    if (!validation.ok) {
      const msg = (validation.issues && validation.issues[0] && validation.issues[0].message) || "Edited preset failed validation.";
      return { ok: false, error: msg, validation };
    }
    return {
      ok: true,
      fileName,
      bytes: nextBytes,
      validation,
      summary: typeof summary === "string" ? summary : "Updated preset"
    };
  }

  function stripExtraFaceSliders(fileName, bytes, catalog, options) {
    const opts = options || {};
    const onlyZero = Boolean(opts.onlyZero);

    return mutateValidPreset(fileName, bytes, catalog, (doc, meta) => {
      const detail = getExtraSlidersDetail(doc, meta.format, meta.sex, meta.isHumanRace, catalog);
      const targets = new Set(onlyZero ? detail.zeroIds : detail.all.map(x => x.id));
      if (targets.size === 0) return null;

      let removed = 0;
      if (meta.format === "json") {
        const nextSliders = {};
        for (const [k, v] of Object.entries(doc.AdditionalSliders || {})) {
          const id = Number(k);
          if (targets.has(id)) {
            removed++;
            continue;
          }
          nextSliders[k] = v;
        }
        doc.AdditionalSliders = nextSliders;
      } else {
        const nextRegions = [];
        for (const region of doc.FacialBoneRegionDataA || []) {
          const hadSliders = (region.SlidersA || []).length > 0;
          const filtered = (region.SlidersA || []).filter(s => {
            const id = s.ID >>> 0;
            if (targets.has(id)) {
              removed++;
              return false;
            }
            return true;
          });
          if (!hadSliders || filtered.length > 0) {
            nextRegions.push({ ...region, SlidersA: filtered });
          }
        }
        doc.FacialBoneRegionDataA = nextRegions;
      }

      if (removed === 0) return null;
      return onlyZero
        ? `Stripped ${removed} unused (0-value) extra face slider${removed === 1 ? "" : "s"}`
        : `Stripped ${removed} extra face slider${removed === 1 ? "" : "s"}`;
    });
  }

  function removeFaceLayer(fileName, bytes, catalog, layerIndex) {
    return mutateValidPreset(fileName, bytes, catalog, (doc, meta) => {
      if (meta.format === "json") {
        if (!Array.isArray(doc.HeadPartData) || layerIndex < 0 || layerIndex >= doc.HeadPartData.length) return null;
        const removed = doc.HeadPartData.splice(layerIndex, 1)[0];
        return `Removed face layer ${removed.Group} (${removed.Name})`;
      }
      const list = doc.PostBlendFaceCustomization && doc.PostBlendFaceCustomization.LayersA;
      if (!Array.isArray(list) || layerIndex < 0 || layerIndex >= list.length) return null;
      const removed = list.splice(layerIndex, 1)[0];
      return `Removed face layer ${removed.Name}`;
    });
  }

  function updateFaceLayer(fileName, bytes, catalog, layerIndex, patch) {
    const changes = patch || {};
    return mutateValidPreset(fileName, bytes, catalog, (doc, meta) => {
      if (meta.format === "json") {
        if (!Array.isArray(doc.HeadPartData) || layerIndex < 0 || layerIndex >= doc.HeadPartData.length) return null;
        const layer = doc.HeadPartData[layerIndex];
        if (changes.packedIntensity !== undefined) {
          layer.Intensity = clampNumber(Math.round(changes.packedIntensity), 0, CHARGEN_TINT_SCALE) / CHARGEN_TINT_SCALE;
        } else if (changes.intensity !== undefined) {
          layer.Intensity = quantizeIntensity(changes.intensity, CHARGEN_TINT_SCALE);
        }
        if (changes.hex !== undefined) {
          const rgb = hexToRgb(changes.hex);
          if (rgb) {
            layer.Color.r = rgb.r;
            layer.Color.g = rgb.g;
            layer.Color.b = rgb.b;
            if (layer.Color.a === 0 && changes.a === undefined) {
              layer.Color.a = 255;
            }
          }
        }
        if (changes.r !== undefined) layer.Color.r = clampByte(changes.r);
        if (changes.g !== undefined) layer.Color.g = clampByte(changes.g);
        if (changes.b !== undefined) layer.Color.b = clampByte(changes.b);
        if (changes.a !== undefined) layer.Color.a = clampByte(changes.a);
        return `Updated layer ${layer.Group}`;
      }

      const list = doc.PostBlendFaceCustomization && doc.PostBlendFaceCustomization.LayersA;
      if (!Array.isArray(list) || layerIndex < 0 || layerIndex >= list.length) return null;
      const layer = list[layerIndex];
      const isCharGenNpc = doc.NPCFormEditorID.length === 0;
      const scale = isCharGenNpc ? CHARGEN_TINT_SCALE : CK_TINT_SCALE;

      if (changes.packedIntensity !== undefined) {
        layer.Intensity = clampNumber(Math.round(changes.packedIntensity), 0, scale) / scale;
      } else if (changes.intensity !== undefined) {
        layer.Intensity = isCharGenNpc
          ? quantizeIntensity(changes.intensity, CHARGEN_TINT_SCALE)
          : clampNumber(changes.intensity, 0, 1);
      }

      if (changes.clearCustomColor) {
        delete layer.ModulationValue.CustomColorValue;
        return `Cleared custom RGB tint on ${layer.Name}`;
      }

      if (changes.hex !== undefined || changes.r !== undefined || changes.g !== undefined || changes.b !== undefined || changes.a !== undefined || changes.enableCustomColor) {
        const cur = layer.ModulationValue.CustomColorValue || { Red: 180, Green: 60, Blue: 60, Rough: 255 };
        const next = {
          Blue: clampByte(cur.Blue),
          Green: clampByte(cur.Green),
          Red: clampByte(cur.Red),
          Rough: clampByte(cur.Rough)
        };
        if (changes.hex !== undefined) {
          const rgb = hexToRgb(changes.hex);
          if (rgb) {
            next.Red = rgb.r;
            next.Green = rgb.g;
            next.Blue = rgb.b;
          }
        }
        if (changes.r !== undefined) next.Red = clampByte(changes.r);
        if (changes.g !== undefined) next.Green = clampByte(changes.g);
        if (changes.b !== undefined) next.Blue = clampByte(changes.b);
        if (changes.a !== undefined) next.Rough = clampByte(changes.a);
        layer.ModulationValue.CustomColorValue = next;
      }

      return `Updated layer ${layer.Name}`;
    });
  }

  function removeHeadPart(fileName, bytes, catalog, target) {
    const opts = target || {};
    return mutateValidPreset(fileName, bytes, catalog, (doc, meta) => {
      if (meta.format === "json") {
        const idx = opts.index;
        if (!Array.isArray(doc.HeadParts) || idx < 0 || idx >= doc.HeadParts.length) return null;
        const raw = doc.HeadParts[idx];
        const ref = parseFormRefParts(raw);
        if (!ref || validator.foldAscii(ref.plugin) === "starfield.esm") {
          return null; // Only allow removing third-party mod headparts in .json
        }
        doc.HeadParts.splice(idx, 1);
        syncCharGenDependencies(doc, { pruneUnused: true });
        return `Removed mod headpart ${raw} and synced Dependencies`;
      }

      if (opts.bucket === "unique") {
        const idx = opts.index;
        const info = CK_UNIQUE_HEADPART_SLOTS[idx];
        if (!info || info.core || !Array.isArray(doc.UniqueHeadPartsA) || idx < 0 || idx >= doc.UniqueHeadPartsA.length) {
          return null;
        }
        const prev = doc.UniqueHeadPartsA[idx];
        if (!prev) return null;
        // Preserve positional 14-slot contract required by Resolver.cpp
        doc.UniqueHeadPartsA[idx] = "";
        return `Cleared ${info.label} (${prev})`;
      }

      if (opts.bucket === "misc") {
        const idx = opts.index;
        if (!Array.isArray(doc.MiscHeadPartsA) || idx < 0 || idx >= doc.MiscHeadPartsA.length) return null;
        const prev = doc.MiscHeadPartsA.splice(idx, 1)[0];
        return `Removed misc headpart ${prev}`;
      }

      return null;
    });
  }

  function updateBodyWeights(fileName, bytes, catalog, patch) {
    const w = patch || {};
    return mutateValidPreset(fileName, bytes, catalog, (doc, meta) => {
      if (meta.format === "json") {
        if (w.thin !== undefined) doc.Weight.Thin = clampNumber(w.thin, 0, 1);
        if (w.muscular !== undefined) doc.Weight.Muscular = clampNumber(w.muscular, 0, 1);
        if (w.heavy !== undefined) doc.Weight.Heavy = clampNumber(w.heavy, 0, 1);
      } else {
        if (w.thin !== undefined) doc.MorphWeights.x = clampNumber(w.thin, 0, 1);
        if (w.muscular !== undefined) doc.MorphWeights.y = clampNumber(w.muscular, 0, 1);
        if (w.heavy !== undefined) doc.MorphWeights.z = clampNumber(w.heavy, 0, 1);
      }
      return "Updated body weights";
    });
  }

  function updateBodyMorphRegions(fileName, bytes, catalog, nextValues) {
    return mutateValidPreset(fileName, bytes, catalog, (doc, meta) => {
      let arr;
      if (nextValues === null || (Array.isArray(nextValues) && nextValues.length === 0)) {
        arr = [];
      } else if (Array.isArray(nextValues) && nextValues.length === 5) {
        arr = nextValues.map(v => clampNumber(v, -1, 1));
      } else {
        return null;
      }

      if (meta.format === "json") {
        doc.BodyMorphRegionValues = arr;
      } else {
        doc.BodyMorphRegionValuesA = arr;
      }
      return arr.length === 0 ? "Cleared body morph regions (neutral)" : "Updated body morph regions";
    });
  }

  const api = {
    NEGLIGIBLE_SLIDER_EPS,
    CK_UNIQUE_HEADPART_SLOTS,
    hasUtf8Bom,
    rgbToHex,
    hexToRgb,
    inspectPreset,
    diagnoseFixableIssues,
    applyQuickFix,
    stripExtraFaceSliders,
    removeFaceLayer,
    updateFaceLayer,
    removeHeadPart,
    updateBodyWeights,
    updateBodyMorphRegions
  };

  if (typeof module !== "undefined" && module.exports) {
    module.exports = api;
  } else {
    root.OSFPackMaker = Object.assign(root.OSFPackMaker || {}, { editor: api });
  }
})(typeof globalThis !== "undefined" ? globalThis : this);
