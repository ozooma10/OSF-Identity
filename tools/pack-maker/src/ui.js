/* OSF Identity Pack Maker — Interactive Browser UI (Nexus Author & Casual Flow + Log Inspector) */
(function (root) {
  "use strict";

  const { validator, zip, esm, logInspector } = root.OSFPackMaker;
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
    author: "",
    version: "",
    summary: "",
    toast: null,
    lastBuilt: null,
    busy: false,
    logFileName: "",
    logReport: null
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

  function escapeRegex(s) {
    return s.replace(/[.*+?^${}()|[\]\\]/g, "\\$&");
  }

  function suggestNpcForPreset(fileName, meta) {
    if (!meta) return null;
    const stem = String(fileName || "").replace(/\.(json|npc)$/i, "");

    // If the filename itself is a known vanilla Starfield.esm local FormID (e.g. 00005983.json), match it directly.
    const parsedHex = validator.parseLocalFormId(stem);
    if (parsedHex !== null && parsedHex > 0) {
      const fidHex = validator.formatLocalFormId(parsedHex);
      const exactSf = catalogByTarget.get(`starfield.esm:${fidHex}`);
      if (exactSf && (!meta.sex || exactSf.s === meta.sex)) {
        return exactSf;
      }
    }

    const hay = `${stem} ${meta.presetName || ""}`.toLowerCase().replace(/[_\-.]+/g, " ");
    const candidates = getAllNpcs().filter(n => !meta.sex || n.s === meta.sex);
    const priorityOrder = candidates.filter(n => n.g === "companion" || n.g === "constellation" || n.g === "crew");
    for (const npc of priorityOrder) {
      const full = npc.n.toLowerCase();
      const first = full.split(" ")[0];
      if (hay.includes(full) || (first.length >= 4 && first !== "supervisor" && new RegExp(`\\b${escapeRegex(first)}\\b`).test(hay))) {
        return npc;
      }
    }
    for (const npc of candidates) {
      if (npc.g !== "named" && npc.g !== "mod") continue;
      const full = npc.n.toLowerCase();
      if (full.length >= 5 && hay.includes(full)) {
        return npc;
      }
    }
    return null;
  }

  function applyPriorityPrefix(baseName, priority) {
    const stripped = baseName.replace(/^(00_|zzz_)/i, "");
    const clean = validator.sanitizePackName(stripped || "My_Identity_Pack");
    if (priority === "high") return `00_${clean}`;
    if (priority === "low") return `zzz_${clean}`;
    return clean;
  }

  function getAuthorMeta() {
    return { author: state.author, version: state.version, summary: state.summary };
  }

  function updateSuggestedPackName() {
    if (state.packNameDirty) return;
    const assigned = state.slots.filter(s => s.validation.ok && s.target);
    let base = "";
    const authorPrefix = state.author.trim() ? `${validator.sanitizePackName(state.author.trim())}_` : "";

    if (assigned.length === 1) {
      const slot = assigned[0];
      const npcPart = slot.target.name || `${slot.target.plugin.replace(/\.(esm|esp|esl)$/i, "")}_${slot.target.localFormId}`;
      const stem = slot.fileName.replace(/\.(json|npc)$/i, "");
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
      const stem = state.slots[0].fileName.replace(/\.(json|npc)$/i, "");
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
      tag: raw.tag || "",
      editorId: raw.editorId || raw.e || "",
      manual: Boolean(raw.manual)
    };
  }

  function addPresetSlot(fileName, bytes, sourceArchive, packInfo) {
    const validation = validator.validatePresetFile(fileName, bytes, CATALOG);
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

    const slot = {
      id: state.nextId++,
      fileName,
      sourceArchive: sourceArchive || null,
      bytes,
      validation,
      target: preTarget,
      pickerOpen: !preTarget,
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
        if (!lower.endsWith(".json") && !lower.endsWith(".npc") &&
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
          const members = await zip.extractPresetsFromZip(buf);
          if (members.length === 0) {
            errors.push(`No .json or .npc preset files found inside "${f.name}".`);
          } else {
            for (const m of members) {
              addPresetSlot(m.fileName, m.bytes, f.name, m.packInfo);
              addedPresets++;
              if (m.packInfo) {
                reloadedPackCount++;
                reloadedPackName = m.packInfo.packName;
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
        addPresetSlot(f.name, bytes, null, relPackInfo);
        addedPresets++;
        if (relPackInfo) {
          reloadedPackCount++;
          reloadedPackName = relPackInfo.packName;
        }
      } catch (e) {
        errors.push(`Could not read "${f.name}": ${e.message}`);
      }
    }

    if (errors.length > 0) {
      setToast("err", errors[0]);
    } else if (warnings.length > 0) {
      setToast("warn", warnings[0]);
    } else if (reloadedPackCount > 0) {
      setToast("ok", `Reopened existing pack "${reloadedPackName}" (${reloadedPackCount} pre-assigned preset${reloadedPackCount === 1 ? "" : "s"}). Edit and re-download anytime.`);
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
    let hasUnassigned = false;
    let hasCompatError = false;

    for (const s of state.slots) {
      if (!s.validation.ok) {
        hasInvalidPreset = true;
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
      hasUnassigned,
      hasCompatError
    };
  }

  function buildArchiveEntries(packName, slots) {
    const entries = [];
    for (const s of slots) {
      const fid = validator.formatLocalFormId(validator.parseLocalFormId(s.target.localFormId));
      const ext = s.validation.meta.format;
      const path = `SFSE/Plugins/OSFIdentity/Packs/${packName}/${s.target.plugin}/${fid}.${ext}`;
      entries.push({ name: path, data: s.bytes });
    }
    const readme = validator.buildPackReadme(
      packName,
      slots.map(s => ({ sourceFileName: s.fileName, meta: s.validation.meta, target: s.target })),
      getAuthorMeta()
    );
    entries.push({
      name: `SFSE/Plugins/OSFIdentity/Packs/${packName}/README.txt`,
      data: readme
    });
    return entries;
  }

  function buildCurrentBbcode(evalState) {
    if (!evalState.ready) return "";
    return validator.buildNexusBbcode(
      state.packName,
      evalState.validSlots.map(s => ({ sourceFileName: s.fileName, meta: s.validation.meta, target: s.target })),
      getAuthorMeta()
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

      state.lastBuilt = {
        fileName,
        packName: state.packName,
        byteSize: zipBytes.byteLength,
        entryCount: entries.length,
        npcCount: evalState.validSlots.length
      };
      setToast("ok", `Downloaded ${fileName} (${formatBytes(zipBytes.byteLength)}) — ready for MO2, Vortex, or Nexus upload.`);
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
    if (matchable.length < 2) return;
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

  function renderSlots() {
    renderBatchBar();
    const host = $("preset-cards");
    const dropzone = $("dropzone");
    host.replaceChildren();
    dropzone.classList.toggle("compact", state.slots.length > 0);

    const dupKeys = getDuplicateTargetKeys();

    for (const slot of state.slots) {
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

      const hasError = !v.ok || (compat && !compat.ok) || isDuplicate;
      const isReady = v.ok && slot.target && !hasError;

      const card = el("article", {
        className: `preset-card${isReady ? " ready" : ""}${hasError ? " has-error" : ""}`,
        "data-slot-id": slot.id
      });

      card.appendChild(
        el("div", { className: "card-top" },
          el("div", { className: "card-title-row" },
            el("span", { className: "card-filename", text: slot.fileName }),
            el("span", { className: `pill ${v.ok ? "ok" : "err"}`, text: v.ok ? "✓ Valid" : "✕ Invalid" }),
            meta ? el("span", { className: "pill", text: meta.formatLabel }) : null,
            slot.sourceArchive ? el("span", { className: "pill", text: `from ${slot.sourceArchive}` }) : null
          ),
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
      );

      if (!v.ok) {
        for (const issue of v.issues) {
          card.appendChild(el("div", { className: "banner err" },
            el("strong", { text: "Cannot pack this file: " }),
            issue.message,
            " ",
            el("code", { text: `[${issue.code}]` })
          ));
        }
        host.appendChild(card);
        continue;
      }

      card.appendChild(
        el("div", { className: "card-meta" },
          el("span", { className: "pill accent", text: meta.sexLabel }),
          el("span", { className: "pill", text: meta.isHumanRace ? "HumanRace" : `Race: ${meta.raceRef}` }),
          el("span", { className: "pill", text: `${meta.headPartCount} headparts` }),
          el("span", { className: "pill", text: `${meta.tintLayerCount} face layers` }),
          meta.presetName ? el("span", { className: "pill", text: `Preset: ${meta.presetName}` }) : null
        )
      );

      if (meta.thirdPartyDeps && meta.thirdPartyDeps.length > 0) {
        card.appendChild(
          el("div", { className: "banner warn" },
            el("strong", { text: "Requires mod plugins: " }),
            el("code", { text: meta.thirdPartyDeps.join(", ") }),
            " — Enable these in MO2/Vortex and list them on Nexus, or OSF Identity will skip this preset."
          )
        );
      }

      if (meta.customTextures && meta.customTextures.length > 0) {
        card.appendChild(
          el("div", { className: "banner warn" },
            el("strong", { text: `Custom face texture${meta.customTextures.length === 1 ? "" : "s"} (${meta.customTextures.length}): ` }),
            el("code", { text: meta.customTextures.join(", ") }),
            " — Not in vanilla Starfield; list the skin/makeup texture mod as a Nexus requirement."
          )
        );
      }

      if (meta.extraFaceSliders && meta.extraFaceSliders.length > 0) {
        card.appendChild(
          el("div", { className: "banner warn" },
            el("strong", { text: `Needs extra face sliders (${meta.extraFaceSliders.length}): ` }),
            el("code", { text: meta.extraFaceSliders.join(", ") }),
            " — Not in the base game. Players need the face slider mod used to make this preset (such as Facial Preset Settings), or OSF Identity will skip it."
          )
        );
      }

      for (const w of meta.warnings || []) {
        card.appendChild(el("div", { className: "banner info", text: w }));
      }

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
                  el("code", { text: `${t.plugin} / ${t.localFormId}.${meta.format}` })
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

      host.appendChild(card);
    }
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
        ok: state.slots.length > 0 && !evalState.hasInvalidPreset,
        err: evalState.hasInvalidPreset,
        text: state.slots.length === 0
          ? "Drop at least one .json or .npc preset"
          : (evalState.hasInvalidPreset ? "Fix or remove invalid preset(s)" : `${state.slots.length} valid preset${state.slots.length === 1 ? "" : "s"} loaded`)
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

    // Author Preflight Audit
    const auditHost = $("pack-audit");
    auditHost.replaceChildren();
    if (evalState.validSlots.length > 0) {
      const auditEntries = evalState.validSlots.map(s => ({ meta: s.validation.meta, target: s.target }));
      const audit = validator.collectPackAudit(auditEntries);
      const reqLines = [];
      for (const p of audit.targetPlugins) reqLines.push(`${p} (target NPC plugin)`);
      for (const p of audit.assetPlugins) reqLines.push(`${p} (hair/headpart mod)`);
      for (const p of audit.textureDlcPlugins) reqLines.push(`${p} (face texture DLC)`);
      if (audit.customTextures.length > 0) {
        reqLines.push(`${audit.customTextures.length} custom loose face texture(s)`);
      }
      if (audit.extraFaceSliders.length > 0) {
        reqLines.push(`Face slider mod, such as Facial Preset Settings (${audit.extraSliderPresetCount} preset${audit.extraSliderPresetCount === 1 ? "" : "s"})`);
      }

      if (reqLines.length > 0) {
        auditHost.appendChild(
          el("div", { className: "banner warn" },
            el("strong", { text: "Nexus Requirements Audit:" }),
            el("div", { style: "margin-top:4px;font-family:var(--mono);font-size:11.8px;white-space:pre-line;", text: reqLines.join("\n") })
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

      if (evalState.packCheck.ok) {
        for (const hint of validator.checkPackNameHygiene(state.packName, auditEntries)) {
          auditHost.appendChild(el("div", { className: "banner info", text: hint }));
        }
      }
    }

    const dlBtn = $("download-btn");
    dlBtn.disabled = !evalState.ready || state.busy;
    dlBtn.textContent = state.busy
      ? "Building ZIP…"
      : (evalState.ready ? `Download ${state.packName}.zip` : "Download MO2 / Vortex Pack (.zip)");

    const bbBtn = $("copy-bbcode-btn");
    bbBtn.disabled = !evalState.ready;
    $("bbcode-preview").textContent = evalState.ready
      ? buildCurrentBbcode(evalState)
      : "Assign at least one preset to generate Nexus Mods BBCode.";

    const preview = $("tree-preview");
    if (evalState.validSlots.length > 0 && evalState.packCheck.ok) {
      preview.textContent = buildArchiveEntries(state.packName, evalState.validSlots).map(e => e.name).join("\n");
    } else {
      preview.textContent = "SFSE/Plugins/OSFIdentity/Packs/<PackName>/<Plugin>/<LocalFormID>.json";
    }

    const nextHost = $("next-steps-host");
    nextHost.replaceChildren();
    if (state.lastBuilt) {
      nextHost.appendChild(
        el("div", { className: "next-steps", role: "status" },
          el("h3", { text: `✓ ${state.lastBuilt.fileName} is ready` }),
          el("ol", null,
            el("li", null, el("strong", { text: "Test in MO2 / Vortex: " }), "Install the ZIP and enable it alongside OSF Identity and any listed mods."),
            el("li", null, el("strong", { text: "Restart Starfield: " }), "Fully quit and relaunch through SFSE to verify in game."),
            el("li", null, el("strong", { text: "Publish or edit later: " }), "Upload the ZIP straight to Nexus—or drop it back here anytime to edit.")
          )
        )
      );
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

    const validCount = r.overview ? r.overview.valid : r.winners.length;
    const winCount = r.overview ? r.overview.winning : r.winners.length;
    const shadowCount = r.overview ? r.overview.shadowed : r.shadowed.length;
    const runtimeWarnCount = (r.runtimeWarnings || []).length;
    const issueCount = r.issues.length + r.critical.length + runtimeWarnCount;

    host.appendChild(
      el("div", { className: "stats-grid" },
        el("div", { className: "stat-card" },
          el("div", { className: "stat-label", text: "Valid Presets" }),
          el("div", { className: "stat-num", text: String(validCount) })
        ),
        el("div", { className: "stat-card" },
          el("div", { className: "stat-label", text: "Active Winners" }),
          el("div", { className: `stat-num${winCount > 0 ? " ok" : ""}`, text: String(winCount) })
        ),
        el("div", { className: "stat-card" },
          el("div", { className: "stat-label", text: "Shadowed Packs" }),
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
      : (r.armed
          ? `OSF Identity ${r.version ? "v" + r.version + " " : ""}armed cleanly${r.startupApply ? ` (${r.startupApply.ready} ready, ${r.startupApply.awaitingAVM} awaiting face composite, ${r.startupApply.failed} failed)` : ""}.`
          : (r.noValidAssignments
              ? "OSF Identity loaded, but found no valid appearance packs to apply."
              : `Parsed ${r.lineCount} log line(s)${state.logFileName ? " from " + state.logFileName : ""}.`));
    host.appendChild(el("div", { className: `banner ${r.runtimeDisabled ? "err" : (r.armed ? "ok" : "warn")}`, text: statusLine }));

    if (r.critical.length > 0) {
      const sec = el("div", { className: "log-section" }, el("h3", { text: `Critical / Engine Errors (${r.critical.length})` }));
      for (const line of r.critical) {
        sec.appendChild(el("div", { className: "log-item err" }, el("code", { text: line })));
      }
      host.appendChild(sec);
    }

    if (r.shadowed.length > 0) {
      const sec = el("div", { className: "log-section" }, el("h3", { text: `Alphabetically Shadowed Packs (${r.shadowed.length})` }));
      for (const s of r.shadowed) {
        const who = s.npcName ? `${s.npcName} (${s.plugin}:${s.localFormId})` : `${s.plugin}:${s.localFormId}`;
        sec.appendChild(
          el("div", { className: "log-item warn" },
            el("div", null, el("strong", { text: who }), " — pack ", el("code", { text: s.losingPack }), " lost to ", el("code", { text: s.winningPack })),
            el("div", { className: "log-item-hint", text: `Fix: ${s.hint}` })
          )
        );
      }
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

  function render() {
    renderToast();
    renderSlots();
    renderPluginScanner();
    renderSidebar();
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
      state.lastBuilt = null;
      renderSidebar();
    });
    $("author-name").addEventListener("input", e => {
      state.author = e.target.value;
      updateSuggestedPackName();
      renderSidebar();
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
        state.lastBuilt = null;
        renderSidebar();
      });
    }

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
})(typeof globalThis !== "undefined" ? globalThis : this);
