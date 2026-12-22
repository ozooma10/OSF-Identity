/* OSF Identity Pack Maker — Interactive Browser UI (Nexus Author & Casual Flow + Log Inspector) */
(function (root) {
  "use strict";

  const { validator, editor, fomod, mixer, bridge, zip, esm, logInspector } = root.OSFPackMaker;
  const CATALOG = JSON.parse(document.getElementById("osf-catalog-data").textContent);

  const GROUP_LABEL = {
    companion: "Companion",
    constellation: "Constellation",
    crew: "Elite Crew",
    named: "Named NPC",
    mod: "Modded NPC"
  };

  // Top 6 curated quick-pick targets ([plugin, localFormId]) per sex so the open picker stays compact above the fold.
  const QUICK_PICK_TARGETS = {
    F: [
      ["Starfield.esm", "00005983"],      // Sarah Morgan
      ["Starfield.esm", "000059A7"],      // Andreja
      ["Starfield.esm", "0000598C"],      // Noel
      ["Starfield.esm", "00005638"],      // Supervisor Lin
      ["Starfield.esm", "0029C17F"],      // Hadrian
      ["ShatteredSpace.esm", "00004220"]  // Sahima Ka'dic
    ],
    M: [
      ["Starfield.esm", "00005999"],      // Sam Coe
      ["Starfield.esm", "00005787"],      // Barrett
      ["Starfield.esm", "00005996"],      // Walter Stroud
      ["Starfield.esm", "0000563A"],      // Heller
      ["Starfield.esm", "000EFF66"],      // Adoring Fan
      ["ShatteredSpace.esm", "0000421F"]  // Tane Salavea
    ]
  };

  const catalogByTarget = new Map();
  const duplicateNames = new Set();
  (() => {
    const counts = new Map();
    for (const npc of CATALOG.npcs) {
      catalogByTarget.set(`${npc.p.toLowerCase()}:${npc.id.toUpperCase()}`, npc);
      const k = npc.n.toLowerCase();
      counts.set(k, (counts.get(k) || 0) + 1);
    }
    for (const [k, c] of counts.entries()) {
      if (c > 1) duplicateNames.add(k);
    }
  })();

  const state = {
    activeView: "builder", // builder | log
    nextId: 1,
    slots: [],
    modPlugins: [],
    packName: "",
    packNameDirty: false,
    priority: "normal",
    distributionMode: false,
    includeFomod: false,
    rosterFilter: "all",
    rosterSearch: "",
    rosterDepFilter: null,
    compactView: false,
    dependencyUrls: {},
    author: "",
    version: "",
    summary: "",
    toast: null,
    lastBuilt: null,
    busy: false,
    logFileName: "",
    logReport: null,
    liveStatus: null,
    liveDrawer: null,
    livePresets: [],
    liveCheck: { plugins: {}, textures: {}, targets: {} },
    liveCheckSeq: 0,
    liveCheckSig: "",
    liveCheckTimer: null,
    pendingMo2Overwrite: null,
    selectedMo2Plugin: "",
    liveLogLoadedOnce: false
  };

  const $ = id => document.getElementById(id);

  function el(tag, attrs, ...children) {
    const node = document.createElement(tag);
    if (attrs) {
      for (const [k, v] of Object.entries(attrs)) {
        if (v === null || v === undefined || v === false) continue;
        if (k === "className") node.className = v;
        else if (k === "text") node.textContent = v;
        else if (k.startsWith("on") && typeof v === "function") node.addEventListener(k.slice(2).toLowerCase(), v);
        else if (k === "checked" || k === "disabled" || k === "open" || k === "value") node[k] = v;
        else node.setAttribute(k, String(v));
      }
    }
    for (const child of children) {
      if (child === null || child === undefined || child === false) continue;
      node.appendChild(typeof child === "string" ? document.createTextNode(child) : child);
    }
    return node;
  }

  function setToast(kind, message) {
    state.toast = message ? { kind, message } : null;
    renderToast();
  }

  function switchView(view) {
    state.activeView = view;
    $("view-builder").classList.toggle("hidden", view !== "builder");
    $("view-log").classList.toggle("hidden", view !== "log");
    $("tab-builder").classList.toggle("active", view === "builder");
    $("tab-builder").setAttribute("aria-selected", String(view === "builder"));
    $("tab-log").classList.toggle("active", view === "log");
    $("tab-log").setAttribute("aria-selected", String(view === "log"));
    if (view === "log" && bridge && bridge.isActive() && state.liveStatus && state.liveStatus.logAvailable && !state.logReport && !state.liveLogLoadedOnce) {
      state.liveLogLoadedOnce = true;
      loadLiveLogFromBridge(true);
    }
  }

  function getAllNpcs() {
    const modded = [];
    for (const mp of state.modPlugins) {
      for (const npc of mp.npcs) modded.push(npc);
    }
    return [...CATALOG.npcs, ...modded];
  }

  function lookupNpcByPluginAndId(plugin, hexId) {
    const normKey = `${String(plugin || "").toLowerCase()}:${String(hexId || "").toUpperCase().padStart(8, "0")}`;
    if (catalogByTarget.has(normKey)) return catalogByTarget.get(normKey);
    for (const mp of state.modPlugins) {
      for (const npc of mp.npcs) {
        if (`${npc.p.toLowerCase()}:${npc.id.toUpperCase()}` === normKey) return npc;
      }
    }
    return null;
  }

  function suggestNpcForPreset(fileName, meta) {
    return validator.suggestNpcForPreset(fileName, meta, getAllNpcs());
  }

  function applyPriorityPrefix(baseName, priority) {
    const stripped = baseName.replace(/^(00_|zzz_)/i, "");
    const clean = validator.sanitizePackName(stripped || "My_Identity_Pack");
    if (priority === "high") return `00_${clean}`;
    if (priority === "low") return `zzz_${clean}`;
    return clean;
  }

  function getAuthorMeta() {
    return {
      author: state.author,
      version: state.version,
      summary: state.summary,
      dependencyUrls: state.dependencyUrls
    };
  }

  function updateSuggestedPackName() {
    if (state.packNameDirty) return;
    const assigned = state.slots.filter(s => s.validation.ok && s.target);
    let base = "";
    const authorPrefix = state.author.trim() ? `${validator.sanitizePackName(state.author.trim())}_` : "";

    if (assigned.length === 1) {
      const slot = assigned[0];
      const npcPart = slot.target.name || `${slot.target.plugin.replace(/\.(esm|esp|esl)$/i, "")}_${slot.target.localFormId}`;
      const stem = slot.fileName.replace(/\.(json|npc|ref)$/i, "");
      const isHexStem = /^[0-9a-f]{4,8}$/i.test(stem);
      const presetHint = slot.validation.meta.presetName || (isHexStem ? "" : stem);
      let combined = npcPart;
      if (presetHint && !presetHint.toLowerCase().includes(npcPart.toLowerCase())) {
        combined = `${npcPart}_${presetHint}`;
      } else if (presetHint) {
        combined = presetHint;
      }
      base = validator.sanitizePackName(`${authorPrefix}${combined}`);
    } else if (assigned.length > 1) {
      base = validator.sanitizePackName(`${authorPrefix}Starfield_NPC_Pack_${assigned.length}`);
    } else if (state.slots.length === 1 && state.slots[0].validation.ok) {
      const meta = state.slots[0].validation.meta;
      const stem = state.slots[0].fileName.replace(/\.(json|npc|ref)$/i, "");
      const friendly = meta.presetName || (/^[0-9a-f]{4,8}$/i.test(stem) ? "" : stem);
      base = friendly ? validator.sanitizePackName(`${authorPrefix}${friendly}`) : "";
    }

    state.packName = base ? applyPriorityPrefix(base, state.priority) : "";
    const input = $("pack-name");
    if (input && document.activeElement !== input) {
      input.value = state.packName;
    }
  }

  function makeTargetObj(raw) {
    return {
      name: raw.name || raw.n || "",
      plugin: raw.plugin || raw.p,
      localFormId: validator.formatLocalFormId(validator.parseLocalFormId(raw.localFormId || raw.id) || 0),
      sex: raw.sex || raw.s || null,
      race: raw.race !== undefined ? raw.race : "HumanRace",
      group: raw.group || raw.g || "",
      tag: raw.tag || "",
      editorId: raw.editorId || raw.e || "",
      manual: Boolean(raw.manual)
    };
  }

  function isSlotReferenceOutput(slot) {
    return Boolean(slot && (slot.isReferenceOnly || state.distributionMode));
  }

  function getSlotReferenceCheck(slot) {
    return validator.validateReferencePath(slot ? slot.referencePath : "");
  }

  function getSlotPackedItem(slot) {
    const isRef = isSlotReferenceOutput(slot);
    const refCheck = isRef ? getSlotReferenceCheck(slot) : null;
    return {
      sourceFileName: slot.fileName,
      meta: slot.validation.meta,
      inspection: slot.inspection,
      target: slot.target,
      referencePath: (refCheck && refCheck.ok) ? refCheck.path : ""
    };
  }

  function refreshSlotDerived(slot) {
    slot.validation = validator.validatePresetFile(slot.fileName, slot.bytes, CATALOG);
    slot.isReferenceOnly = Boolean(slot.validation.ok && slot.validation.meta && slot.validation.meta.isReference);
    slot.inspection = (slot.validation.ok && !slot.isReferenceOnly) ? editor.inspectPreset(slot.fileName, slot.bytes, CATALOG) : null;
    slot.fixableIssues = slot.validation.ok ? [] : editor.diagnoseFixableIssues(slot.fileName, slot.bytes, slot.validation, CATALOG);
    if (slot.isReferenceOnly) {
      slot.referencePath = slot.validation.meta.referencePath;
    }
    if (slot.validation.ok && !slot.target) {
      slot.suggestedNpc = suggestNpcForPreset(slot.fileName, slot.validation.meta);
    } else if (!slot.validation.ok) {
      slot.suggestedNpc = null;
    }
  }

  function populateSwatchStrip(host, inspection) {
    host.replaceChildren();
    if (!inspection || !inspection.layers) return;
    const tinted = inspection.layers.filter(l => l.color && l.colorMode !== "untinted");
    for (const layer of tinted.slice(0, 6)) {
      host.appendChild(el("span", {
        className: "swatch-dot",
        style: `background:${layer.hex};`,
        title: `${layer.group}: ${layer.hex.toUpperCase()} (${Math.round(layer.intensity * 100)}%)`
      }));
    }
  }

  function syncSlotLiveHeader(slot) {
    const editedPill = document.querySelector(`[data-slot-edited-pill="${slot.id}"]`);
    if (editedPill) {
      editedPill.classList.toggle("hidden", !slot.edited);
      editedPill.title = slot.editLog.join("\n");
    }
    const resetBtn = document.querySelector(`[data-slot-reset-btn="${slot.id}"]`);
    if (resetBtn) {
      resetBtn.classList.toggle("hidden", !slot.edited);
    }
    const swatchStrip = document.querySelector(`[data-slot-swatch-strip="${slot.id}"]`);
    if (swatchStrip && slot.inspection) {
      populateSwatchStrip(swatchStrip, slot.inspection);
    }
  }

  function commitSlotMutation(slot, result, options) {
    const opts = options || {};
    if (!result || !result.ok) {
      if (result && result.error) setToast("err", result.error);
      return false;
    }
    slot.fileName = result.fileName;
    slot.bytes = result.bytes;
    slot.edited = true;
    if (result.summary && slot.editLog[slot.editLog.length - 1] !== result.summary) {
      slot.editLog.push(result.summary);
    }
    refreshSlotDerived(slot);
    state.lastBuilt = null;
    updateSuggestedPackName();

    if (!opts.silentToast && result.summary) {
      setToast("ok", `${slot.fileName}: ${result.summary}.`);
    }
    if (opts.rerenderCards === false) {
      syncSlotLiveHeader(slot);
      renderSidebar();
    } else {
      render();
    }
    return true;
  }

  function resetSlotToOriginal(slot) {
    slot.fileName = slot.originalFileName;
    slot.bytes = slot.originalBytes;
    slot.edited = false;
    slot.editLog = [];
    refreshSlotDerived(slot);
    state.lastBuilt = null;
    updateSuggestedPackName();
    setToast("ok", `Restored original "${slot.fileName}".`);
    render();
  }

  function applySlotQuickFix(slot, fixId) {
    const res = editor.applyQuickFix(slot.fileName, slot.bytes, fixId, CATALOG);
    commitSlotMutation(slot, res, { rerenderCards: true });
  }

  function applyBatchQuickFixes() {
    let fixed = 0;
    for (const slot of state.slots) {
      if (slot.validation.ok || !slot.fixableIssues || slot.fixableIssues.length === 0) continue;
      // Apply up to 3 chained safe fixes (e.g. BOM -> extension -> sync deps)
      let changed = false;
      for (let step = 0; step < 3 && !slot.validation.ok && slot.fixableIssues.length > 0; step++) {
        const res = editor.applyQuickFix(slot.fileName, slot.bytes, slot.fixableIssues[0].id, CATALOG);
        if (!res.ok) break;
        slot.fileName = res.fileName;
        slot.bytes = res.bytes;
        slot.edited = true;
        if (res.summary && slot.editLog[slot.editLog.length - 1] !== res.summary) {
          slot.editLog.push(res.summary);
        }
        refreshSlotDerived(slot);
        changed = true;
      }
      if (changed) fixed++;
    }
    if (fixed > 0) {
      state.lastBuilt = null;
      updateSuggestedPackName();
      setToast("ok", `Applied 1-click fixes to ${fixed} preset${fixed === 1 ? "" : "s"}.`);
      render();
    }
  }

  function applyBatchZeroSliderStrip() {
    let stripped = 0;
    for (const slot of state.slots) {
      const ex = slot.inspection && slot.inspection.extraSliders;
      if (!ex || ex.zeroIds.length === 0 || ex.nonZero.length > 0) continue;
      const res = editor.stripExtraFaceSliders(slot.fileName, slot.bytes, CATALOG, { onlyZero: true });
      if (res.ok) {
        slot.fileName = res.fileName;
        slot.bytes = res.bytes;
        slot.edited = true;
        if (res.summary) slot.editLog.push(res.summary);
        refreshSlotDerived(slot);
        stripped++;
      }
    }
    if (stripped > 0) {
      state.lastBuilt = null;
      updateSuggestedPackName();
      setToast("ok", `Stripped unused (0-value) extra face sliders from ${stripped} preset${stripped === 1 ? "" : "s"}.`);
      render();
    }
  }

  function addPresetSlot(fileName, bytes, sourceArchive, packInfo, charGenRefPath) {
    const validation = validator.validatePresetFile(fileName, bytes, CATALOG);
    const isReferenceOnly = Boolean(validation.ok && validation.meta && validation.meta.isReference);
    let preTarget = null;
    if (validation.ok && packInfo) {
      const known = lookupNpcByPluginAndId(packInfo.plugin, packInfo.localFormId);
      if (known) {
        preTarget = makeTargetObj(known);
      } else {
        preTarget = makeTargetObj({
          name: "",
          plugin: packInfo.plugin,
          localFormId: packInfo.localFormId,
          sex: null,
          race: null,
          tag: "Loaded from pack",
          manual: true
        });
      }
    }

    const defaultRefPath = isReferenceOnly
      ? validation.meta.referencePath
      : (charGenRefPath || (/\.(json|npc)$/i.test(fileName) ? fileName : ""));

    const slot = {
      id: state.nextId++,
      fileName,
      originalFileName: fileName,
      sourceArchive: sourceArchive || null,
      sourcePackName: (packInfo && packInfo.packName) ? packInfo.packName : "",
      pickedOverPack: "",
      isReferenceOnly,
      referencePath: defaultRefPath,
      referenceDetected: Boolean(charGenRefPath),
      bytes,
      originalBytes: bytes,
      edited: false,
      editLog: [],
      validation,
      inspection: (validation.ok && !isReferenceOnly) ? editor.inspectPreset(fileName, bytes, CATALOG) : null,
      fixableIssues: validation.ok ? [] : editor.diagnoseFixableIssues(fileName, bytes, validation, CATALOG),
      target: preTarget,
      pickerOpen: !preTarget,
      expandedInCompact: false,
      inspectorOpen: false,
      inspectorTab: "overview",
      query: "",
      tab: "all",
      showOppositeSex: false,
      manualPlugin: packInfo ? packInfo.plugin : "Starfield.esm",
      manualFormId: packInfo ? packInfo.localFormId : "",
      advancedOpen: false,
      suggestedNpc: (!preTarget && validation.ok) ? suggestNpcForPreset(fileName, validation.meta) : null
    };
    state.slots.push(slot);

    if (packInfo && packInfo.packName && !state.packNameDirty && !state.packName) {
      state.packName = packInfo.packName;
      state.packNameDirty = true;
      if (/^00_/i.test(packInfo.packName)) state.priority = "high";
      else if (/^zzz_/i.test(packInfo.packName)) state.priority = "low";
      else state.priority = "normal";
    }
    updateSuggestedPackName();
  }

  async function handleDroppedFiles(fileList) {
    const files = Array.from(fileList || []);
    if (files.length === 0) return;

    // If user dropped a single OSF Identity.log onto the main page, switch straight to Log Inspector!
    if (files.length === 1 && files[0].name.toLowerCase().endsWith(".log")) {
      await loadLogFile(files[0]);
      switchView("log");
      return;
    }

    let addedPresets = 0;
    let reloadedPackCount = 0;
    let reloadedPackName = "";
    const reloadedPackNames = new Set();
    let reloadedFomod = false;
    let scannedPlugins = 0;
    let lastScannedName = "";
    const errors = [];
    const warnings = [];

    const stringsFiles = new Map();
    for (const f of files) {
      if (f.name.toLowerCase().endsWith(".strings")) {
        try {
          const buf = await f.arrayBuffer();
          const stem = f.name.replace(/_[a-z]{2}\.strings$/i, "").replace(/\.strings$/i, "").toLowerCase();
          stringsFiles.set(stem, esm.parseStringsFile(buf));
        } catch (e) {
          errors.push(`Could not read ${f.name}: ${e.message}`);
        }
      }
    }

    for (const f of files) {
      const lower = f.name.toLowerCase();
      if (lower.endsWith(".strings")) continue;

      // Ignore README.txt / metadata / macOS junk files when opening a whole pack folder via webkitdirectory
      if (f.webkitRelativePath) {
        const relNorm = f.webkitRelativePath.replace(/\\/g, "/");
        if (relNorm.includes("__MACOSX/") ||
            lower === "manifest.json" || lower === "package.json" || lower === "metadata.json") {
          continue;
        }
        if (!lower.endsWith(".json") && !lower.endsWith(".npc") && !lower.endsWith(".ref") &&
            !lower.endsWith(".esm") && !lower.endsWith(".esp") && !lower.endsWith(".esl") && !lower.endsWith(".zip")) {
          continue;
        }
      }

      if (lower.endsWith(".7z") || lower.endsWith(".rar")) {
        warnings.push(`"${f.name}" is a ${lower.endsWith(".7z") ? ".7z" : ".rar"} archive. Browsers can't extract it directly — extract with 7-Zip (or drag it onto OSF-Identity-Pack-Maker.cmd) and drop the .json/.npc inside.`);
        continue;
      }

      if (lower.endsWith(".esm") || lower.endsWith(".esp") || lower.endsWith(".esl")) {
        try {
          const buf = await f.arrayBuffer();
          const stem = f.name.replace(/\.(esm|esp|esl)$/i, "").toLowerCase();
          const scanned = await esm.scanPluginBuffer(f.name, buf, { stringsMap: stringsFiles.get(stem) || null });
          addScannedPlugin(scanned);
          scannedPlugins++;
          lastScannedName = scanned.plugin;
        } catch (e) {
          errors.push(e.message);
        }
        continue;
      }

      if (lower.endsWith(".zip")) {
        try {
          const buf = await f.arrayBuffer();
          const archive = await zip.extractPackArchive(buf);
          const members = archive.presets;
          if (members.length === 0) {
            errors.push(`No .json, .npc, or .ref preset files found inside "${f.name}".`);
          } else {
            if (archive.hasFomod) {
              reloadedFomod = true;
            }
            for (const m of members) {
              addPresetSlot(m.fileName, m.bytes, f.name, m.packInfo, m.charGenRefPath);
              addedPresets++;
              if (m.packInfo) {
                reloadedPackCount++;
                reloadedPackName = m.packInfo.packName;
                reloadedPackNames.add(m.packInfo.packName);
              }
            }
          }
        } catch (e) {
          errors.push(`Could not open "${f.name}": ${e.message}`);
        }
        continue;
      }

      try {
        const bytes = new Uint8Array(await f.arrayBuffer());
        const relPackInfo = f.webkitRelativePath ? zip.parseIdentityPackEntryPath(f.webkitRelativePath) : null;
        const relCharGenPath = f.webkitRelativePath ? zip.parseCharGenPresetEntryPath(f.webkitRelativePath) : null;
        addPresetSlot(f.name, bytes, null, relPackInfo, relCharGenPath);
        addedPresets++;
        if (relPackInfo) {
          reloadedPackCount++;
          reloadedPackName = relPackInfo.packName;
          reloadedPackNames.add(relPackInfo.packName);
        }
      } catch (e) {
        errors.push(`Could not read "${f.name}": ${e.message}`);
      }
    }

    if (reloadedFomod && state.slots.length >= 2) {
      state.includeFomod = true;
    }

    if (errors.length > 0) {
      setToast("err", errors[0]);
    } else if (warnings.length > 0) {
      setToast("warn", warnings[0]);
    } else if (reloadedPackNames.size >= 2) {
      const names = [...reloadedPackNames].sort(mixer.comparePackIdOrdinal);
      setToast("ok", `Loaded ${names.length} packs (${names.join(", ")}) with ${reloadedPackCount} pre-assigned presets — resolve any overlapping NPCs below.`);
    } else if (reloadedPackCount > 0) {
      setToast("ok", `Reopened existing ${reloadedFomod ? "FOMOD " : ""}pack "${reloadedPackName}" (${reloadedPackCount} pre-assigned preset${reloadedPackCount === 1 ? "" : "s"}). Edit and re-download anytime.`);
    } else if (addedPresets > 0 && scannedPlugins > 0) {
      setToast("ok", `Loaded ${addedPresets} preset(s) and scanned ${scannedPlugins} target plugin(s).`);
    } else if (addedPresets > 0) {
      setToast("ok", addedPresets === 1 ? "Preset loaded and validated." : `Loaded ${addedPresets} presets.`);
    } else if (scannedPlugins > 0) {
      const total = state.modPlugins.reduce((acc, p) => acc + p.npcs.length, 0);
      setToast("ok", `Scanned "${lastScannedName}" as a target NPC source (${total} modded NPCs added to picker). Note: OSF Identity packs use CharGenMenu .json or CK .npc presets, not .esm replacers.`);
    }

    state.lastBuilt = null;
    render();
  }

  function addScannedPlugin(scanned) {
    const idx = state.modPlugins.findIndex(p => p.plugin.toLowerCase() === scanned.plugin.toLowerCase());
    if (idx >= 0) state.modPlugins[idx] = scanned;
    else state.modPlugins.push(scanned);
    for (const slot of state.slots) {
      if (slot.validation.ok && !slot.target && !slot.suggestedNpc) {
        slot.suggestedNpc = suggestNpcForPreset(slot.fileName, slot.validation.meta);
      }
    }
  }

  function assignTarget(slot, targetObj) {
    slot.target = makeTargetObj(targetObj);
    slot.pickerOpen = false;
    state.lastBuilt = null;
    updateSuggestedPackName();
    render();
  }

  function autoMatchAllDetected() {
    const used = new Set();
    for (const s of state.slots) {
      if (s.target) {
        used.add(`${validator.foldAscii(s.target.plugin)}:${s.target.localFormId}`);
      }
    }
    let matched = 0;
    for (const s of state.slots) {
      if (!s.validation.ok || s.target || !s.suggestedNpc) continue;
      const key = `${validator.foldAscii(s.suggestedNpc.p)}:${s.suggestedNpc.id}`;
      if (used.has(key)) continue;
      s.target = makeTargetObj(s.suggestedNpc);
      s.pickerOpen = false;
      used.add(key);
      matched++;
    }
    if (matched > 0) {
      state.lastBuilt = null;
      updateSuggestedPackName();
      setToast("ok", `Auto-matched ${matched} preset${matched === 1 ? "" : "s"} to detected NPCs.`);
      render();
    }
  }

  function getDuplicateTargetKeys() {
    const counts = new Map();
    for (const s of state.slots) {
      if (!s.target) continue;
      const fid = validator.parseLocalFormId(s.target.localFormId);
      if (fid === null) continue;
      const key = `${validator.foldAscii(s.target.plugin)}:${fid}`;
      counts.set(key, (counts.get(key) || 0) + 1);
    }
    const dups = new Set();
    for (const [k, c] of counts.entries()) {
      if (c > 1) dups.add(k);
    }
    return dups;
  }

  function evaluatePackState() {
    const duplicateKeys = getDuplicateTargetKeys();
    const packCheck = validator.validatePackName(state.packName);
    const validSlots = [];
    let hasInvalidPreset = false;
    let hasInvalidRef = false;
    let hasUnassigned = false;
    let hasCompatError = false;

    for (const s of state.slots) {
      if (!s.validation.ok) {
        hasInvalidPreset = true;
        continue;
      }
      if (isSlotReferenceOutput(s) && !getSlotReferenceCheck(s).ok) {
        hasInvalidRef = true;
        continue;
      }
      if (!s.target) {
        hasUnassigned = true;
        continue;
      }
      const compat = validator.checkTargetCompatibility(s.validation.meta, s.target);
      if (!compat.ok) {
        hasCompatError = true;
        continue;
      }
      validSlots.push(s);
    }

    const ready = (
      state.slots.length > 0 &&
      !hasInvalidPreset &&
      !hasInvalidRef &&
      !hasUnassigned &&
      !hasCompatError &&
      duplicateKeys.size === 0 &&
      packCheck.ok &&
      validSlots.length > 0
    );

    return {
      ready,
      validSlots,
      duplicateKeys,
      packCheck,
      hasInvalidPreset,
      hasInvalidRef,
      hasUnassigned,
      hasCompatError
    };
  }

  function buildArchiveEntries(packName, slots, options) {
    const opts = options || {};
    const useFomod = slots.length >= 2 && (opts.includeFomod !== undefined ? Boolean(opts.includeFomod) : state.includeFomod);
    const useDist = opts.distributionMode !== undefined ? Boolean(opts.distributionMode) : state.distributionMode;
    const entries = [];
    const packedItems = [];
    for (const s of slots) {
      const fid = validator.formatLocalFormId(validator.parseLocalFormId(s.target.localFormId));
      const asRef = Boolean(s.isReferenceOnly || useDist);
      let refPath = "";
      if (asRef) {
        const refCheck = getSlotReferenceCheck(s);
        if (!refCheck.ok) {
          throw new Error(refCheck.error);
        }
        refPath = refCheck.path;
        entries.push({
          name: `SFSE/Plugins/OSF/Identity/Packs/${packName}/${s.target.plugin}/${fid}.ref`,
          data: `${refPath}\n`
        });
      } else {
        const ext = s.validation.meta.format;
        entries.push({
          name: `SFSE/Plugins/OSF/Identity/Packs/${packName}/${s.target.plugin}/${fid}.${ext}`,
          data: s.bytes
        });
      }
      packedItems.push({
        sourceFileName: s.fileName,
        meta: s.validation.meta,
        inspection: s.inspection,
        target: s.target,
        referencePath: refPath
      });
    }
    const readme = validator.buildPackReadme(
      packName,
      packedItems,
      { ...getAuthorMeta(), includeFomod: useFomod }
    );
    entries.push({
      name: `SFSE/Plugins/OSF/Identity/Packs/${packName}/README.txt`,
      data: readme
    });
    if (useFomod) {
      for (const ff of fomod.buildFomodFiles(packName, packedItems, getAuthorMeta())) {
        entries.push(ff);
      }
    }
    return entries;
  }

  function buildCurrentBbcode(evalState) {
    if (!evalState.ready) return "";
    const useFomod = state.includeFomod && evalState.validSlots.length >= 2;
    return validator.buildNexusBbcode(
      state.packName,
      evalState.validSlots.map(getSlotPackedItem),
      { ...getAuthorMeta(), includeFomod: useFomod }
    );
  }

  async function copyBbcode() {
    const evalState = evaluatePackState();
    const bbcode = buildCurrentBbcode(evalState);
    if (!bbcode) return;
    try {
      if (navigator.clipboard && navigator.clipboard.writeText) {
        await navigator.clipboard.writeText(bbcode);
        setToast("ok", "Copied Nexus BBCode to clipboard — ready to paste into your Nexus description.");
      } else {
        $("bbcode-details").open = true;
        setToast("ok", "Opened Nexus BBCode preview below so you can copy it.");
      }
    } catch (_e) {
      $("bbcode-details").open = true;
      setToast("ok", "Opened Nexus BBCode preview below so you can copy it.");
    }
  }

  async function downloadPack() {
    const evalState = evaluatePackState();
    if (!evalState.ready || state.busy) return;

    state.busy = true;
    renderSidebar();
    try {
      const entries = buildArchiveEntries(state.packName, evalState.validSlots);
      const zipBytes = await zip.createZip(entries);
      const fileName = `${state.packName}.zip`;
      const blob = new Blob([zipBytes], { type: "application/zip" });
      const url = URL.createObjectURL(blob);
      const a = document.createElement("a");
      a.href = url;
      a.download = fileName;
      document.body.appendChild(a);
      a.click();
      a.remove();
      setTimeout(() => URL.revokeObjectURL(url), 10000);

      const useFomod = state.includeFomod && evalState.validSlots.length >= 2;
      state.lastBuilt = {
        fileName,
        packName: state.packName,
        byteSize: zipBytes.byteLength,
        entryCount: entries.length,
        npcCount: evalState.validSlots.length,
        includeFomod: useFomod
      };
      setToast("ok", `Downloaded ${fileName} (${formatBytes(zipBytes.byteLength)})${useFomod ? " with FOMOD installer" : ""} — ready for MO2, Vortex, or Nexus upload.`);
    } catch (e) {
      setToast("err", `Could not create ZIP: ${e.message}`);
    } finally {
      state.busy = false;
      render();
    }
  }

  function formatBytes(n) {
    if (n < 1024) return `${n} B`;
    if (n < 1024 * 1024) return `${(n / 1024).toFixed(1)} KB`;
    return `${(n / (1024 * 1024)).toFixed(2)} MB`;
  }

  function renderToast() {
    const host = $("toast-host");
    host.replaceChildren();
    if (!state.toast) return;
    host.appendChild(
      el("div", { className: `toast ${state.toast.kind}`, role: "status" },
        el("span", { text: state.toast.message }),
        el("button", {
          type: "button",
          className: "btn btn-sm btn-ghost",
          "aria-label": "Dismiss message",
          onClick: () => setToast(null, null)
        }, "×")
      )
    );
  }

  function renderBatchBar() {
    const host = $("batch-bar-host");
    host.replaceChildren();
    const matchable = state.slots.filter(s => s.validation.ok && !s.target && s.suggestedNpc);
    if (matchable.length >= 2) {
      host.appendChild(
        el("div", { className: "batch-bar" },
          el("span", null,
            el("strong", { text: `${matchable.length} presets` }),
            " matched NPC names automatically."
          ),
          el("button", {
            type: "button",
            id: "auto-match-all-btn",
            className: "btn btn-sm btn-primary",
            onClick: autoMatchAllDetected
          }, `Auto-match ${matchable.length} detected NPCs`)
        )
      );
    }

    const fixableSlots = state.slots.filter(s => !s.validation.ok && s.fixableIssues && s.fixableIssues.length > 0);
    if (fixableSlots.length >= 2) {
      host.appendChild(
        el("div", { className: "batch-bar" },
          el("span", null,
            el("strong", { text: `${fixableSlots.length} presets` }),
            " have safe 1-click fixable blockers."
          ),
          el("button", {
            type: "button",
            id: "batch-fix-all-btn",
            className: "btn btn-sm btn-primary",
            onClick: applyBatchQuickFixes
          }, `Fix all ${fixableSlots.length} issues`)
        )
      );
    }

    const zeroOnlySliderSlots = state.slots.filter(s => {
      const ex = s.inspection && s.inspection.extraSliders;
      return ex && ex.zeroIds.length > 0 && ex.nonZero.length === 0;
    });
    if (zeroOnlySliderSlots.length >= 2) {
      host.appendChild(
        el("div", { className: "batch-bar" },
          el("span", null,
            el("strong", { text: `${zeroOnlySliderSlots.length} presets` }),
            " have unused (0-value) extra face sliders."
          ),
          el("button", {
            type: "button",
            id: "batch-strip-zero-sliders-btn",
            className: "btn btn-sm",
            onClick: applyBatchZeroSliderStrip
          }, "Strip unused sliders (lossless)")
        )
      );
    }
  }

  function filterNpcsForSlot(slot) {
    const meta = slot.validation.meta;
    const all = getAllNpcs();
    const q = slot.query.trim().toLowerCase();

    return all.filter(npc => {
      if (!slot.showOppositeSex && meta && meta.sex && npc.s !== meta.sex) return false;
      if (slot.tab === "companions" && npc.g !== "companion" && npc.g !== "constellation" && npc.g !== "crew") return false;
      if (slot.tab === "starfield" && npc.p !== "Starfield.esm") return false;
      if (slot.tab === "shattered" && npc.p !== "ShatteredSpace.esm") return false;
      if (slot.tab === "trackers" && npc.p !== "SFBGS003.esm") return false;
      if (slot.tab === "updates" && npc.p !== "SFBGS00D.esm" && npc.p !== "SFBGS050.esm") return false;
      if (slot.tab === "mods" && npc.g !== "mod") return false;
      if (!q) return true;
      return (
        npc.n.toLowerCase().includes(q) ||
        npc.tag.toLowerCase().includes(q) ||
        npc.p.toLowerCase().includes(q) ||
        (npc.e && npc.e.toLowerCase().includes(q)) ||
        npc.id.toLowerCase().includes(q)
      );
    });
  }

  function populateNpcList(listBox, slot) {
    const meta = slot.validation.meta;
    const matches = filterNpcsForSlot(slot);
    const visibleLimit = 80;
    const shown = matches.slice(0, visibleLimit);

    listBox.replaceChildren();
    if (shown.length === 0) {
      listBox.appendChild(el("div", { className: "npc-empty" },
        slot.tab === "mods"
          ? "No matching modded NPCs. Drop a .esm, .esp, or .esl file below to scan it."
          : "No matching NPCs found. Try another spelling, toggle opposite sex, or scan a modded plugin."
      ));
      return;
    }

    for (const npc of shown) {
      const sexMismatch = meta && meta.sex && npc.s !== meta.sex;
      const showEdid = duplicateNames.has(npc.n.toLowerCase()) || npc.g === "mod";
      const subParts = [GROUP_LABEL[npc.g] || "NPC", npc.tag];
      if (showEdid && npc.e) subParts.push(npc.e);
      if (npc.override) subParts.push("master override");

      listBox.appendChild(
        el("button", {
          type: "button",
          className: `npc-row${sexMismatch ? " mismatch" : ""}`,
          onClick: () => assignTarget(slot, npc)
        },
          el("div", { className: "npc-row-main" },
            el("div", { className: "npc-row-name", text: npc.n }),
            el("div", { className: "npc-row-sub", text: subParts.join(" · ") })
          ),
          el("div", { className: "npc-row-right" },
            el("span", { className: `pill${sexMismatch ? " err" : ""}`, text: npc.s === "F" ? "Female" : "Male" }),
            npc.p !== "Starfield.esm" ? el("span", { className: "pill accent", text: npc.p.replace(/\.esm$/i, "") }) : null
          )
        )
      );
    }
    if (matches.length > visibleLimit) {
      listBox.appendChild(el("div", { className: "npc-empty", text: `Showing ${visibleLimit} of ${matches.length} matches — keep typing to narrow down.` }));
    }
  }

  function renderNpcPicker(slot) {
    const meta = slot.validation.meta;
    const preferredTargets = (meta && meta.sex && QUICK_PICK_TARGETS[meta.sex]) || QUICK_PICK_TARGETS.F;
    const quickNpcs = preferredTargets
      .map(([plugin, id]) => catalogByTarget.get(`${plugin.toLowerCase()}:${id.toUpperCase()}`))
      .filter(Boolean);

    const tabs = [
      { id: "all", label: "All NPCs" },
      { id: "companions", label: "Companions & Crew" },
      { id: "starfield", label: "Starfield" },
      { id: "shattered", label: "Shattered Space" },
      { id: "trackers", label: "Trackers" },
      { id: "updates", label: "Updates & Creations" }
    ];
    if (state.modPlugins.length > 0) {
      tabs.push({ id: "mods", label: `Mod Plugins (${state.modPlugins.reduce((a, b) => a + b.npcs.length, 0)})` });
    }

    const listBox = el("div", { className: "npc-list", role: "listbox", "aria-label": "Choose target NPC" });
    populateNpcList(listBox, slot);

    const searchInput = el("input", {
      type: "search",
      className: "input",
      placeholder: `Search ${CATALOG.npcs.length + state.modPlugins.reduce((a, b) => a + b.npcs.length, 0)} NPCs by name, city, or faction...`,
      value: slot.query,
      "aria-label": "Search NPCs",
      onInput: e => {
        slot.query = e.target.value;
        populateNpcList(listBox, slot);
      }
    });
    searchInput.dataset.slotSearch = String(slot.id);

    const manualPluginInput = el("input", {
      type: "text",
      className: "input",
      placeholder: "ExampleMod.esm",
      value: slot.manualPlugin,
      onInput: e => { slot.manualPlugin = e.target.value; }
    });
    const manualIdInput = el("input", {
      type: "text",
      className: "input",
      placeholder: "00005983",
      value: slot.manualFormId,
      onInput: e => { slot.manualFormId = e.target.value; }
    });

    return el("div", { className: "target-box" },
      el("div", { className: "picker-label" },
        el("span", { text: "Who should wear this appearance?" }),
        slot.target ? el("button", {
          type: "button",
          className: "btn btn-sm btn-ghost",
          onClick: () => { slot.pickerOpen = false; renderSlots(); }
        }, "Cancel") : null
      ),
      el("div", { className: "quick-chips" },
        ...quickNpcs.map(npc =>
          el("button", {
            type: "button",
            className: "chip",
            onClick: () => assignTarget(slot, npc)
          }, npc.n)
        )
      ),
      el("div", { className: "search-bar" }, searchInput),
      el("div", { className: "filter-tabs" },
        ...tabs.map(t =>
          el("button", {
            type: "button",
            className: `tab-btn${slot.tab === t.id ? " active" : ""}`,
            onClick: () => { slot.tab = t.id; renderSlots(); }
          }, t.label)
        )
      ),
      listBox,
      el("div", { className: "picker-tools" },
        el("label", { className: "toggle-label" },
          el("input", {
            type: "checkbox",
            checked: slot.showOppositeSex,
            onChange: e => { slot.showOppositeSex = e.target.checked; renderSlots(); }
          }),
          "Show opposite-sex NPCs"
        ),
        el("button", {
          type: "button",
          className: "btn btn-sm",
          onClick: () => $("plugin-input").click()
        }, "Scan modded .esm / .esp / .esl…")
      ),
      el("details", {
        className: "advanced",
        open: slot.advancedOpen,
        onToggle: e => { slot.advancedOpen = e.target.open; }
      },
        el("summary", { text: "Advanced: enter plugin & FormID manually" }),
        el("div", { className: "manual-grid" },
          el("div", { className: "field" },
            el("label", { text: "Owning plugin (.esm / .esp / .esl)" }),
            manualPluginInput
          ),
          el("div", { className: "field" },
            el("label", { text: "Plugin-local hex FormID (no 0x)" }),
            manualIdInput
          ),
          el("button", {
            type: "button",
            className: "btn",
            onClick: () => {
              const plugin = slot.manualPlugin.trim();
              const rawId = slot.manualFormId.trim().replace(/^0x/i, "");
              if (!validator.isPluginName(plugin)) {
                setToast("err", "Plugin filename must end in .esm, .esp, or .esl.");
                return;
              }
              const parsed = validator.parseLocalFormId(rawId);
              if (parsed === null || parsed === 0) {
                setToast("err", "Plugin-local FormID must be 1–8 hex digits between 00000001 and 00FFFFFF.");
                return;
              }
              const formatted = validator.formatLocalFormId(parsed);
              const known = lookupNpcByPluginAndId(plugin, formatted);
              if (known) {
                assignTarget(slot, known);
                return;
              }
              assignTarget(slot, {
                name: "",
                plugin,
                localFormId: formatted,
                sex: null,
                race: null,
                tag: "Manual target",
                manual: true
              });
            }
          }, "Use Target")
        )
      )
    );
  }

  function renderInspectorOverview(slot, ins) {
    const s = ins.summary;
    const facts = [
      ["Skin Tone", String(s.skinTone)],
      ["Hair Color", s.hairColor || "Default"],
      ["Eye Color", s.eyeColor || "Default"],
      ["Eyebrows", s.eyebrowColor || "Default"],
      ["Jewelry", s.jewelryColor || "Default"],
      ["Teeth", s.teeth || "Default"],
      ["Face Sculpt", `${s.shapeBlendCount} blends · ${s.additionalSliderCount} sliders`]
    ];
    if (s.facialHairColor) {
      facts.splice(4, 0, ["Facial Hair", s.facialHairColor]);
    }

    const weightKeys = [
      ["thin", "Thin"],
      ["muscular", "Muscular"],
      ["heavy", "Heavy"]
    ];
    const weightGrid = el("div", { className: "slider-grid" },
      ...weightKeys.map(([key, label]) => {
        const valSpan = el("span", { className: "slider-val", text: ins.weight[key].toFixed(2) });
        const range = el("input", {
          type: "range",
          className: "range-input",
          min: "0",
          max: "1",
          step: "0.01",
          value: String(ins.weight[key]),
          "aria-label": `${label} body weight`,
          "data-weight-key": key,
          onInput: e => {
            const v = Number(e.target.value);
            valSpan.textContent = v.toFixed(2);
            const res = editor.updateBodyWeights(slot.fileName, slot.bytes, CATALOG, { [key]: v });
            commitSlotMutation(slot, res, { rerenderCards: false, silentToast: true });
          }
        });
        return el("div", { className: "slider-row" },
          el("span", { className: "slider-label", text: label }),
          range,
          valSpan
        );
      })
    );

    let regionsNode;
    if (ins.bodyMorphs.length === 5) {
      const currentRegions = ins.bodyMorphs.slice();
      regionsNode = el("div", { className: "inspector-section" },
        el("div", { className: "inspector-section-head" },
          el("span", { text: "Body Morph Regions (5)" }),
          el("button", {
            type: "button",
            className: "btn btn-sm btn-ghost",
            "data-body-regions-action": "clear",
            onClick: () => {
              const res = editor.updateBodyMorphRegions(slot.fileName, slot.bytes, CATALOG, []);
              commitSlotMutation(slot, res, { rerenderCards: true });
            }
          }, "Clear (reset to neutral)")
        ),
        el("div", { className: "slider-grid" },
          ...currentRegions.map((val, idx) => {
            const valSpan = el("span", { className: "slider-val", text: val.toFixed(2) });
            const range = el("input", {
              type: "range",
              className: "range-input",
              min: "-1",
              max: "1",
              step: "0.01",
              value: String(val),
              "aria-label": `Body morph region ${idx + 1}`,
              "data-body-region-idx": String(idx),
              onInput: e => {
                const v = Number(e.target.value);
                currentRegions[idx] = v;
                valSpan.textContent = v.toFixed(2);
                const res = editor.updateBodyMorphRegions(slot.fileName, slot.bytes, CATALOG, currentRegions);
                commitSlotMutation(slot, res, { rerenderCards: false, silentToast: true });
              }
            });
            return el("div", { className: "slider-row" },
              el("span", { className: "slider-label", text: `Region ${idx + 1}` }),
              range,
              valSpan
            );
          })
        )
      );
    } else {
      regionsNode = el("div", { className: "inspector-section" },
        el("div", { className: "inspector-section-head" },
          el("span", { text: "Body Morph Regions" }),
          el("button", {
            type: "button",
            className: "btn btn-sm",
            "data-body-regions-action": "init",
            onClick: () => {
              const res = editor.updateBodyMorphRegions(slot.fileName, slot.bytes, CATALOG, [0, 0, 0, 0, 0]);
              commitSlotMutation(slot, res, { rerenderCards: true });
            }
          }, "Add 5 neutral regions")
        ),
        el("p", { className: "inspector-note", text: "Omitted in this preset — target NPC body region sliders will reset to neutral." })
      );
    }

    return el("div", null,
      el("div", { className: "fact-grid" },
        ...facts.map(([label, val]) =>
          el("div", { className: "fact-item" },
            el("div", { className: "fact-label", text: label }),
            el("div", { className: "fact-value", text: val })
          )
        )
      ),
      el("div", { className: "inspector-section" },
        el("div", { className: "inspector-section-head" },
          el("span", { text: "Body Weight Triangle" }),
          el("button", {
            type: "button",
            className: "btn btn-sm btn-ghost",
            "data-weight-reset": "neutral",
            onClick: () => {
              const res = editor.updateBodyWeights(slot.fileName, slot.bytes, CATALOG, { thin: 0, muscular: 0, heavy: 0 });
              commitSlotMutation(slot, res, { rerenderCards: true });
            }
          }, "Reset neutral")
        ),
        weightGrid
      ),
      regionsNode
    );
  }

  function renderInspectorLayers(slot, ins) {
    if (!ins.layers || ins.layers.length === 0) {
      return el("div", { className: "inspector-empty", text: "No face makeup, scar, freckle, or complexion layers in this preset." });
    }

    const rows = ins.layers.map(layer => {
      const swatch = el("span", {
        className: `color-swatch-box${layer.colorMode === "untinted" || !layer.color ? " untinted" : ""}`,
        style: layer.color && layer.colorMode !== "untinted" ? `background:${layer.hex};` : null,
        title: layer.color && layer.colorMode !== "untinted"
          ? `${layer.hex.toUpperCase()} (roughness ${layer.color.a}/255)`
          : (layer.colorMode === "named" ? `Named tint: ${layer.modulationValue}` : "Untinted layer")
      });

      const badges = [];
      if (layer.textureStatus === "custom") {
        badges.push(el("span", { className: "pill warn", text: "Custom texture", title: layer.texture }));
      } else if (layer.textureStatus === "dlc" && layer.texturePlugin) {
        badges.push(el("span", { className: "pill accent", text: layer.texturePlugin, title: layer.texture }));
      }
      if (layer.colorMode === "named") {
        badges.push(el("span", { className: "pill", text: `Tint: ${layer.modulationValue}` }));
      } else if (layer.colorMode === "custom") {
        badges.push(el("span", { className: "pill accent", text: "Custom RGB" }));
      }

      const subText = layer.textureFile
        ? `${layer.name} · ${layer.textureFile}`
        : (layer.name || "Face layer");

      const controls = [];

      if (layer.color && layer.colorMode !== "untinted") {
        const hexLabel = el("code", { style: "font-size:11.5px;color:var(--steel);", text: layer.hex.toUpperCase() });
        const picker = el("input", {
          type: "color",
          className: "color-picker",
          value: layer.hex,
          "aria-label": `${layer.group} tint color`,
          "data-layer-color": String(layer.index),
          onInput: e => {
            const hex = e.target.value;
            swatch.style.background = hex;
            hexLabel.textContent = hex.toUpperCase();
            const res = editor.updateFaceLayer(slot.fileName, slot.bytes, CATALOG, layer.index, { hex });
            commitSlotMutation(slot, res, { rerenderCards: false, silentToast: true });
          }
        });
        const roughInput = el("input", {
          type: "number",
          className: "rough-input",
          min: "0",
          max: "255",
          step: "1",
          value: String(layer.color.a),
          "aria-label": `${layer.group} roughness (0 to 255)`,
          title: "Roughness byte (0–255). Values 13–242 override finish; 0 or 255 uses default finish.",
          "data-layer-rough": String(layer.index),
          onInput: e => {
            if (e.target.value === "") return;
            const n = Number(e.target.value);
            if (!Number.isFinite(n)) return;
            const clamped = Math.max(0, Math.min(255, Math.round(n)));
            const res = editor.updateFaceLayer(slot.fileName, slot.bytes, CATALOG, layer.index, { a: clamped });
            commitSlotMutation(slot, res, { rerenderCards: false, silentToast: true });
          },
          onChange: e => {
            const clamped = Math.max(0, Math.min(255, Math.round(Number(e.target.value) || 0)));
            e.target.value = String(clamped);
            const res = editor.updateFaceLayer(slot.fileName, slot.bytes, CATALOG, layer.index, { a: clamped });
            commitSlotMutation(slot, res, { rerenderCards: false, silentToast: true });
          }
        });
        controls.push(
          el("label", { className: "color-control" }, picker, hexLabel),
          el("label", { className: "rough-control" }, "Rough", roughInput)
        );
        if (ins.format === "npc") {
          controls.push(el("button", {
            type: "button",
            className: "btn btn-sm btn-ghost",
            "data-layer-clear-rgb": String(layer.index),
            onClick: () => {
              const res = editor.updateFaceLayer(slot.fileName, slot.bytes, CATALOG, layer.index, { clearCustomColor: true });
              commitSlotMutation(slot, res, { rerenderCards: true });
            }
          }, layer.modulationValue ? `Use ${layer.modulationValue}` : "Clear RGB"));
        }
      } else if (ins.format === "npc") {
        controls.push(el("button", {
          type: "button",
          className: "btn btn-sm",
          "data-layer-enable-rgb": String(layer.index),
          onClick: () => {
            const res = editor.updateFaceLayer(slot.fileName, slot.bytes, CATALOG, layer.index, { enableCustomColor: true });
            commitSlotMutation(slot, res, { rerenderCards: true });
          }
        }, "Custom RGB…"));
      } else {
        controls.push(
          el("span", { style: "font-size:11.6px;color:var(--muted);", text: "Color map (untinted)" }),
          el("button", {
            type: "button",
            className: "btn btn-sm btn-ghost",
            "data-layer-enable-rgb": String(layer.index),
            onClick: () => {
              const res = editor.updateFaceLayer(slot.fileName, slot.bytes, CATALOG, layer.index, { hex: "#b4463c", a: 255 });
              commitSlotMutation(slot, res, { rerenderCards: true });
            }
          }, "Add tint")
        );
      }

      const scale = layer.intensityScale;
      const formatReadout = steps => `${Math.round((steps / scale) * 100)}% (${steps}/${scale})`;
      const readout = el("span", { className: "intensity-readout", text: formatReadout(layer.packedIntensity) });
      const intensitySlider = el("input", {
        type: "range",
        className: "range-input",
        min: "0",
        max: String(scale),
        step: "1",
        value: String(layer.packedIntensity),
        "aria-label": `${layer.group} intensity`,
        "data-layer-intensity": String(layer.index),
        onInput: e => {
          const steps = Number(e.target.value);
          readout.textContent = formatReadout(steps);
          const res = editor.updateFaceLayer(slot.fileName, slot.bytes, CATALOG, layer.index, { packedIntensity: steps });
          commitSlotMutation(slot, res, { rerenderCards: false, silentToast: true });
        }
      });

      controls.push(
        el("div", { className: "intensity-control" },
          el("span", { text: "Intensity" }),
          intensitySlider,
          readout
        )
      );

      return el("div", {
        className: `layer-row${layer.textureStatus === "custom" ? " is-custom" : ""}`,
        "data-layer-index": String(layer.index)
      },
        el("div", { className: "layer-top" },
          el("div", { className: "layer-ident" },
            swatch,
            el("div", { style: "min-width:0;" },
              el("div", { className: "layer-title", text: layer.group }),
              el("div", { className: "layer-sub", text: subText, title: layer.texture || layer.name })
            )
          ),
          el("div", { className: "banner-actions" },
            ...badges,
            el("button", {
              type: "button",
              className: "btn btn-sm btn-ghost",
              "data-layer-remove": String(layer.index),
              "aria-label": `Remove ${layer.group} layer`,
              onClick: () => {
                const res = editor.removeFaceLayer(slot.fileName, slot.bytes, CATALOG, layer.index);
                commitSlotMutation(slot, res, { rerenderCards: true });
              }
            }, "Remove")
          )
        ),
        el("div", { className: "layer-controls" }, ...controls)
      );
    });

    return el("div", null,
      el("p", {
        className: "inspector-note",
        text: ins.requiresQuantizedIntensity
          ? "Intensities stay locked to exact 1/128 steps required by CharGenMenu presets."
          : "Tweak makeup/scar intensities, override tints with custom RGB, or remove unwanted layers."
      }),
      el("div", { className: "layer-list" }, ...rows)
    );
  }

  function renderInspectorHeadParts(slot, ins) {
    if (!ins.headParts || ins.headParts.length === 0) {
      return el("div", { className: "inspector-empty", text: "No headparts listed in this preset." });
    }
    const sorted = ins.format === "json"
      ? [...ins.headParts].sort((a, b) => Number(b.isThirdParty) - Number(a.isThirdParty) || a.index - b.index)
      : ins.headParts;

    const noteText = ins.format === "json"
      ? "Third-party mod headparts are highlighted in amber. Removing one automatically syncs Dependencies (if it was the hairstyle, the NPC will have no hair unless another hair is present)."
      : "Core structural slots (Face, Eyes, Teeth) are read-only; optional slots (Hair, Eyebrows, Jewelry, Eyelashes, Facial Hair, Misc) can be cleared safely.";

    return el("div", null,
      el("p", { className: "inspector-note", text: noteText }),
      el("div", { className: "headpart-list" },
        ...sorted.map(hp =>
          el("div", {
            className: `headpart-row${hp.isThirdParty ? " is-mod" : ""}`,
            "data-headpart-raw": hp.raw
          },
            el("div", { className: "headpart-main" },
              el("span", {
                className: `pill${hp.isThirdParty ? " warn" : ""}`,
                text: hp.isThirdParty ? hp.plugin : hp.slotLabel
              }),
              el("span", { className: "headpart-ref", text: hp.raw })
            ),
            hp.removable ? el("button", {
              type: "button",
              className: "btn btn-sm btn-ghost",
              "data-headpart-remove": `${hp.bucket}:${hp.index}`,
              onClick: () => {
                const res = editor.removeHeadPart(slot.fileName, slot.bytes, CATALOG, { bucket: hp.bucket, index: hp.index });
                commitSlotMutation(slot, res, { rerenderCards: true });
              }
            }, hp.bucket === "unique" ? "Clear" : "Remove") : null
          )
        )
      )
    );
  }

  function renderInspectorExtraSliders(slot, ins) {
    const ex = ins.extraSliders;
    if (!ex || ex.all.length === 0) {
      return el("div", { className: "inspector-empty", text: "All face sliders are standard vanilla IDs." });
    }

    const actions = [];
    if (ex.zeroIds.length > 0 && ex.nonZero.length > 0) {
      actions.push(el("button", {
        type: "button",
        className: "btn btn-sm",
        onClick: () => {
          const res = editor.stripExtraFaceSliders(slot.fileName, slot.bytes, CATALOG, { onlyZero: true });
          commitSlotMutation(slot, res, { rerenderCards: true });
        }
      }, `Strip ${ex.zeroIds.length} unused (0) slider${ex.zeroIds.length === 1 ? "" : "s"}`));
    }
    actions.push(el("button", {
      type: "button",
      className: `btn btn-sm${ex.nonZero.length === 0 ? " btn-primary" : ""}`,
      onClick: () => {
        const res = editor.stripExtraFaceSliders(slot.fileName, slot.bytes, CATALOG, { onlyZero: false });
        commitSlotMutation(slot, res, { rerenderCards: true });
      }
    }, ex.nonZero.length === 0
      ? `Strip ${ex.zeroIds.length} unused slider${ex.zeroIds.length === 1 ? "" : "s"} (lossless)`
      : `Strip all ${ex.all.length} extra slider${ex.all.length === 1 ? "" : "s"} (may alter face)`));

    return el("div", null,
      el("p", {
        className: "inspector-note",
        text: ex.nonZero.length === 0
          ? "Every extra face slider here is 0 (unused). Stripping them is completely lossless and removes the slider mod requirement."
          : `${ex.nonZero.length} extra slider${ex.nonZero.length === 1 ? " has" : "s have"} non-zero values (shown in amber). Stripping them lets players without the slider mod load this preset, with slight face-shape changes.`
      }),
      el("div", { className: "extra-slider-chips" },
        ...ex.all.map(item =>
          el("span", {
            className: `pill${item.isZero ? "" : " warn"}`,
            text: item.isZero ? `ID ${item.id}: 0.00 (unused)` : `ID ${item.id}: ${item.value.toFixed(2)}`
          })
        )
      ),
      el("div", { className: "banner-actions" }, ...actions)
    );
  }

  function renderPresetInspector(slot) {
    if (!slot.inspection) return null;

    const swatchStrip = el("span", { className: "swatch-strip", "data-slot-swatch-strip": String(slot.id) });
    populateSwatchStrip(swatchStrip, slot.inspection);

    const bodyHost = el("div", { className: "inspector-body-host" });

    function populateInspectorBody() {
      bodyHost.replaceChildren();
      const curIns = slot.inspection;
      if (!slot.inspectorOpen || !curIns) return;

      if (slot.inspectorTab === "sliders" && curIns.extraSliders.all.length === 0) {
        slot.inspectorTab = "overview";
      }

      const tabs = [
        { id: "overview", label: "Overview & Body" },
        { id: "layers", label: `Face Layers (${curIns.layers.length})` },
        { id: "headparts", label: `HeadParts (${curIns.headParts.length})` }
      ];
      if (curIns.extraSliders.all.length > 0) {
        tabs.push({ id: "sliders", label: `Extra Sliders (${curIns.extraSliders.all.length})`, warn: true });
      }

      let pane;
      if (slot.inspectorTab === "layers") pane = renderInspectorLayers(slot, curIns);
      else if (slot.inspectorTab === "headparts") pane = renderInspectorHeadParts(slot, curIns);
      else if (slot.inspectorTab === "sliders") pane = renderInspectorExtraSliders(slot, curIns);
      else pane = renderInspectorOverview(slot, curIns);

      bodyHost.appendChild(
        el("div", { className: "inspector-body" },
          el("div", { className: "inspector-tabs", role: "tablist" },
            ...tabs.map(t =>
              el("button", {
                type: "button",
                role: "tab",
                "aria-selected": String(slot.inspectorTab === t.id),
                className: `tab-btn${t.warn ? " inspector-tab-warn" : ""}${slot.inspectorTab === t.id ? " active" : ""}`,
                "data-inspector-tab": t.id,
                onClick: () => {
                  slot.inspectorTab = t.id;
                  populateInspectorBody();
                }
              }, t.label)
            )
          ),
          pane
        )
      );
    }

    if (slot.inspectorOpen) {
      populateInspectorBody();
    }

    const ins = slot.inspection;
    const summaryStats = [
      ins.summary.hairColor ? `Hair: ${ins.summary.hairColor}` : null,
      ins.summary.eyeColor ? `Eyes: ${ins.summary.eyeColor}` : null,
      `Skin ${ins.summary.skinTone}`
    ].filter(Boolean).join(" · ");

    return el("details", {
      className: "preset-inspector",
      open: slot.inspectorOpen,
      onToggle: e => {
        slot.inspectorOpen = e.target.open;
        populateInspectorBody();
      }
    },
      el("summary", null,
        el("span", { className: "inspector-summary-left" },
          el("span", { className: "inspector-caret", "aria-hidden": "true", text: "▶" }),
          "Inspect & tweak preset"
        ),
        el("span", { className: "inspector-summary-right" },
          swatchStrip,
          el("span", { text: summaryStats })
        )
      ),
      bodyHost
    );
  }

  function slotMatchesDependencyFilter(slot, depFilter) {
    if (!depFilter || !depFilter.key) return true;
    if (!slot.validation.ok || !slot.validation.meta) return false;
    const meta = slot.validation.meta;
    const key = depFilter.key;
    if (key === "extra_sliders") {
      return (meta.extraFaceSliders || []).length > 0;
    }
    if (key === "custom_textures") {
      return (meta.customTextures || []).length > 0;
    }
    if (key === "chargen_presets") {
      return isSlotReferenceOutput(slot) && getSlotReferenceCheck(slot).ok;
    }
    if (key.startsWith("plugin:")) {
      const targetPlugin = key.slice(7);
      return (meta.thirdPartyDeps || []).some(p => validator.foldAscii(p) === targetPlugin);
    }
    if (key.startsWith("target:")) {
      const targetPlugin = key.slice(7);
      return Boolean(slot.target && validator.foldAscii(slot.target.plugin) === targetPlugin);
    }
    if (key.startsWith("texdlc:")) {
      const targetPlugin = key.slice(7);
      return (meta.textureDlcPlugins || []).some(p => validator.foldAscii(p) === targetPlugin);
    }
    return true;
  }

  function getSlotFlags(slot, dupKeys) {
    const v = slot.validation;
    const meta = v.meta;
    let compat = null;
    let isDuplicate = false;

    if (v.ok && slot.target) {
      compat = validator.checkTargetCompatibility(meta, slot.target);
      const fid = validator.parseLocalFormId(slot.target.localFormId);
      if (fid !== null) {
        isDuplicate = dupKeys.has(`${validator.foldAscii(slot.target.plugin)}:${fid}`);
      }
    }

    const isRefOut = isSlotReferenceOutput(slot);
    const refCheck = (v.ok && isRefOut) ? getSlotReferenceCheck(slot) : null;
    const isInvalidRef = Boolean(refCheck && !refCheck.ok);

    const isInvalid = !v.ok;
    const hasError = isInvalid || isInvalidRef || (compat && !compat.ok) || isDuplicate;
    const needsTarget = v.ok && !slot.target;
    const isReady = v.ok && Boolean(slot.target) && !hasError;
    const hasWarnings = Boolean(
      v.ok && meta && (
        (isRefOut && slot.edited) ||
        (meta.thirdPartyDeps && meta.thirdPartyDeps.length > 0) ||
        (meta.customTextures && meta.customTextures.length > 0) ||
        (meta.extraFaceSliders && meta.extraFaceSliders.length > 0) ||
        !meta.hasBodyMorphs ||
        (meta.warnings && meta.warnings.length > 0) ||
        (compat && compat.warnings && compat.warnings.length > 0)
      )
    );

    return { compat, isDuplicate, isInvalid, isInvalidRef, refCheck, hasError, needsTarget, isReady, hasWarnings };
  }

  function slotMatchesRosterControls(slot, flags) {
    if (state.rosterFilter === "ready" && !flags.isReady) return false;
    if (state.rosterFilter === "unassigned" && !flags.needsTarget) return false;
    if (state.rosterFilter === "warnings" && !flags.hasWarnings) return false;
    if (state.rosterFilter === "errors" && !flags.hasError) return false;
    if (state.rosterDepFilter && !slotMatchesDependencyFilter(slot, state.rosterDepFilter)) return false;

    const q = state.rosterSearch.trim().toLowerCase();
    if (q) {
      const meta = slot.validation.meta;
      const hayParts = [
        slot.fileName,
        slot.sourceArchive || "",
        slot.referencePath || "",
        slot.target ? slot.target.name : "",
        slot.target ? slot.target.plugin : "",
        slot.target ? slot.target.localFormId : "",
        meta ? meta.presetName : "",
        meta ? (meta.thirdPartyDeps || []).join(" ") : "",
        meta ? (meta.customTextures || []).join(" ") : ""
      ];
      if (!hayParts.join(" ").toLowerCase().includes(q)) return false;
    }
    return true;
  }

  function toggleDependencyFilter(req) {
    if (state.rosterDepFilter && state.rosterDepFilter.key === req.key) {
      state.rosterDepFilter = null;
    } else {
      state.rosterDepFilter = { key: req.key, label: req.label };
      state.rosterFilter = "all";
    }
    render();
  }

  function duplicateSlot(slot) {
    if (!slot || !slot.validation || !slot.validation.ok) return;
    const clonedBytes = slot.bytes instanceof Uint8Array ? slot.bytes.slice() : new Uint8Array(slot.bytes);
    const clone = {
      id: state.nextId++,
      fileName: slot.fileName,
      originalFileName: slot.fileName,
      sourceArchive: slot.sourceArchive,
      sourcePackName: "",
      pickedOverPack: "",
      isReferenceOnly: Boolean(slot.isReferenceOnly),
      referencePath: slot.referencePath || "",
      referenceDetected: Boolean(slot.referenceDetected),
      bytes: clonedBytes,
      originalBytes: clonedBytes,
      edited: false,
      editLog: [],
      validation: validator.validatePresetFile(slot.fileName, clonedBytes, CATALOG),
      inspection: null,
      fixableIssues: [],
      target: null,
      pickerOpen: true,
      expandedInCompact: true,
      inspectorOpen: false,
      inspectorTab: "overview",
      query: "",
      tab: "all",
      showOppositeSex: false,
      manualPlugin: (slot.target && slot.target.plugin) || slot.manualPlugin || "Starfield.esm",
      manualFormId: "",
      advancedOpen: false,
      suggestedNpc: null
    };
    clone.inspection = (clone.validation.ok && !clone.isReferenceOnly) ? editor.inspectPreset(clone.fileName, clone.bytes, CATALOG) : null;
    const idx = state.slots.findIndex(s => s.id === slot.id);
    if (idx >= 0) state.slots.splice(idx + 1, 0, clone);
    else state.slots.push(clone);
    state.lastBuilt = null;
    updateSuggestedPackName();
    setToast("ok", `Duplicated "${slot.fileName}" — pick another target NPC.`);
    render();
  }

  function applyMixOverridePackName(sourcePacks) {
    state.priority = "high";
    state.packName = mixer.suggestOverridePackName(state.packName, sourcePacks, state.author);
    state.packNameDirty = true;
    const input = $("pack-name");
    if (input) input.value = state.packName;
    state.lastBuilt = null;
    setToast("ok", `Set pack folder to "${state.packName}" (00_ personal override priority).`);
    render();
  }

  function resolveConflictByKeeping(conflict, keepSlotId) {
    const keptCand = conflict.candidates.find(c => c.slotId === keepSlotId);
    if (!keptCand) return;
    const removeIds = new Set(conflict.candidates.filter(c => c.slotId !== keepSlotId).map(c => c.slotId));
    if (keptCand.shadowedByPack) {
      keptCand.slot.pickedOverPack = keptCand.shadowedByPack;
    }
    state.slots = state.slots.filter(s => !removeIds.has(s.id));
    state.lastBuilt = null;
    updateSuggestedPackName();
    setToast("ok", `Kept "${keptCand.packId || keptCand.slot.fileName}" for ${conflict.npcName}.`);
    render();
  }

  function resolveAllAlphabeticalWinners() {
    const mix = mixer.analyzeMultiPackState(state.slots);
    if (mix.conflicts.length === 0) return;
    const removeIds = new Set();
    for (const conf of mix.conflicts) {
      for (const c of conf.candidates) {
        if (c.slotId !== conf.winnerSlotId) removeIds.add(c.slotId);
      }
    }
    state.slots = state.slots.filter(s => !removeIds.has(s.id));
    state.lastBuilt = null;
    updateSuggestedPackName();
    setToast("ok", `Resolved ${mix.conflicts.length} conflict${mix.conflicts.length === 1 ? "" : "s"} using OSF Identity's alphabetical precedence.`);
    render();
  }

  function keepOnlyOverriddenSlots(sourcePacks) {
    const overrides = state.slots.filter(s => Boolean(s.pickedOverPack));
    if (overrides.length === 0) return;
    state.slots = overrides;
    if (!/^00_/i.test(state.packName)) {
      state.priority = "high";
      state.packName = mixer.suggestOverridePackName(state.packName, sourcePacks, state.author);
      state.packNameDirty = true;
    }
    state.lastBuilt = null;
    updateSuggestedPackName();
    setToast("ok", `Trimmed to ${overrides.length} overridden NPC${overrides.length === 1 ? "" : "s"} for a minimal 00_ override patch.`);
    render();
  }

  function renderConflictResolver() {
    const host = $("conflict-resolver-host");
    if (!host) return;
    host.replaceChildren();

    const mix = mixer.analyzeMultiPackState(state.slots);
    const overriddenSlots = state.slots.filter(s => Boolean(s.pickedOverPack));

    if (mix.conflicts.length > 0) {
      const hasAnyPackOrder = mix.conflicts.some(c => c.hasPackPrecedence);
      const needsOverridePrefix = mix.isMultiPack && !/^00_/i.test(state.packName);

      const topActions = [];
      if (hasAnyPackOrder) {
        topActions.push(el("button", {
          type: "button",
          id: "resolve-alpha-winners-btn",
          className: "btn btn-sm",
          onClick: resolveAllAlphabeticalWinners
        }, "Keep alphabetical winners"));
      }
      if (needsOverridePrefix) {
        topActions.push(el("button", {
          type: "button",
          id: "mix-set-override-name-btn",
          className: "btn btn-sm",
          onClick: () => applyMixOverridePackName(mix.sourcePacks)
        }, "Use 00_ override name"));
      }

      const subText = mix.isMultiPack
        ? `${mix.conflicts.length} overlapping NPC${mix.conflicts.length === 1 ? "" : "s"} across ${mix.sourcePacks.length} packs (${mix.sourcePacks.join(", ")}). Pick your preferred look per NPC.`
        : `${mix.conflicts.length} NPC${mix.conflicts.length === 1 ? " is" : "s are"} targeted by multiple presets. Choose which look to keep.`;

      const conflictNodes = mix.conflicts.map(conf => {
        const optionNodes = conf.candidates.map((cand, idx) => {
          const ins = cand.slot.inspection;
          const meta = cand.slot.validation.meta;
          const swatchStrip = el("span", { className: "swatch-strip" });
          if (ins) populateSwatchStrip(swatchStrip, ins);

          const quickTraits = ins
            ? [
                ins.summary.hairColor ? `Hair: ${ins.summary.hairColor}` : null,
                ins.summary.eyeColor ? `Eyes: ${ins.summary.eyeColor}` : null,
                `Skin ${ins.summary.skinTone}`
              ].filter(Boolean).join(" · ")
            : (meta ? meta.formatLabel : "Invalid preset");

          const depNote = meta
            ? (meta.thirdPartyDeps && meta.thirdPartyDeps.length > 0
                ? `Mods: ${meta.thirdPartyDeps.join(", ")}`
                : (meta.extraFaceSliders && meta.extraFaceSliders.length > 0
                    ? `Extra sliders (${meta.extraFaceSliders.length})`
                    : (meta.format === "json" ? "Vanilla assets" : meta.formatLabel)))
            : "";

          const badge = cand.isAlphabeticalWinner
            ? el("span", { className: "pill ok", text: "✓ Wins in-game" })
            : (cand.shadowedByPack
                ? el("span", { className: "pill warn", text: "Shadowed" })
                : el("span", { className: "pill", text: `Option ${idx + 1}` }));

          return el("div", {
            className: `conflict-option-card${cand.isAlphabeticalWinner ? " is-winner" : ""}`,
            "data-conflict-option-slot": String(cand.slotId)
          },
            el("div", null,
              el("div", { className: "conflict-option-top" },
                el("span", { className: "conflict-option-pack", text: cand.packId || cand.slot.fileName }),
                badge
              ),
              el("div", { className: "conflict-option-meta", style: "margin-top:6px;" },
                el("div", { className: "conflict-option-swatches" },
                  swatchStrip.childNodes.length > 0 ? swatchStrip : null,
                  el("span", { text: quickTraits })
                ),
                depNote ? el("span", { style: "color:var(--muted);", text: depNote }) : null
              )
            ),
            el("button", {
              type: "button",
              className: `btn btn-sm${cand.isAlphabeticalWinner ? "" : " btn-primary"}`,
              "data-conflict-keep": String(cand.slotId),
              onClick: () => resolveConflictByKeeping(conf, cand.slotId)
            }, `Keep ${cand.packId || cand.slot.fileName}`)
          );
        });

        return el("div", { className: "conflict-npc", "data-conflict-target": conf.targetKey },
          el("div", { className: "conflict-npc-head" },
            el("span", { className: "conflict-npc-name", text: conf.npcName }),
            el("span", {
              className: "conflict-npc-id",
              text: conf.winnerPackId
                ? `${conf.plugin}:${conf.localFormId} · Alphabetical winner: ${conf.winnerPackId}`
                : `${conf.plugin}:${conf.localFormId}`
            })
          ),
          el("div", { className: "conflict-options" }, ...optionNodes)
        );
      });

      host.appendChild(
        el("div", { className: "conflict-panel", role: "region", "aria-label": "Conflict Resolver" },
          el("div", { className: "conflict-panel-head" },
            el("div", null,
              el("div", { className: "conflict-panel-title", text: mix.isMultiPack ? "Multi-Pack Conflict Resolver" : "Resolve Overlapping NPC Targets" }),
              el("div", { className: "conflict-panel-sub", text: subText })
            ),
            topActions.length > 0 ? el("div", { className: "banner-actions" }, ...topActions) : null
          ),
          ...conflictNodes
        )
      );
      return;
    }

    if (mix.isMultiPack || overriddenSlots.length > 0) {
      const actions = [];
      if (!/^00_/i.test(state.packName)) {
        actions.push(el("button", {
          type: "button",
          id: "mix-set-override-name-btn",
          className: "btn btn-sm btn-primary",
          onClick: () => applyMixOverridePackName(mix.sourcePacks)
        }, "Use 00_ override name"));
      }
      if (overriddenSlots.length > 0 && overriddenSlots.length < state.slots.length) {
        actions.push(el("button", {
          type: "button",
          id: "mix-keep-overrides-btn",
          className: "btn btn-sm",
          onClick: () => keepOnlyOverriddenSlots(mix.sourcePacks)
        }, `Keep only ${overriddenSlots.length} override${overriddenSlots.length === 1 ? "" : "s"} (minimal patch)`));
      }
      const msg = mix.isMultiPack
        ? `Mixing ${state.slots.length} NPCs from ${mix.sourcePacks.length} packs (${mix.sourcePacks.join(", ")}) — zero conflicts.`
        : `Resolved ${overriddenSlots.length} shadowed override${overriddenSlots.length === 1 ? "" : "s"} — ready to export as a 00_ override pack.`;
      host.appendChild(
        el("div", { id: "mix-summary-bar", className: "mix-summary-bar" },
          el("span", { text: msg }),
          actions.length > 0 ? el("div", { className: "banner-actions" }, ...actions) : null
        )
      );
    }
  }

  function renderRosterToolbar() {
    const host = $("roster-toolbar-host");
    const showToolbar = state.slots.length >= 2 || Boolean(state.rosterDepFilter) || state.rosterFilter !== "all" || Boolean(state.rosterSearch.trim());
    if (!showToolbar) {
      host.replaceChildren();
      return;
    }

    const dupKeys = getDuplicateTargetKeys();
    let readyCount = 0;
    let unassignedCount = 0;
    let warnCount = 0;
    let errorCount = 0;
    let invalidCount = 0;
    for (const s of state.slots) {
      const f = getSlotFlags(s, dupKeys);
      if (f.isReady) readyCount++;
      if (f.needsTarget) unassignedCount++;
      if (f.hasWarnings) warnCount++;
      if (f.hasError) errorCount++;
      if (f.isInvalid) invalidCount++;
    }

    // Preserve existing search input node if already mounted so typing never loses focus
    let searchInput = $("roster-search-input");
    if (!searchInput) {
      searchInput = el("input", {
        type: "search",
        id: "roster-search-input",
        className: "input",
        placeholder: "Filter presets by NPC, filename, or mod plugin…",
        "aria-label": "Filter loaded presets",
        value: state.rosterSearch,
        onInput: e => {
          state.rosterSearch = e.target.value;
          renderCardsList();
        }
      });
    } else if (document.activeElement !== searchInput) {
      searchInput.value = state.rosterSearch;
    }

    const filterButtons = [
      { id: "all", label: `All (${state.slots.length})` },
      { id: "ready", label: `Ready (${readyCount})` },
      { id: "unassigned", label: `Needs NPC (${unassignedCount})` },
      { id: "warnings", label: `Warnings (${warnCount})` },
      { id: "errors", label: `Errors (${errorCount})` }
    ];

    const depChip = state.rosterDepFilter
      ? el("span", { className: "roster-active-dep", "data-active-dep-filter": state.rosterDepFilter.key },
          el("span", { text: `Filter: ${state.rosterDepFilter.label}` }),
          el("button", {
            type: "button",
            className: "btn btn-sm btn-ghost",
            style: "padding:0 4px;",
            "aria-label": "Clear dependency filter",
            onClick: () => { state.rosterDepFilter = null; render(); }
          }, "×")
        )
      : null;

    const toolbar = el("div", { className: "roster-toolbar" },
      el("div", { className: "roster-toolbar-top" },
        el("div", { className: "roster-filter-group", role: "group", "aria-label": "Filter presets by status" },
          ...filterButtons.map(fb =>
            el("button", {
              type: "button",
              className: `tab-btn${state.rosterFilter === fb.id ? " active" : ""}`,
              "data-roster-filter": fb.id,
              onClick: () => {
                state.rosterFilter = fb.id;
                renderSlots();
              }
            }, fb.label)
          )
        ),
        el("div", { className: "roster-actions-group" },
          el("button", {
            type: "button",
            id: "toggle-compact-btn",
            className: `btn btn-sm${state.compactView ? " btn-primary" : ""}`,
            "aria-pressed": String(state.compactView),
            onClick: () => {
              state.compactView = !state.compactView;
              if (state.compactView) {
                for (const s of state.slots) s.expandedInCompact = false;
              }
              renderSlots();
            }
          }, state.compactView ? "Card View" : "Compact View"),
          invalidCount > 0 ? el("button", {
            type: "button",
            id: "remove-invalid-btn",
            className: "btn btn-sm",
            onClick: () => {
              const before = state.slots.length;
              state.slots = state.slots.filter(s => s.validation.ok);
              const removed = before - state.slots.length;
              state.lastBuilt = null;
              updateSuggestedPackName();
              setToast("ok", `Removed ${removed} invalid preset${removed === 1 ? "" : "s"}.`);
              render();
            }
          }, `Remove Invalid (${invalidCount})`) : null,
          el("button", {
            type: "button",
            id: "clear-all-slots-btn",
            className: "btn btn-sm btn-ghost",
            onClick: () => {
              const count = state.slots.length;
              state.slots = [];
              state.rosterFilter = "all";
              state.rosterSearch = "";
              state.rosterDepFilter = null;
              state.compactView = false;
              state.distributionMode = false;
              state.includeFomod = false;
              state.lastBuilt = null;
              if (!state.packNameDirty) state.packName = "";
              updateSuggestedPackName();
              setToast("ok", `Cleared ${count} preset${count === 1 ? "" : "s"}.`);
              render();
            }
          }, "Clear All")
        )
      ),
      el("div", { className: "roster-toolbar-bottom" }, searchInput, depChip)
    );

    host.replaceChildren(toolbar);
  }

  function renderCompactCard(slot, flags) {
    const v = slot.validation;
    const meta = v.meta;
    const targetLabel = slot.target
      ? (slot.target.name || `${slot.target.plugin}:${slot.target.localFormId}`)
      : (v.ok ? "Unassigned NPC" : slot.fileName);

    const statusPill = flags.isInvalid
      ? el("span", { className: "pill err", text: "✕ Invalid" })
      : (flags.hasError
          ? el("span", { className: "pill err", text: "✕ Error" })
          : (flags.isReady
              ? el("span", { className: "pill ok", text: "✓ Ready" })
              : el("span", { className: "pill warn", text: "Needs NPC" })));

    const warnTags = [];
    if (v.ok && meta) {
      if (meta.thirdPartyDeps && meta.thirdPartyDeps.length > 0) {
        warnTags.push(el("span", { className: "pill warn", text: `${meta.thirdPartyDeps.length} mod${meta.thirdPartyDeps.length === 1 ? "" : "s"}` }));
      }
      if (meta.customTextures && meta.customTextures.length > 0) {
        warnTags.push(el("span", { className: "pill warn", text: `${meta.customTextures.length} custom tex` }));
      }
      if (meta.extraFaceSliders && meta.extraFaceSliders.length > 0) {
        warnTags.push(el("span", { className: "pill warn", text: `${meta.extraFaceSliders.length} sliders` }));
      }
      if (!meta.hasBodyMorphs) {
        warnTags.push(el("span", { className: "pill", text: "no body morphs" }));
      }
    }

    const fixBtn = flags.isInvalid && slot.fixableIssues && slot.fixableIssues.length > 0
      ? el("button", {
          type: "button",
          className: "btn btn-sm btn-primary",
          "data-fix-id": slot.fixableIssues[0].id,
          onClick: () => applySlotQuickFix(slot, slot.fixableIssues[0].id)
        }, slot.fixableIssues[0].label)
      : null;

    return el("article", {
      className: `preset-card compact-row${flags.isReady ? " ready" : ""}${flags.hasError ? " has-error" : ""}`,
      "data-slot-id": slot.id
    },
      el("div", { className: "compact-row-inner" },
        el("div", { className: "compact-row-main" },
          statusPill,
          el("span", { className: "compact-row-target", text: targetLabel }),
          slot.target || !v.ok ? el("span", { className: "compact-row-file", text: slot.fileName }) : null,
          slot.sourcePackName ? el("span", { className: "pill", text: `Pack: ${slot.sourcePackName}` }) : null,
          isSlotReferenceOutput(slot) ? el("span", { className: "pill accent", text: `ref: ${slot.referencePath || "?"}` }) : null,
          meta && meta.sexLabel ? el("span", { className: "pill accent", text: meta.sexLabel }) : null,
          slot.edited ? el("span", { className: "pill accent", "data-slot-edited-pill": String(slot.id), text: "Edited" }) : null,
          ...warnTags
        ),
        el("div", { className: "compact-row-actions" },
          fixBtn,
          v.ok ? el("button", {
            type: "button",
            className: "btn btn-sm btn-ghost",
            "data-slot-duplicate": String(slot.id),
            onClick: () => duplicateSlot(slot)
          }, "Duplicate") : null,
          el("button", {
            type: "button",
            className: "btn btn-sm",
            "data-compact-expand": String(slot.id),
            onClick: () => {
              slot.expandedInCompact = true;
              renderCardsList();
            }
          }, "Expand"),
          el("button", {
            type: "button",
            className: "btn btn-sm btn-ghost",
            "aria-label": `Remove ${slot.fileName}`,
            onClick: () => {
              state.slots = state.slots.filter(s => s.id !== slot.id);
              state.lastBuilt = null;
              updateSuggestedPackName();
              render();
            }
          }, "Remove")
        )
      )
    );
  }

  function renderCardsList() {
    const host = $("preset-cards");
    const dropzone = $("dropzone");
    host.replaceChildren();
    dropzone.classList.toggle("compact", state.slots.length > 0);

    const dupKeys = getDuplicateTargetKeys();
    let shownCount = 0;

    for (const slot of state.slots) {
      const flags = getSlotFlags(slot, dupKeys);
      if (!slotMatchesRosterControls(slot, flags)) continue;
      shownCount++;

      if (state.compactView && !slot.expandedInCompact) {
        host.appendChild(renderCompactCard(slot, flags));
        continue;
      }

      const v = slot.validation;
      const meta = v.meta;
      const { compat, isDuplicate, hasError, isReady } = flags;

      const card = el("article", {
        className: `preset-card${isReady ? " ready" : ""}${hasError ? " has-error" : ""}`,
        "data-slot-id": slot.id
      });

      card.appendChild(
        el("div", { className: "card-top" },
          el("div", { className: "card-title-row" },
            el("span", { className: "card-filename", text: slot.fileName }),
            el("span", { className: `pill ${v.ok ? "ok" : "err"}`, text: v.ok ? "✓ Valid" : "✕ Invalid" }),
            el("span", {
              className: `pill accent${slot.edited ? "" : " hidden"}`,
              "data-slot-edited-pill": String(slot.id),
              title: slot.editLog.join("\n"),
              text: "Edited"
            }),
            meta ? el("span", { className: "pill", text: meta.formatLabel }) : null,
            slot.sourcePackName ? el("span", { className: "pill", text: `Pack: ${slot.sourcePackName}` }) : null,
            slot.sourceArchive && !slot.sourcePackName ? el("span", { className: "pill", text: `from ${slot.sourceArchive}` }) : null
          ),
          el("div", { className: "card-header-actions" },
            state.compactView ? el("button", {
              type: "button",
              className: "btn btn-sm btn-ghost",
              "data-compact-collapse": String(slot.id),
              onClick: () => {
                slot.expandedInCompact = false;
                renderCardsList();
              }
            }, "Collapse") : null,
            v.ok ? el("button", {
              type: "button",
              className: "btn btn-sm btn-ghost",
              "data-slot-duplicate": String(slot.id),
              "aria-label": `Duplicate ${slot.fileName} for another NPC`,
              onClick: () => duplicateSlot(slot)
            }, "Duplicate") : null,
            el("button", {
              type: "button",
              className: `btn btn-sm btn-ghost${slot.edited ? "" : " hidden"}`,
              "data-slot-reset-btn": String(slot.id),
              "aria-label": `Reset ${slot.fileName} to original`,
              onClick: () => resetSlotToOriginal(slot)
            }, "Reset"),
            el("button", {
              type: "button",
              className: "btn btn-sm btn-ghost",
              "aria-label": `Remove ${slot.fileName}`,
              onClick: () => {
                state.slots = state.slots.filter(s => s.id !== slot.id);
                state.lastBuilt = null;
                updateSuggestedPackName();
                render();
              }
            }, "Remove")
          )
        )
      );

      if (!v.ok) {
        for (let i = 0; i < v.issues.length; i++) {
          const issue = v.issues[i];
          const fixes = i === 0 ? (slot.fixableIssues || []) : [];
          card.appendChild(el("div", { className: "banner err" },
            el("div", { className: "banner-row" },
              el("div", { className: "banner-text" },
                el("strong", { text: "Cannot pack this file: " }),
                issue.message,
                " ",
                el("code", { text: `[${issue.code}]` })
              ),
              fixes.length > 0 ? el("div", { className: "banner-actions" },
                ...fixes.map(fix =>
                  el("button", {
                    type: "button",
                    className: "btn btn-sm btn-primary",
                    "data-fix-id": fix.id,
                    title: fix.description,
                    onClick: () => applySlotQuickFix(slot, fix.id)
                  }, fix.label)
                )
              ) : null
            )
          ));
        }
        host.appendChild(card);
        continue;
      }

      if (meta.isReference) {
        card.appendChild(
          el("div", { className: "card-meta" },
            el("span", { className: "pill accent", text: "Distribution Pointer (.ref)" }),
            el("span", { className: "pill", text: `Target format: .${meta.referencedFormat}` }),
            meta.presetName ? el("span", { className: "pill", text: `Preset: ${meta.presetName}` }) : null
          )
        );
      } else {
        card.appendChild(
          el("div", { className: "card-meta" },
            el("span", { className: "pill accent", text: meta.sexLabel }),
            el("span", { className: "pill", text: meta.isHumanRace ? "HumanRace" : `Race: ${meta.raceRef}` }),
            el("span", { className: "pill", text: `${meta.headPartCount} headparts` }),
            el("span", { className: "pill", text: `${meta.tintLayerCount} face layers` }),
            meta.presetName ? el("span", { className: "pill", text: `Preset: ${meta.presetName}` }) : null
          )
        );
      }

      if (isSlotReferenceOutput(slot)) {
        const refCheck = getSlotReferenceCheck(slot);
        const refErrEl = el("div", {
          className: `ref-path-err${refCheck.ok ? " hidden" : ""}`,
          "data-slot-ref-err": String(slot.id),
          text: refCheck.ok ? "" : refCheck.error
        });
        const refInput = el("input", {
          type: "text",
          className: `input ref-path-input${refCheck.ok ? "" : " ref-invalid"}`,
          "data-slot-ref-input": String(slot.id),
          "aria-label": `Referenced CharGen preset path for ${slot.fileName}`,
          placeholder: "e.g. My_Sarah_Preset.json",
          value: slot.referencePath || "",
          autocomplete: "off",
          spellcheck: "false",
          onInput: e => {
            slot.referencePath = e.target.value;
            const check = getSlotReferenceCheck(slot);
            refInput.classList.toggle("ref-invalid", !check.ok);
            refErrEl.textContent = check.ok ? "" : check.error;
            refErrEl.classList.toggle("hidden", check.ok);
            if (slot.isReferenceOnly && check.ok) {
              slot.bytes = new TextEncoder().encode(`${check.path}\n`);
              slot.validation = validator.validatePresetFile(slot.fileName, slot.bytes, CATALOG);
            }
            state.lastBuilt = null;
            renderSidebar();
          }
        });
        card.appendChild(
          el("div", { className: "ref-path-box", "data-slot-ref-box": String(slot.id) },
            el("div", { className: "ref-path-row" },
              el("span", { className: "ref-path-prefix", text: "SFSE\\Plugins\\Chargen\\Presets\\" }),
              refInput
            ),
            refErrEl
          )
        );
        if (slot.edited && !slot.isReferenceOnly) {
          card.appendChild(
            el("div", { className: "banner warn" },
              el("strong", { text: "Local edits won't be exported in Distribution Pack mode: " }),
              "The game loads the unmodified preset from ",
              el("code", { text: `SFSE\\Plugins\\Chargen\\Presets\\${refCheck.ok ? refCheck.path : slot.referencePath}` }),
              ". Uncheck Distribution Pack to ship your edited copy."
            )
          );
        }
      }

      if (meta.thirdPartyDeps && meta.thirdPartyDeps.length > 0) {
        const depLivePills = [];
        if (bridge && bridge.isActive()) {
          for (const dep of meta.thirdPartyDeps) {
            const badge = getLivePluginBadge(dep);
            if (badge) {
              depLivePills.push(el("span", {
                className: `pill ${badge.cls}`,
                "data-live-plugin": dep,
                "data-live-status": state.liveCheck.plugins[validator.foldAscii(dep)] || "",
                text: `${dep}: ${badge.text}`
              }));
            }
          }
        }
        card.appendChild(
          el("div", { className: "banner warn" },
            el("strong", { text: "Requires mod plugins: " }),
            el("code", { text: meta.thirdPartyDeps.join(", ") }),
            " — Enable these in MO2/Vortex and list them on Nexus, or OSF Identity will skip this preset.",
            depLivePills.length > 0 ? el("div", { className: "live-dep-pills" }, ...depLivePills) : null
          )
        );
      }

      if (meta.customTextures && meta.customTextures.length > 0) {
        const texLivePills = [];
        if (bridge && bridge.isActive()) {
          for (const tex of meta.customTextures) {
            const badge = getLiveTextureBadge(tex);
            if (badge) {
              const baseName = String(tex).split(/[\\/]/).pop() || tex;
              texLivePills.push(el("span", {
                className: `pill ${badge.cls}`,
                title: tex,
                "data-live-texture": tex,
                "data-live-status": state.liveCheck.textures[normalizeTexKey(tex)] || "",
                text: `${baseName}: ${badge.text}`
              }));
            }
          }
        }
        card.appendChild(
          el("div", { className: "banner warn" },
            el("strong", { text: `Custom face texture${meta.customTextures.length === 1 ? "" : "s"} (${meta.customTextures.length}): ` }),
            el("code", { text: meta.customTextures.join(", ") }),
            " — Not in vanilla Starfield; list the skin/makeup texture mod as a Nexus requirement.",
            texLivePills.length > 0 ? el("div", { className: "live-dep-pills" }, ...texLivePills) : null
          )
        );
      }

      if (meta.extraFaceSliders && meta.extraFaceSliders.length > 0) {
        const ex = slot.inspection && slot.inspection.extraSliders;
        const zeroCount = ex ? ex.zeroIds.length : 0;
        const nonZeroCount = ex ? ex.nonZero.length : meta.extraFaceSliders.length;
        const detailText = zeroCount > 0 && nonZeroCount === 0
          ? " — All are 0 (unused). Strip them losslessly so players don't need a face slider mod."
          : (zeroCount > 0
              ? ` — ${zeroCount} unused (0) and ${nonZeroCount} non-zero. Players need the face slider mod (such as Facial Preset Settings), or strip them to make this vanilla-compatible.`
              : " — Not in the base game. Players need the face slider mod used to make this preset (such as Facial Preset Settings), or OSF Identity will skip it.");

        const sliderBtns = [];
        if (zeroCount > 0 && nonZeroCount > 0) {
          sliderBtns.push(el("button", {
            type: "button",
            className: "btn btn-sm",
            "data-strip-sliders": "zero",
            onClick: () => {
              const res = editor.stripExtraFaceSliders(slot.fileName, slot.bytes, CATALOG, { onlyZero: true });
              commitSlotMutation(slot, res, { rerenderCards: true });
            }
          }, `Strip ${zeroCount} zero`));
        }
        sliderBtns.push(el("button", {
          type: "button",
          className: `btn btn-sm${nonZeroCount === 0 ? " btn-primary" : ""}`,
          "data-strip-sliders": "all",
          title: nonZeroCount === 0
            ? "Removes unused 0-value extra sliders without altering face shape."
            : "Removes all extra face sliders so vanilla players can load this preset; face shape may shift slightly.",
          onClick: () => {
            const res = editor.stripExtraFaceSliders(slot.fileName, slot.bytes, CATALOG, { onlyZero: false });
            commitSlotMutation(slot, res, { rerenderCards: true });
          }
        }, nonZeroCount === 0
          ? `Strip ${zeroCount} unused (lossless)`
          : `Strip all ${meta.extraFaceSliders.length} extra`));

        card.appendChild(
          el("div", { className: "banner warn" },
            el("div", { className: "banner-row" },
              el("div", { className: "banner-text" },
                el("strong", { text: `Needs extra face sliders (${meta.extraFaceSliders.length}): ` }),
                el("code", { text: meta.extraFaceSliders.join(", ") }),
                detailText
              ),
              el("div", { className: "banner-actions" }, ...sliderBtns)
            )
          )
        );
      }

      for (const w of meta.warnings || []) {
        card.appendChild(el("div", { className: "banner info", text: w }));
      }

      const inspectorEl = meta.isReference ? null : renderPresetInspector(slot);
      if (inspectorEl) card.appendChild(inspectorEl);

      if (!slot.target && slot.suggestedNpc) {
        const sNpc = slot.suggestedNpc;
        card.appendChild(
          el("div", { className: "suggestion-row" },
            el("span", null, "Detected ", el("strong", { text: sNpc.n }), "."),
            el("button", {
              type: "button",
              className: "btn btn-sm btn-primary",
              onClick: () => assignTarget(slot, sNpc)
            }, `Pick ${sNpc.n}`)
          )
        );
      }

      if (slot.target && !slot.pickerOpen) {
        const t = slot.target;
        const displayName = t.name || `${t.plugin} : ${t.localFormId}`;
        card.appendChild(
          el("div", { className: "target-box" },
            el("div", { className: "selected-target" },
              el("div", null,
                el("div", { className: "selected-name", text: `Target: ${displayName}` }),
                el("div", { className: "selected-sub" },
                  t.tag ? `${t.tag} · ` : "",
                  t.sex ? `${t.sex === "F" ? "Female" : "Male"} · ` : "",
                  el("code", { text: `${t.plugin} / ${t.localFormId}.${isSlotReferenceOutput(slot) ? "ref" : meta.format}` })
                )
              ),
              el("button", {
                type: "button",
                className: "btn btn-sm",
                onClick: () => { slot.pickerOpen = true; renderSlots(); }
              }, "Change NPC")
            )
          )
        );
      } else {
        card.appendChild(renderNpcPicker(slot));
      }

      if (compat && compat.errors.length > 0) {
        for (const err of compat.errors) {
          card.appendChild(el("div", { className: "banner err", text: err }));
        }
      }
      if (compat && compat.warnings.length > 0) {
        for (const w of compat.warnings) {
          card.appendChild(el("div", { className: "banner warn", text: w }));
        }
      }
      if (isDuplicate) {
        card.appendChild(el("div", { className: "banner err", text: "Duplicate target: another preset in this pack already targets the same NPC." }));
      }

      if (bridge && bridge.isActive() && slot.target) {
        const t = slot.target;
        const targetPlugStatus = state.liveCheck.plugins[validator.foldAscii(t.plugin)];
        if (targetPlugStatus === "disabled" || targetPlugStatus === "missing") {
          card.appendChild(el("div", {
            className: `banner ${targetPlugStatus === "missing" ? "err" : "warn"}`,
            "data-live-target-plugin-status": targetPlugStatus,
            text: targetPlugStatus === "missing"
              ? `Target plugin "${t.plugin}" is missing in your active MO2 / Data folder.`
              : `Target plugin "${t.plugin}" is installed but currently disabled in Plugins.txt.`
          }));
        }
        const liveT = getLiveTargetConflict(t);
        const npcDisplay = t.name || `${t.plugin}:${t.localFormId}`;
        if (liveT && liveT.shadowedBy) {
          const canUse00 = !/^00_/i.test(state.packName || "");
          card.appendChild(
            el("div", { className: "banner warn", "data-live-target-conflict": "shadowed" },
              el("div", { className: "banner-row" },
                el("div", { className: "banner-text" },
                  el("strong", { text: "Active MO2 conflict: " }),
                  `"${liveT.shadowedBy}" already targets ${npcDisplay} and beats "${state.packName || "(unnamed)"}" alphabetically.`
                ),
                canUse00 ? el("div", { className: "banner-actions" },
                  el("button", {
                    type: "button",
                    className: "btn btn-sm btn-primary",
                    "data-live-use-00": String(slot.id),
                    onClick: () => {
                      state.priority = "high";
                      state.packName = applyPriorityPrefix(state.packName || "My_Identity_Pack", "high");
                      state.packNameDirty = true;
                      state.pendingMo2Overwrite = null;
                      state.lastBuilt = null;
                      const input = $("pack-name");
                      if (input) input.value = state.packName;
                      setToast("ok", `Set pack folder to "${state.packName}" (00_ personal override priority).`);
                      render();
                    }
                  }, "Use 00_ priority")
                ) : null
              )
            )
          );
        } else if (liveT && liveT.beatsPacks && liveT.beatsPacks.length > 0) {
          card.appendChild(
            el("div", { className: "banner info", "data-live-target-conflict": "beats" },
              `✓ Active MO2 load order: "${state.packName}" overrides ${liveT.beatsPacks.join(", ")} for ${npcDisplay}.`
            )
          );
        }
      }

      host.appendChild(card);
    }

    if (state.slots.length > 0 && shownCount === 0) {
      host.appendChild(
        el("div", { className: "banner info" },
          el("div", { className: "banner-row" },
            el("span", { className: "banner-text", text: "No presets match the current roster filter." }),
            el("button", {
              type: "button",
              className: "btn btn-sm",
              onClick: () => {
                state.rosterFilter = "all";
                state.rosterSearch = "";
                state.rosterDepFilter = null;
                render();
              }
            }, "Show All Presets")
          )
        )
      );
    }
  }

  function renderSlots() {
    renderBatchBar();
    renderConflictResolver();
    renderRosterToolbar();
    renderCardsList();
  }

  function renderPluginScanner() {
    const host = $("scanned-plugins");
    host.replaceChildren();
    if (state.modPlugins.length === 0) return;

    for (const mp of state.modPlugins) {
      host.appendChild(
        el("span", { className: "pill accent" },
          `${mp.plugin} (${mp.npcs.length} NPCs · ${mp.tier})`,
          el("button", {
            type: "button",
            className: "btn btn-sm btn-ghost",
            style: "padding:0 4px;margin-left:2px;",
            "aria-label": `Remove ${mp.plugin}`,
            onClick: () => {
              state.modPlugins = state.modPlugins.filter(p => p.plugin !== mp.plugin);
              render();
            }
          }, "×")
        )
      );
    }
  }

  function renderSidebar() {
    const evalState = evaluatePackState();
    const packInput = $("pack-name");
    if (packInput && document.activeElement !== packInput) {
      packInput.value = state.packName;
    }

    const packErrHost = $("pack-name-error");
    packErrHost.replaceChildren();
    if (state.packName && !evalState.packCheck.ok) {
      packErrHost.appendChild(el("div", { className: "banner err", text: evalState.packCheck.error }));
    }

    for (const p of ["normal", "high", "low"]) {
      const btn = $(`prio-${p}`);
      if (btn) btn.classList.toggle("active", state.priority === p);
    }

    const checks = $("readiness-list");
    checks.replaceChildren();
    const items = [
      {
        ok: state.slots.length > 0 && !evalState.hasInvalidPreset && !evalState.hasInvalidRef,
        err: evalState.hasInvalidPreset || evalState.hasInvalidRef,
        text: state.slots.length === 0
          ? "Drop at least one .json, .npc, or .ref preset"
          : (evalState.hasInvalidPreset
              ? "Fix or remove invalid preset(s)"
              : (evalState.hasInvalidRef
                  ? "Fix invalid CharGen preset reference path(s)"
                  : `${state.slots.length} valid preset${state.slots.length === 1 ? "" : "s"} loaded`))
      },
      {
        ok: state.slots.length > 0 && !evalState.hasUnassigned && !evalState.hasCompatError && evalState.duplicateKeys.size === 0,
        err: evalState.hasCompatError || evalState.duplicateKeys.size > 0,
        text: state.slots.length === 0
          ? "Pick a target NPC"
          : (evalState.duplicateKeys.size > 0
              ? "Resolve duplicate NPC target"
              : (evalState.hasCompatError
                  ? "Resolve sex/race compatibility error"
                  : (evalState.hasUnassigned ? "Pick a target NPC for each preset" : "All targets matched & compatible")))
      },
      {
        ok: evalState.packCheck.ok,
        err: Boolean(state.packName) && !evalState.packCheck.ok,
        text: evalState.packCheck.ok ? `Pack folder: ${state.packName}` : "Enter a valid pack folder name"
      }
    ];
    for (const it of items) {
      checks.appendChild(el("li", { className: it.ok ? "ok" : (it.err ? "err" : "") },
        el("span", { text: it.ok ? "✓" : (it.err ? "✕" : "○") }),
        el("span", { text: it.text })
      ));
    }

    // Author Preflight Audit (with per-dependency NPC attribution & editable Nexus URLs)
    const auditHost = $("pack-audit");
    const depLinksDetails = $("dep-links-details");
    const depLinksHost = $("dep-links-host");
    auditHost.replaceChildren();
    let activeAudit = null;

    if (evalState.validSlots.length > 0) {
      const auditEntries = evalState.validSlots.map(getSlotPackedItem);
      const audit = validator.collectPackAudit(auditEntries);
      activeAudit = audit;

      if (audit.requirements.length > 0) {
        const reqNodes = audit.requirements.map(req => {
          const attrText = validator.formatNpcAttribution(req.npcs, audit.totalEntries);
          const isSoloInMulti = audit.totalEntries > 1 && req.npcs.length === 1;
          const isFilterActive = Boolean(state.rosterDepFilter && state.rosterDepFilter.key === req.key);

          let liveAuditPill = null;
          if (bridge && bridge.isActive()) {
            if (req.key.startsWith("plugin:") || req.key.startsWith("target:") || req.key.startsWith("texdlc:")) {
              const badge = getLivePluginBadge(req.label);
              if (badge) {
                liveAuditPill = el("span", {
                  className: `pill ${badge.cls}`,
                  style: "margin-top:4px;",
                  "data-audit-live-key": req.key,
                  text: badge.text
                });
              }
            } else if (req.key === "custom_textures") {
              const texSet = new Set();
              for (const s of evalState.validSlots) {
                for (const t of (s.validation.meta.customTextures || [])) texSet.add(normalizeTexKey(t));
              }
              if (texSet.size > 0) {
                let foundN = 0;
                let checkedN = 0;
                for (const tk of texSet) {
                  const st = state.liveCheck.textures[tk];
                  if (st) {
                    checkedN++;
                    if (st === "found_loose") foundN++;
                  }
                }
                if (checkedN > 0) {
                  const allFound = foundN === checkedN;
                  liveAuditPill = el("span", {
                    className: `pill ${allFound ? "ok" : "warn"}`,
                    style: "margin-top:4px;",
                    "data-audit-live-key": req.key,
                    text: allFound
                      ? `✓ ${foundN}/${checkedN} found loose in Data\\`
                      : `⚠ ${foundN}/${checkedN} found loose in Data\\`
                  });
                }
              }
            }
          }

          return el("div", { className: "audit-req-row", "data-audit-req-key": req.key },
            el("div", { className: "audit-req-main" },
              el("div", { className: "audit-req-title", text: `${req.label} (${req.role})` }),
              attrText ? el("div", {
                className: `audit-req-attr${isSoloInMulti ? " is-solo" : ""}`,
                text: `Used by: ${attrText}`
              }) : null,
              liveAuditPill
            ),
            state.slots.length >= 2 ? el("button", {
              type: "button",
              className: `btn btn-sm${isFilterActive ? " btn-primary" : " btn-ghost"}`,
              "data-audit-filter-key": req.key,
              onClick: () => toggleDependencyFilter(req)
            }, isFilterActive ? "Clear" : "Filter") : null
          );
        });

        auditHost.appendChild(
          el("div", { className: "banner warn" },
            el("strong", { text: "Nexus Requirements Audit:" }),
            el("div", { className: "audit-req-list" }, ...reqNodes)
          )
        );
      } else if (audit.npcFormatCount > 0) {
        auditHost.appendChild(
          el("div", { className: "banner info", text: "No external plugin dependencies declared. Note: .npc presets reference headparts and face layers by name rather than plugin/file path, so list any third-party hair or makeup mods you used when exporting." })
        );
      } else {
        auditHost.appendChild(
          el("div", { className: "banner ok", text: "✓ Vanilla-assets only — no third-party hair, eye, or face-texture mods required." })
        );
      }

      if (audit.missingBodyCount > 0) {
        const missingWho = validator.formatNpcAttribution(audit.missingBodyNpcs, audit.totalEntries);
        auditHost.appendChild(
          el("div", {
            className: "banner info",
            text: `${audit.missingBodyCount} preset${audit.missingBodyCount === 1 ? " omits" : "s omit"} body morph regions${missingWho ? ` (${missingWho})` : ""} — target NPC body region sliders will reset to neutral.`
          })
        );
      }

      if (evalState.packCheck.ok) {
        for (const hint of validator.checkPackNameHygiene(state.packName, auditEntries)) {
          auditHost.appendChild(el("div", { className: "banner info", text: hint }));
        }
      }
    }

    // Editable Nexus URLs panel (preserved in-place while typing)
    if (depLinksDetails && depLinksHost) {
      if (evalState.validSlots.length > 0 && activeAudit) {
        depLinksDetails.classList.remove("hidden");
        const linkDefs = [
          { key: "framework:osf_identity", label: "OSF Identity (optional Nexus link)" },
          ...activeAudit.requirements.map(r => ({ key: r.key, label: r.label }))
        ];
        const sig = linkDefs.map(d => `${d.key}:${d.label}`).join("|");
        if (depLinksHost.dataset.reqSig !== sig) {
          depLinksHost.dataset.reqSig = sig;
          depLinksHost.replaceChildren(
            ...linkDefs.map(def => {
              const curVal = state.dependencyUrls[def.key] || "";
              const errEl = el("div", { className: "dep-link-err hidden", text: "Enter a full Nexus / web URL starting with http(s)." });
              const input = el("input", {
                type: "url",
                className: "input",
                placeholder: "Paste Nexus mod URL (nexusmods.com/starfield/mods/...)",
                value: curVal,
                "data-dep-url-key": def.key,
                onInput: e => {
                  const val = e.target.value;
                  state.dependencyUrls[def.key] = val;
                  const bad = Boolean(val.trim()) && !validator.sanitizeDependencyUrl(val);
                  input.classList.toggle("url-invalid", bad);
                  errEl.classList.toggle("hidden", !bad);
                  state.lastBuilt = null;
                  const curEval = evaluatePackState();
                  $("bbcode-preview").textContent = curEval.ready
                    ? buildCurrentBbcode(curEval)
                    : "Assign at least one preset to generate Nexus Mods BBCode.";
                }
              });
              const bad = Boolean(curVal.trim()) && !validator.sanitizeDependencyUrl(curVal);
              input.classList.toggle("url-invalid", bad);
              errEl.classList.toggle("hidden", !bad);
              return el("div", { className: "dep-link-field" },
                el("label", { text: def.label }),
                input,
                errEl
              );
            })
          );
        }
      } else {
        depLinksDetails.classList.add("hidden");
        depLinksHost.dataset.reqSig = "";
        depLinksHost.replaceChildren();
      }
    }

    const distToggle = $("dist-toggle");
    const distBox = $("dist-option-box");
    const distHint = $("dist-hint");
    const allRefOnly = state.slots.length > 0 && state.slots.every(s => s.isReferenceOnly);
    const detectedRefCount = state.slots.filter(s => s.referenceDetected && !s.isReferenceOnly).length;
    const distActive = Boolean(state.distributionMode || allRefOnly);
    if (distToggle) {
      distToggle.disabled = allRefOnly;
      distToggle.checked = distActive;
    }
    if (distBox) {
      distBox.classList.toggle("active", distActive);
    }
    if (distHint) {
      if (allRefOnly) {
        distHint.textContent = "This reopened pack uses .ref pointers to Data\\SFSE\\Plugins\\Chargen\\Presets\\ — edits will export as .ref pointers.";
      } else if (state.distributionMode) {
        distHint.textContent = "Enabled — exports tiny .ref pointers to Data\\SFSE\\Plugins\\Chargen\\Presets\\ instead of copying presets. Updates to the original preset mod carry forward automatically.";
      } else if (detectedRefCount > 0) {
        distHint.textContent = `Detected ${detectedRefCount} preset${detectedRefCount === 1 ? "" : "s"} from SFSE\\Plugins\\Chargen\\Presets\\ — enable this to ship a Distribution Pack without copying the original files.`;
      } else {
        distHint.textContent = "Exports tiny .ref pointers to Data\\SFSE\\Plugins\\Chargen\\Presets\\ instead of copying preset files — no asset redistribution and updates carry forward.";
      }
    }

    const canFomod = evalState.validSlots.length >= 2;
    const fomodActive = canFomod && state.includeFomod;
    const fomodToggle = $("fomod-toggle");
    const fomodBox = $("fomod-option-box");
    const fomodHint = $("fomod-hint");
    if (fomodToggle) {
      fomodToggle.disabled = !canFomod;
      fomodToggle.checked = fomodActive;
    }
    if (fomodBox) {
      fomodBox.classList.toggle("active", fomodActive);
    }
    if (fomodHint) {
      fomodHint.textContent = !canFomod
        ? "Add 2+ assigned NPCs to enable per-NPC checkboxes in MO2 & Vortex."
        : (fomodActive
            ? `Enabled for ${evalState.validSlots.length} NPCs — players can check/uncheck NPCs by name in MO2 & Vortex. Manual extraction still works.`
            : "Optional: adds a MO2 / Vortex FOMOD wizard so players can choose which NPCs to install by name.");
    }

    const liveActive = Boolean(bridge && bridge.isActive());
    const saveMo2Btn = $("save-to-mo2-btn");
    const saveMo2ConfirmHost = $("save-mo2-confirm-host");
    if (saveMo2Btn) {
      saveMo2Btn.classList.toggle("hidden", !liveActive);
      const saveAsMod = Boolean(state.liveStatus && state.liveStatus.saveAsMo2Mod);
      saveMo2Btn.disabled = !liveActive || !evalState.ready || state.busy;
      saveMo2Btn.textContent = state.busy
        ? "Saving…"
        : (evalState.ready
            ? (saveAsMod ? `Save "${state.packName}" as MO2 Mod` : `Save "${state.packName}" to MO2 / Data`)
            : (saveAsMod ? "Save Pack as MO2 Mod" : "Save Pack to MO2 / Data"));
    }
    if (saveMo2ConfirmHost) {
      saveMo2ConfirmHost.replaceChildren();
      if (liveActive && state.pendingMo2Overwrite && state.pendingMo2Overwrite === state.packName && evalState.ready) {
        const saveAsMod = Boolean(state.liveStatus && state.liveStatus.saveAsMo2Mod);
        saveMo2ConfirmHost.appendChild(
          el("div", { className: "banner warn", id: "mo2-overwrite-confirm" },
            el("div", { className: "banner-row" },
              el("span", {
                className: "banner-text",
                text: saveAsMod
                  ? `MO2 mod "${state.packName}" already exists.`
                  : `Pack "${state.packName}" already exists in Data\\SFSE\\Plugins\\OSF\\Identity\\Packs\\.`
              }),
              el("div", { className: "banner-actions" },
                el("button", {
                  type: "button",
                  id: "confirm-mo2-overwrite-btn",
                  className: "btn btn-sm btn-primary",
                  disabled: state.busy,
                  onClick: () => savePackToMo2(true)
                }, "Confirm Overwrite"),
                el("button", {
                  type: "button",
                  id: "cancel-mo2-overwrite-btn",
                  className: "btn btn-sm btn-ghost",
                  onClick: () => { state.pendingMo2Overwrite = null; renderSidebar(); }
                }, "Cancel")
              )
            )
          )
        );
      }
    }

    const dlBtn = $("download-btn");
    dlBtn.classList.toggle("btn-primary", !liveActive);
    dlBtn.disabled = !evalState.ready || state.busy;
    dlBtn.textContent = state.busy
      ? "Building ZIP…"
      : (evalState.ready ? `Download ${state.packName}.zip${fomodActive ? " (FOMOD)" : ""}` : "Download MO2 / Vortex Pack (.zip)");

    const bbBtn = $("copy-bbcode-btn");
    bbBtn.disabled = !evalState.ready;
    $("bbcode-preview").textContent = evalState.ready
      ? buildCurrentBbcode(evalState)
      : "Assign at least one preset to generate Nexus Mods BBCode.";

    const fomodDetails = $("fomod-details");
    const fomodPreview = $("fomod-preview");
    if (fomodDetails && fomodPreview) {
      const showFomodXml = fomodActive && evalState.packCheck.ok;
      fomodDetails.classList.toggle("hidden", !showFomodXml);
      if (showFomodXml) {
        const packedItems = evalState.validSlots.map(getSlotPackedItem);
        fomodPreview.textContent = fomod.buildFomodModuleConfigXml(state.packName, packedItems, getAuthorMeta());
      } else {
        fomodPreview.textContent = "";
      }
    }

    const preview = $("tree-preview");
    if (evalState.validSlots.length > 0 && evalState.packCheck.ok) {
      preview.textContent = buildArchiveEntries(state.packName, evalState.validSlots).map(e => e.name).join("\n");
    } else {
      preview.textContent = state.distributionMode
        ? "SFSE/Plugins/OSF/Identity/Packs/<PackName>/<Plugin>/<LocalFormID>.ref"
        : "SFSE/Plugins/OSF/Identity/Packs/<PackName>/<Plugin>/<LocalFormID>.json";
    }

    const nextHost = $("next-steps-host");
    nextHost.replaceChildren();
    if (state.lastBuilt) {
      if (state.lastBuilt.savedToMo2) {
        if (state.lastBuilt.mo2ModCreated) {
          nextHost.appendChild(
            el("div", { className: "next-steps", role: "status" },
              el("h3", { text: `✓ Saved MO2 mod "${state.lastBuilt.mo2ModName || state.lastBuilt.packName}"` }),
              el("ol", null,
                el("li", null,
                  el("strong", { text: "Mod folder: " }),
                  el("code", { text: state.lastBuilt.destDir })
                ),
                el("li", null,
                  el("strong", { text: "Mod Organizer 2: " }),
                  state.lastBuilt.mo2ModEnabled
                    ? "Created and enabled directly in your MO2 mod list (no Overwrite cleanup needed)."
                    : "Created in your MO2 mods folder — enable it in MO2's left pane."
                ),
                el("li", null, el("strong", { text: "Launch Starfield: " }), "Start Starfield through SFSE to verify your appearance pack in game.")
              )
            )
          );
        } else {
          nextHost.appendChild(
            el("div", { className: "next-steps", role: "status" },
              el("h3", { text: `✓ Saved "${state.lastBuilt.packName}" to Data` }),
              el("ol", null,
                el("li", null,
                  el("strong", { text: "Written to: " }),
                  el("code", { text: state.lastBuilt.destDir || `Data\\SFSE\\Plugins\\OSF\\Identity\\Packs\\${state.lastBuilt.packName}` })
                ),
                el("li", null,
                  el("strong", { text: state.lastBuilt.usvfsDetected ? "Organize in MO2: " : "Ready in Starfield: " }),
                  state.lastBuilt.usvfsDetected
                    ? "New files written under MO2 land in Overwrite (or update the owning mod). Right-click Overwrite → Create Mod in MO2 to keep packs separated."
                    : "Pack is already in place inside your Starfield Data folder."
                ),
                el("li", null, el("strong", { text: "Finish & launch: " }), `Click '${state.lastBuilt.usvfsDetected ? "Finish & Unlock MO2" : "Finish"}' above, then launch Starfield through SFSE.`)
              )
            )
          );
        }
      } else {
        nextHost.appendChild(
          el("div", { className: "next-steps", role: "status" },
            el("h3", { text: `✓ ${state.lastBuilt.fileName} is ready` }),
            el("ol", null,
              el("li", null,
                el("strong", { text: "Test in MO2 / Vortex: " }),
                state.lastBuilt.includeFomod
                  ? "Install the ZIP — MO2/Vortex will open the per-NPC FOMOD selector automatically (all NPCs pre-checked)."
                  : "Install the ZIP and enable it alongside OSF Identity and any listed mods."
              ),
              el("li", null, el("strong", { text: "Restart Starfield: " }), "Fully quit and relaunch through SFSE to verify in game."),
              el("li", null, el("strong", { text: "Publish or edit later: " }), "Upload the ZIP straight to Nexus—or drop it back here anytime to edit.")
            )
          )
        );
      }
    }
  }

  // --- Log Inspector ---
  async function loadLogFile(file) {
    try {
      const text = await file.text();
      state.logFileName = file.name;
      $("log-paste").value = text;
      state.logReport = logInspector.parseIdentityLog(text, CATALOG);
      renderLogResults();
    } catch (e) {
      state.logReport = null;
      $("log-results").replaceChildren(el("div", { className: "banner err", text: `Could not read log: ${e.message}` }));
    }
  }

  function renderLogResults() {
    const host = $("log-results");
    host.replaceChildren();
    const r = state.logReport;
    if (!r) return;

    const winCount = r.overview ? r.overview.winning : r.winners.length;
    const shadowCount = r.overview ? r.overview.shadowed : r.shadowed.length;
    const runtimeWarnCount = (r.runtimeWarnings || []).length;
    const issueCount = r.issues.length + r.critical.length + runtimeWarnCount;

    host.appendChild(
      el("div", { className: "stats-grid" },
        el("div", { className: "stat-card" },
          el("div", { className: "stat-label", text: "Selected or Shadowed" }),
          el("div", { className: "stat-num", text: String(winCount + shadowCount) })
        ),
        el("div", { className: "stat-card" },
          el("div", { className: "stat-label", text: "Active Winners" }),
          el("div", { className: `stat-num${winCount > 0 ? " ok" : ""}`, text: String(winCount) })
        ),
        el("div", { className: "stat-card" },
          el("div", { className: "stat-label", text: "Unevaluated Presets" }),
          el("div", { className: `stat-num${shadowCount > 0 ? " warn" : ""}`, text: String(shadowCount) })
        ),
        el("div", { className: "stat-card" },
          el("div", { className: "stat-label", text: "Skipped / Errors" }),
          el("div", { className: `stat-num${issueCount > 0 ? " err" : " ok"}`, text: String(issueCount) })
        )
      )
    );

    const statusLine = r.runtimeDisabled
      ? "OSF Identity disabled itself or refused to load (see critical errors below)."
      : (r.noValidAssignments
          ? (r.armed
              ? `OSF Identity ${r.version ? "v" + r.version + " " : ""}loaded with no active packs; runtime armed for Studio/Manager.`
              : "OSF Identity loaded, but found no valid appearance packs to apply.")
          : (r.armed
              ? `OSF Identity ${r.version ? "v" + r.version + " " : ""}armed cleanly${r.startupApply ? ` (${r.startupApply.ready} ready, ${r.startupApply.awaitingAVM} awaiting face composite, ${r.startupApply.failed} failed)` : ""}.`
              : `Parsed ${r.lineCount} log line(s)${state.logFileName ? " from " + state.logFileName : ""}.`));
    host.appendChild(el("div", { className: `banner ${r.runtimeDisabled ? "err" : (r.armed && !r.noValidAssignments ? "ok" : "warn")}`, text: statusLine }));

    if (r.critical.length > 0) {
      const sec = el("div", { className: "log-section" }, el("h3", { text: `Critical / Engine Errors (${r.critical.length})` }));
      for (const line of r.critical) {
        sec.appendChild(el("div", { className: "log-item err" }, el("code", { text: line })));
      }
      host.appendChild(sec);
    }

    if (r.shadowed.length > 0) {
      const sec = el("div", { className: "log-section" }, el("h3", { text: `Shadowed Presets (${r.shadowed.length})` }));
      for (const s of r.shadowed) {
        const who = s.npcName ? `${s.npcName} (${s.plugin}:${s.localFormId})` : `${s.plugin}:${s.localFormId}`;
        sec.appendChild(
          el("div", { className: "log-item warn" },
            el("div", null, el("strong", { text: who }), " — pack ", el("code", { text: s.losingPack }), " lost to ", el("code", { text: s.winningPack })),
            el("div", { className: "log-item-hint", text: `Fix: ${s.hint}` })
          )
        );
      }
      sec.appendChild(
        el("div", { className: "banner info" },
          el("div", { className: "banner-row" },
            el("span", {
              className: "banner-text",
              text: "The scanner stops after the first usable look for each NPC. It checks a shadowed preset if you select it in the manager."
            }),
            el("button", {
              type: "button",
              className: "btn btn-sm",
              onClick: () => switchView("builder")
            }, "Open Pack Builder")
          )
        )
      );
      host.appendChild(sec);
    }

    if (r.issues.length > 0) {
      const sec = el("div", { className: "log-section" }, el("h3", { text: `Skipped & Rejected Presets (${r.issues.length})` }));
      for (const iss of r.issues) {
        const title = iss.npcName ? `${iss.npcName} — ${iss.preset}` : iss.preset;
        sec.appendChild(
          el("div", { className: "log-item err" },
            el("div", null, el("strong", { text: title }), " ", el("span", { className: "pill err", text: iss.code })),
            el("div", { style: "margin-top:3px;color:var(--sub);", text: `${iss.detail}${iss.value ? ` (${iss.value})` : ""}` }),
            el("div", { className: "log-item-hint", text: `Fix: ${iss.hint}` })
          )
        );
      }
      host.appendChild(sec);
    }

    if (r.runtimeWarnings && r.runtimeWarnings.length > 0) {
      const sec = el("div", { className: "log-section" }, el("h3", { text: `Runtime Warnings (${r.runtimeWarnings.length})` }));
      for (const line of r.runtimeWarnings) {
        sec.appendChild(el("div", { className: "log-item warn" }, el("code", { text: line })));
      }
      host.appendChild(sec);
    }

    if (r.winners.length > 0) {
      const sec = el("div", { className: "log-section" }, el("h3", { text: `Active Winning Assignments (${r.winners.length})` }));
      for (const w of r.winners) {
        const who = w.npcName ? `${w.npcName} (${w.plugin}:${w.localFormId})` : `${w.plugin}:${w.localFormId}`;
        sec.appendChild(
          el("div", { className: "log-item ok" },
            el("strong", { text: who }), " ← ", el("code", { text: w.pack }), " (", el("code", { text: w.preset }), ")"
          )
        );
      }
      host.appendChild(sec);
    } else if (winCount > 0) {
      const sec = el("div", { className: "log-section" }, el("h3", { text: `Active Winning Assignments (${winCount})` }));
      sec.appendChild(
        el("div", { className: "banner info", text: `Release builds log the total active winner count (${winCount}) and conflict winners, while omitting per-NPC non-conflicting winner lines. Use osf-pack-maker.ps1 -CheckConflicts to inspect every installed pack offline.` })
      );
      host.appendChild(sec);
    }
  }

  // --- Live MO2 / USVFS Load-Order Bridge ---
  function normalizeTexKey(tex) {
    return validator.foldAscii(String(tex || "").replace(/\\/g, "/").replace(/^\/+/, ""));
  }

  function targetLiveKey(plugin, localFormId) {
    const parsed = validator.parseLocalFormId(localFormId);
    if (parsed === null) return "";
    return `${validator.foldAscii(plugin)}:${validator.formatLocalFormId(parsed)}`;
  }

  function getLivePluginBadge(pluginName) {
    if (!bridge || !bridge.isActive()) return null;
    const st = state.liveCheck.plugins[validator.foldAscii(pluginName)];
    return st ? bridge.summarizePluginStatus(st) : null;
  }

  function getLiveTextureBadge(texPath) {
    if (!bridge || !bridge.isActive()) return null;
    const st = state.liveCheck.textures[normalizeTexKey(texPath)];
    return st ? bridge.summarizeTextureStatus(st) : null;
  }

  function getLiveTargetConflict(target) {
    if (!bridge || !bridge.isActive() || !target) return null;
    const key = targetLiveKey(target.plugin, target.localFormId);
    return key ? (state.liveCheck.targets[key] || null) : null;
  }

  function updateEnvBadge() {
    const badge = $("mode-env-badge");
    if (!badge || !bridge) return;
    if (bridge.isActive()) {
      badge.className = "offline-badge live";
      if (state.liveStatus && state.liveStatus.nativeMo2Plugin) {
        badge.textContent = "MO2 Plugin · Live";
      } else if (state.liveStatus && state.liveStatus.usvfsDetected) {
        badge.textContent = "MO2 Virtual Data · Live";
      } else {
        badge.textContent = "Live Starfield Data";
      }
    } else if (bridge.wasConnected() && bridge.isDisconnected()) {
      badge.className = "offline-badge";
      badge.textContent = "MO2 Bridge Closed · Offline Mode";
    }
    const liveLogBtn = $("log-load-live-btn");
    const browseLogBtn = $("log-browse-btn");
    const showLiveLog = Boolean(bridge.isActive() && state.liveStatus && state.liveStatus.logAvailable);
    if (liveLogBtn) liveLogBtn.classList.toggle("hidden", !showLiveLog);
    if (browseLogBtn) browseLogBtn.classList.toggle("btn-primary", !showLiveLog);
  }

  function collectLiveAssetRequest() {
    const plugins = new Map();
    const textures = new Map();
    const targets = new Map();

    for (const s of state.slots) {
      if (!s.validation || !s.validation.ok) continue;
      const meta = s.validation.meta;
      for (const dep of (meta.thirdPartyDeps || [])) {
        const k = validator.foldAscii(dep);
        if (!plugins.has(k)) plugins.set(k, dep);
      }
      for (const dlc of (meta.textureDlcPlugins || [])) {
        const k = validator.foldAscii(dlc);
        if (!plugins.has(k)) plugins.set(k, dlc);
      }
      for (const tex of (meta.customTextures || [])) {
        const k = normalizeTexKey(tex);
        if (!textures.has(k)) textures.set(k, tex);
      }
      if (s.target && s.target.plugin) {
        const pk = validator.foldAscii(s.target.plugin);
        if (!plugins.has(pk)) plugins.set(pk, s.target.plugin);
        const tk = targetLiveKey(s.target.plugin, s.target.localFormId);
        if (tk && !targets.has(tk)) {
          targets.set(tk, {
            plugin: s.target.plugin,
            localFormId: validator.formatLocalFormId(validator.parseLocalFormId(s.target.localFormId))
          });
        }
      }
    }

    return {
      packName: state.packName || "",
      plugins: [...plugins.values()],
      textures: [...textures.values()],
      targets: [...targets.values()]
    };
  }

  async function runLiveAssetCheckNow(force) {
    if (!bridge || !bridge.isActive()) return;
    const req = collectLiveAssetRequest();
    const sig = JSON.stringify(req);
    if (!force && sig === state.liveCheckSig) return;
    state.liveCheckSig = sig;

    if (req.plugins.length === 0 && req.textures.length === 0 && req.targets.length === 0) {
      const hadAny = (
        Object.keys(state.liveCheck.plugins).length > 0 ||
        Object.keys(state.liveCheck.textures).length > 0 ||
        Object.keys(state.liveCheck.targets).length > 0
      );
      state.liveCheck = { plugins: {}, textures: {}, targets: {} };
      if (hadAny) {
        renderCardsList();
        renderSidebar();
      }
      return;
    }

    const seq = ++state.liveCheckSeq;
    try {
      const res = await bridge.checkAssets(req);
      if (seq !== state.liveCheckSeq || !bridge.isActive()) return;
      const pluginsMap = {};
      for (const p of (res.plugins || [])) {
        pluginsMap[validator.foldAscii(p.plugin)] = p.status;
      }
      const texturesMap = {};
      for (const t of (res.textures || [])) {
        texturesMap[normalizeTexKey(t.texture)] = t.status;
      }
      const targetsMap = {};
      for (const tg of (res.targets || [])) {
        targetsMap[tg.targetKey] = tg;
      }
      state.liveCheck = { plugins: pluginsMap, textures: texturesMap, targets: targetsMap };

      const activeEl = document.activeElement;
      const insideCards = Boolean(activeEl && activeEl.closest && activeEl.closest("#preset-cards"));
      if (!insideCards) {
        renderCardsList();
      }
      renderSidebar();
    } catch (_e) {
      // Transient error or bridge closed; leave existing badges alone
    }
  }

  function scheduleLiveAssetCheck(force) {
    if (!bridge || !bridge.isActive()) return;
    if (state.liveCheckTimer) clearTimeout(state.liveCheckTimer);
    state.liveCheckTimer = setTimeout(() => {
      state.liveCheckTimer = null;
      runLiveAssetCheckNow(Boolean(force));
    }, force ? 0 : 60);
  }

  async function initLiveBridge() {
    if (!bridge || !bridge.isActive()) return;
    updateEnvBadge();
    renderMo2BridgeBar();
    try {
      const [status, presets] = await Promise.all([bridge.getStatus(), bridge.listPresets()]);
      if (!bridge.isActive()) return;
      state.liveStatus = status;
      state.livePresets = presets || [];
      updateEnvBadge();
      renderMo2BridgeBar();
      renderMo2PluginSelect();
      renderSidebar();
      await runLiveAssetCheckNow(true);
    } catch (e) {
      setToast("err", `Could not reach MO2 live bridge: ${e.message}`);
    }
  }

  async function refreshLiveBridge() {
    if (!bridge || !bridge.isActive()) return;
    try {
      const [status, presets] = await Promise.all([bridge.getStatus(), bridge.listPresets()]);
      if (!bridge.isActive()) return;
      state.liveStatus = status;
      state.livePresets = presets || [];
      state.liveCheckSig = "";
      updateEnvBadge();
      renderMo2BridgeBar();
      renderMo2PluginSelect();
      await runLiveAssetCheckNow(true);
      setToast("ok", `Refreshed live load order (${status.enabledPluginCount} enabled plugins, ${(status.activePacks || []).length} active pack(s)).`);
    } catch (e) {
      setToast("err", `Could not refresh live load order: ${e.message}`);
    }
  }

  async function importPresetFromBridge(presetItem) {
    if (!bridge || !bridge.isActive()) return;
    try {
      const bytes = await bridge.fetchPresetFile(presetItem.source, presetItem.name);
      const refPath = presetItem.source === "data" ? (presetItem.relPath || presetItem.name) : null;
      addPresetSlot(presetItem.name, bytes, presetItem.sourceLabel, null, refPath);
      state.lastBuilt = null;
      setToast("ok", `Loaded "${presetItem.name}" from ${presetItem.sourceLabel}.`);
      render();
    } catch (e) {
      setToast("err", e.message);
    }
  }

  async function importActivePackFromBridge(packInfo) {
    if (!bridge || !bridge.isActive() || !packInfo) return;
    try {
      let count = 0;
      for (const f of (packInfo.files || [])) {
        const bytes = await bridge.fetchPackFile(packInfo.packName, f.plugin, f.fileName);
        const ext = (f.fileName.split(".").pop() || "json").toLowerCase();
        addPresetSlot(f.fileName, bytes, null, {
          packName: packInfo.packName,
          plugin: f.plugin,
          localFormId: f.localFormId,
          ext
        });
        count++;
      }
      state.lastBuilt = null;
      setToast("ok", `Loaded active pack "${packInfo.packName}" (${count} preset${count === 1 ? "" : "s"}).`);
      render();
    } catch (e) {
      setToast("err", e.message);
    }
  }

  async function importAllActivePacksFromBridge() {
    if (!bridge || !bridge.isActive() || !state.liveStatus) return;
    const packs = state.liveStatus.activePacks || [];
    if (packs.length === 0) return;
    try {
      let total = 0;
      for (const packInfo of packs) {
        for (const f of (packInfo.files || [])) {
          const bytes = await bridge.fetchPackFile(packInfo.packName, f.plugin, f.fileName);
          const ext = (f.fileName.split(".").pop() || "json").toLowerCase();
          addPresetSlot(f.fileName, bytes, null, {
            packName: packInfo.packName,
            plugin: f.plugin,
            localFormId: f.localFormId,
            ext
          });
          total++;
        }
      }
      state.lastBuilt = null;
      setToast("ok", `Loaded ${packs.length} active MO2 packs (${total} presets) — resolve any overlapping NPCs below.`);
      render();
    } catch (e) {
      setToast("err", e.message);
    }
  }

  async function scanModPluginFromBridge(pluginName) {
    if (!bridge || !bridge.isActive() || !pluginName) return;
    try {
      const bytes = await bridge.fetchPluginFile(pluginName);
      let stringsMap = null;
      const plugMeta = (state.liveStatus && state.liveStatus.moddedPlugins || []).find(p => p.name === pluginName);
      if (!plugMeta || plugMeta.hasStrings) {
        const strBytes = await bridge.fetchPluginStrings(pluginName);
        if (strBytes && strBytes.byteLength > 0) {
          const strBuf = strBytes.buffer.slice(strBytes.byteOffset, strBytes.byteOffset + strBytes.byteLength);
          stringsMap = esm.parseStringsFile(strBuf);
        }
      }
      const plugBuf = bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.byteLength);
      const scanned = await esm.scanPluginBuffer(pluginName, plugBuf, { stringsMap });
      addScannedPlugin(scanned);
      setToast("ok", `Scanned "${scanned.plugin}" directly from MO2 (${scanned.npcs.length} modded NPC${scanned.npcs.length === 1 ? "" : "s"} added to picker).`);
      render();
    } catch (e) {
      setToast("err", e.message);
    }
  }

  async function loadLiveLogFromBridge(silentNotFound) {
    if (!bridge || !bridge.isActive()) return;
    try {
      const res = await bridge.fetchLog();
      state.logFileName = res.name || "OSF Identity.log";
      $("log-paste").value = res.text || "";
      state.logReport = logInspector.parseIdentityLog(res.text || "", CATALOG);
      renderLogResults();
    } catch (e) {
      if (!silentNotFound) {
        state.logReport = null;
        $("log-results").replaceChildren(el("div", { className: "banner err", text: `Could not load live log: ${e.message}` }));
      }
    }
  }

  function buildLoosePackFiles(packName, slots) {
    const files = [];
    const packedItems = [];
    for (const s of slots) {
      const fid = validator.formatLocalFormId(validator.parseLocalFormId(s.target.localFormId));
      const asRef = isSlotReferenceOutput(s);
      let refPath = "";
      if (asRef) {
        const refCheck = getSlotReferenceCheck(s);
        if (!refCheck.ok) {
          throw new Error(refCheck.error);
        }
        refPath = refCheck.path;
        files.push({ relPath: `${s.target.plugin}/${fid}.ref`, data: `${refPath}\n` });
      } else {
        const ext = s.validation.meta.format;
        files.push({ relPath: `${s.target.plugin}/${fid}.${ext}`, data: s.bytes });
      }
      packedItems.push({
        sourceFileName: s.fileName,
        meta: s.validation.meta,
        inspection: s.inspection,
        target: s.target,
        referencePath: refPath
      });
    }
    const readme = validator.buildPackReadme(
      packName,
      packedItems,
      { ...getAuthorMeta(), includeFomod: false }
    );
    files.push({ relPath: "README.txt", data: readme });
    return files;
  }

  async function savePackToMo2(overwrite) {
    const evalState = evaluatePackState();
    if (!evalState.ready || state.busy || !bridge || !bridge.isActive()) return;

    state.busy = true;
    renderSidebar();
    try {
      const files = buildLoosePackFiles(state.packName, evalState.validSlots);
      const res = await bridge.savePack(state.packName, files, Boolean(overwrite));
      if (res.alreadyExists) {
        state.pendingMo2Overwrite = state.packName;
        setToast("warn", res.error || `Pack "${state.packName}" already exists. Click Confirm Overwrite to replace it.`);
      } else if (res.ok) {
        state.pendingMo2Overwrite = null;
        try {
          state.liveStatus = await bridge.getStatus();
          state.liveCheckSig = "";
        } catch (_e) {}
        state.lastBuilt = {
          fileName: state.packName,
          packName: state.packName,
          entryCount: res.fileCount,
          npcCount: evalState.validSlots.length,
          savedToMo2: true,
          destDir: res.destDir,
          usvfsDetected: Boolean(state.liveStatus && state.liveStatus.usvfsDetected),
          mo2ModCreated: Boolean(res.mo2ModCreated),
          mo2ModName: res.mo2ModName || state.packName,
          mo2ModEnabled: Boolean(res.mo2ModEnabled)
        };
        setToast("ok", res.mo2ModCreated
          ? `Saved MO2 mod "${res.mo2ModName || state.packName}" (${res.fileCount} files)${res.mo2ModEnabled ? " and enabled it in MO2" : ""}.`
          : `Saved "${state.packName}" (${res.fileCount} files) straight to ${res.destDir}.`);
      }
    } catch (e) {
      setToast("err", `Could not save pack to MO2 / Data: ${e.message}`);
    } finally {
      state.busy = false;
      render();
      if (bridge && bridge.isActive()) {
        runLiveAssetCheckNow(true);
      }
    }
  }

  async function disconnectLiveBridge() {
    if (!bridge || !bridge.isActive()) return;
    await bridge.shutdown();
    state.liveDrawer = null;
    state.pendingMo2Overwrite = null;
    state.liveCheck = { plugins: {}, textures: {}, targets: {} };
    state.liveCheckSig = "";
    updateEnvBadge();
    setToast("ok", "Live bridge closed — MO2 is unlocked. You can close this tab or continue offline.");
    render();
  }

  function renderMo2BridgeBar() {
    const host = $("mo2-bridge-host");
    if (!host) return;
    host.replaceChildren();
    if (!bridge || !bridge.wasConnected()) return;

    if (bridge.isDisconnected()) {
      const wasNative = Boolean(state.liveStatus && state.liveStatus.nativeMo2Plugin);
      host.appendChild(
        el("div", { id: "mo2-bridge-bar", className: "mo2-bar disconnected", role: "status" },
          el("div", { className: "mo2-bar-top" },
            el("div", { className: "mo2-bar-info" },
              el("div", {
                className: "mo2-bar-title",
                text: wasNative ? "MO2 Bridge Stopped — Offline Mode" : "MO2 Bridge Closed — MO2 is unlocked"
              }),
              el("div", {
                className: "mo2-bar-path",
                text: wasNative
                  ? "Re-open via Tools → OSF Identity Pack Maker in MO2 anytime, or continue offline."
                  : "You can close this browser tab, or keep editing and export a .zip offline."
              })
            )
          )
        )
      );
      return;
    }

    const st = state.liveStatus;
    const activePacks = (st && st.activePacks) || [];
    const presets = state.livePresets || [];

    const pills = [];
    if (st) {
      pills.push(el("span", {
        className: `pill ${st.osfIdentityInstalled ? "ok" : "err"}`,
        "data-mo2-osf-installed": String(Boolean(st.osfIdentityInstalled)),
        text: st.osfIdentityInstalled ? "OSF Identity.dll ✓" : "OSF Identity.dll missing"
      }));
      pills.push(el("span", { className: "pill ok", text: `${st.enabledPluginCount} enabled plugins` }));
      if (st.disabledPluginCount > 0) {
        pills.push(el("span", { className: "pill warn", text: `${st.disabledPluginCount} disabled` }));
      }
      if (!st.pluginsTxtFound) {
        pills.push(el("span", { className: "pill warn", text: "Plugins.txt not found" }));
      }
      pills.push(el("span", { className: "pill accent", text: `${activePacks.length} active pack${activePacks.length === 1 ? "" : "s"}` }));
      pills.push(el("span", { className: "pill", text: `${presets.length} CharGen preset${presets.length === 1 ? "" : "s"}` }));
    } else {
      pills.push(el("span", { className: "pill", text: "Scanning active load order…" }));
    }

    let drawerNode = null;
    if (st && state.liveDrawer === "presets") {
      const items = presets.length > 0
        ? presets.map(p =>
            el("div", { className: "mo2-drawer-item" },
              el("div", { style: "display:flex;align-items:center;gap:6px;flex-wrap:wrap;min-width:0;" },
                el("strong", { style: "color:var(--steel);", text: p.name }),
                el("span", { className: "pill", text: p.sourceLabel }),
                el("span", { style: "font-size:11.5px;color:var(--muted);", text: `${p.modified} · ${formatBytes(p.sizeBytes)}` })
              ),
              el("button", {
                type: "button",
                className: "btn btn-sm btn-primary",
                "data-mo2-add-preset": p.name,
                onClick: () => importPresetFromBridge(p)
              }, "+ Add")
            )
          )
        : [el("div", { className: "inspector-empty", text: "No exported CharGenMenu .json or CK .npc presets found in Data\\SFSE\\Plugins\\CharGenMenu\\Presets\\ or Documents." })];

      drawerNode = el("div", { id: "mo2-drawer-presets", className: "mo2-drawer" },
        el("div", { className: "mo2-drawer-head" },
          el("span", { text: `Exported CharGenMenu / CK Presets (${presets.length})` }),
          el("button", {
            type: "button",
            className: "btn btn-sm btn-ghost",
            onClick: () => { state.liveDrawer = null; renderMo2BridgeBar(); }
          }, "Close")
        ),
        el("div", { className: "mo2-drawer-list" }, ...items)
      );
    } else if (st && state.liveDrawer === "packs") {
      const items = activePacks.length > 0
        ? activePacks.map(pk =>
            el("div", { className: "mo2-drawer-item" },
              el("div", { style: "display:flex;align-items:center;gap:6px;flex-wrap:wrap;min-width:0;" },
                el("code", { style: "color:var(--steel);font-weight:600;", text: pk.packName }),
                el("span", { className: "pill accent", text: `${pk.presetCount} preset${pk.presetCount === 1 ? "" : "s"}` })
              ),
              el("button", {
                type: "button",
                className: "btn btn-sm",
                "data-mo2-load-pack": pk.packName,
                onClick: () => importActivePackFromBridge(pk)
              }, "Load Pack")
            )
          )
        : [el("div", { className: "inspector-empty", text: "No active appearance packs found in Data\\SFSE\\Plugins\\OSF\\Identity\\Packs\\." })];

      drawerNode = el("div", { id: "mo2-drawer-packs", className: "mo2-drawer" },
        el("div", { className: "mo2-drawer-head" },
          el("span", { text: `Active Packs in Virtual Data\\ (${activePacks.length})` }),
          el("div", { className: "banner-actions" },
            activePacks.length >= 2 ? el("button", {
              type: "button",
              id: "mo2-load-all-packs-btn",
              className: "btn btn-sm btn-primary",
              onClick: importAllActivePacksFromBridge
            }, `Load All Active Packs (${activePacks.length})`) : null,
            el("button", {
              type: "button",
              className: "btn btn-sm btn-ghost",
              onClick: () => { state.liveDrawer = null; renderMo2BridgeBar(); }
            }, "Close")
          )
        ),
        el("div", { className: "mo2-drawer-list" }, ...items)
      );
    }

    host.appendChild(
      el("div", { id: "mo2-bridge-bar", className: "mo2-bar", role: "region", "aria-label": "MO2 Live Load-Order Bridge" },
        el("div", { className: "mo2-bar-top" },
          el("div", { className: "mo2-bar-info" },
            el("div", { className: "mo2-bar-title" },
              el("span", { text: st ? st.modeLabel : "Connecting to Live Starfield Data…" })
            ),
            st && st.gameDataPath ? el("div", { className: "mo2-bar-path", text: st.gameDataPath }) : null,
            el("div", { className: "mo2-bar-pills" }, ...pills)
          ),
          el("div", { className: "mo2-bar-actions" },
            el("button", {
              type: "button",
              id: "mo2-toggle-presets-btn",
              className: `btn btn-sm${state.liveDrawer === "presets" ? " btn-primary" : ""}`,
              disabled: !st,
              onClick: () => {
                state.liveDrawer = state.liveDrawer === "presets" ? null : "presets";
                renderMo2BridgeBar();
              }
            }, `CharGen Presets (${presets.length})`),
            el("button", {
              type: "button",
              id: "mo2-toggle-packs-btn",
              className: `btn btn-sm${state.liveDrawer === "packs" ? " btn-primary" : ""}`,
              disabled: !st,
              onClick: () => {
                state.liveDrawer = state.liveDrawer === "packs" ? null : "packs";
                renderMo2BridgeBar();
              }
            }, `Active MO2 Packs (${activePacks.length})`),
            el("button", {
              type: "button",
              id: "mo2-refresh-btn",
              className: "btn btn-sm",
              onClick: refreshLiveBridge
            }, "Refresh"),
            el("button", {
              type: "button",
              id: "mo2-shutdown-btn",
              className: "btn btn-sm btn-ghost",
              title: st && st.nativeMo2Plugin
                ? "Stop the local bridge server inside Mod Organizer 2"
                : (st && st.usvfsDetected
                    ? "Stop the local helper process so Mod Organizer 2 unlocks immediately"
                    : "Stop the local helper process"),
              onClick: disconnectLiveBridge
            }, st && st.nativeMo2Plugin ? "Stop MO2 Bridge" : (st && st.usvfsDetected ? "Finish & Unlock MO2" : "Finish"))
          )
        ),
        drawerNode
      )
    );
  }

  function renderMo2PluginSelect() {
    const host = $("mo2-plugin-select-host");
    if (!host) return;
    host.replaceChildren();
    if (!bridge || !bridge.isActive() || !state.liveStatus) return;
    const mods = state.liveStatus.moddedPlugins || [];
    if (mods.length === 0) return;

    const sorted = [...mods].sort((a, b) => {
      if (a.status !== b.status) return a.status === "enabled" ? -1 : 1;
      return a.name.localeCompare(b.name);
    });
    if (!state.selectedMo2Plugin || !sorted.some(m => m.name === state.selectedMo2Plugin)) {
      state.selectedMo2Plugin = sorted[0].name;
    }

    const selectEl = el("select", {
      id: "mo2-plugin-select",
      className: "input",
      "aria-label": "Choose a modded plugin from active MO2 Data",
      onChange: e => { state.selectedMo2Plugin = e.target.value; }
    },
      ...sorted.map(mp =>
        el("option", {
          value: mp.name,
          text: `${mp.name} (${mp.status}${mp.hasStrings ? " · strings" : ""})`
        })
      )
    );
    selectEl.value = state.selectedMo2Plugin;

    host.appendChild(
      el("div", { className: "mo2-plugin-select-row" },
        selectEl,
        el("button", {
          type: "button",
          id: "mo2-scan-plugin-btn",
          className: "btn btn-sm btn-primary",
          onClick: () => scanModPluginFromBridge(selectEl.value)
        }, "Scan from MO2")
      )
    );
  }

  function render() {
    renderMo2BridgeBar();
    renderToast();
    renderSlots();
    renderMo2PluginSelect();
    renderPluginScanner();
    renderSidebar();
    scheduleLiveAssetCheck(false);
  }

  function wireEvents() {
    $("tab-builder").addEventListener("click", () => switchView("builder"));
    $("tab-log").addEventListener("click", () => switchView("log"));

    const dropzone = $("dropzone");
    const fileInput = $("file-input");
    const folderInput = $("folder-input");
    const pluginInput = $("plugin-input");

    dropzone.addEventListener("click", e => {
      if (e.target.closest("button")) return;
      fileInput.click();
    });
    dropzone.addEventListener("keydown", e => {
      if (e.target.closest("button")) return;
      if (e.key === "Enter" || e.key === " ") {
        e.preventDefault();
        fileInput.click();
      }
    });
    $("browse-btn").addEventListener("click", () => fileInput.click());
    $("browse-folder-btn").addEventListener("click", () => folderInput.click());
    $("scan-plugin-btn").addEventListener("click", () => pluginInput.click());

    fileInput.addEventListener("change", () => { handleDroppedFiles(fileInput.files); fileInput.value = ""; });
    folderInput.addEventListener("change", () => { handleDroppedFiles(folderInput.files); folderInput.value = ""; });
    pluginInput.addEventListener("change", () => { handleDroppedFiles(pluginInput.files); pluginInput.value = ""; });

    for (const evt of ["dragenter", "dragover"]) {
      dropzone.addEventListener(evt, e => { e.preventDefault(); dropzone.classList.add("dragover"); });
    }
    for (const evt of ["dragleave", "drop"]) {
      dropzone.addEventListener(evt, e => { e.preventDefault(); dropzone.classList.remove("dragover"); });
    }
    dropzone.addEventListener("drop", e => {
      if (e.dataTransfer && e.dataTransfer.files) handleDroppedFiles(e.dataTransfer.files);
    });

    // Log Inspector dropzone + paste
    const logDrop = $("log-dropzone");
    const logInput = $("log-input");
    logDrop.addEventListener("click", e => { if (!e.target.closest("button")) logInput.click(); });
    logDrop.addEventListener("keydown", e => {
      if (e.target.closest("button")) return;
      if (e.key === "Enter" || e.key === " ") { e.preventDefault(); logInput.click(); }
    });
    $("log-browse-btn").addEventListener("click", () => logInput.click());
    $("log-clear-btn").addEventListener("click", () => {
      state.logFileName = "";
      state.logReport = null;
      $("log-paste").value = "";
      renderLogResults();
    });
    logInput.addEventListener("change", () => {
      if (logInput.files && logInput.files[0]) loadLogFile(logInput.files[0]);
      logInput.value = "";
    });
    for (const evt of ["dragenter", "dragover"]) {
      logDrop.addEventListener(evt, e => { e.preventDefault(); logDrop.classList.add("dragover"); });
    }
    for (const evt of ["dragleave", "drop"]) {
      logDrop.addEventListener(evt, e => { e.preventDefault(); logDrop.classList.remove("dragover"); });
    }
    logDrop.addEventListener("drop", e => {
      if (e.dataTransfer && e.dataTransfer.files && e.dataTransfer.files[0]) loadLogFile(e.dataTransfer.files[0]);
    });
    $("log-paste").addEventListener("input", e => {
      const txt = e.target.value;
      state.logFileName = "";
      state.logReport = txt.trim() ? logInspector.parseIdentityLog(txt, CATALOG) : null;
      renderLogResults();
    });

    // Global drop fallback
    document.body.addEventListener("dragover", e => e.preventDefault());
    document.body.addEventListener("drop", e => {
      e.preventDefault();
      if (e.target.closest("#dropzone") || e.target.closest("#log-dropzone")) return;
      if (e.dataTransfer && e.dataTransfer.files && e.dataTransfer.files.length > 0) {
        if (state.activeView === "log") loadLogFile(e.dataTransfer.files[0]);
        else handleDroppedFiles(e.dataTransfer.files);
      }
    });

    $("pack-name").addEventListener("input", e => {
      state.packNameDirty = true;
      state.packName = e.target.value;
      state.pendingMo2Overwrite = null;
      state.lastBuilt = null;
      renderSidebar();
      scheduleLiveAssetCheck(false);
    });
    $("author-name").addEventListener("input", e => {
      state.author = e.target.value;
      updateSuggestedPackName();
      renderSidebar();
      scheduleLiveAssetCheck(false);
    });
    $("pack-version").addEventListener("input", e => { state.version = e.target.value; renderSidebar(); });
    $("pack-summary").addEventListener("input", e => { state.summary = e.target.value; renderSidebar(); });

    for (const prio of ["normal", "high", "low"]) {
      $(`prio-${prio}`).addEventListener("click", () => {
        state.priority = prio;
        if (state.packName) {
          state.packName = applyPriorityPrefix(state.packName, prio);
          $("pack-name").value = state.packName;
        }
        state.pendingMo2Overwrite = null;
        state.lastBuilt = null;
        renderSidebar();
        scheduleLiveAssetCheck(false);
      });
    }

    const distToggle = $("dist-toggle");
    if (distToggle) {
      distToggle.addEventListener("change", e => {
        state.distributionMode = e.target.checked;
        state.lastBuilt = null;
        render();
      });
    }
    $("fomod-toggle").addEventListener("change", e => {
      state.includeFomod = e.target.checked;
      state.lastBuilt = null;
      renderSidebar();
    });
    const saveMo2Btn = $("save-to-mo2-btn");
    if (saveMo2Btn) saveMo2Btn.addEventListener("click", () => savePackToMo2(false));
    const logLiveBtn = $("log-load-live-btn");
    if (logLiveBtn) logLiveBtn.addEventListener("click", () => loadLiveLogFromBridge(false));
    $("download-btn").addEventListener("click", downloadPack);
    $("copy-bbcode-btn").addEventListener("click", copyBbcode);
  }

  root.OSFPackMaker.app = {
    getState: () => state,
    buildArchiveEntries,
    evaluatePackState,
    buildCurrentBbcode,
    switchView
  };

  wireEvents();
  render();
  initLiveBridge();
})(typeof globalThis !== "undefined" ? globalThis : this);
