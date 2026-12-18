// Zero-dependency headless Edge (CDP) UI, interaction, and layout test for OSF-Identity-Pack-Maker.html.
"use strict";

const assert = require("node:assert/strict");
const { spawn } = require("node:child_process");
const fs = require("node:fs");
const os = require("node:os");
const path = require("node:path");
const { pathToFileURL } = require("node:url");

const repoRoot = path.resolve(__dirname, "..", "..");
const htmlPath = path.join(repoRoot, "tools", "pack-maker", "OSF-Identity-Pack-Maker.html");
const zipMod = require(path.join(repoRoot, "tools", "pack-maker", "src", "zip.js"));

function findBrowser() {
  const candidates = [
    process.env.OSF_BROWSER_PATH,
    "C:\\Program Files (x86)\\Microsoft\\Edge\\Application\\msedge.exe",
    "C:\\Program Files\\Microsoft\\Edge\\Application\\msedge.exe",
    "C:\\Program Files\\Google\\Chrome\\Application\\chrome.exe",
    "C:\\Program Files (x86)\\Google\\Chrome\\Application\\chrome.exe"
  ].filter(Boolean);
  for (const c of candidates) {
    if (fs.existsSync(c)) return c;
  }
  return null;
}

class CDPClient {
  constructor(wsUrl) {
    this.ws = new WebSocket(wsUrl);
    this.nextId = 1;
    this.pending = new Map();
    this.listeners = new Map();
    this.ready = new Promise((resolve, reject) => {
      this.ws.addEventListener("open", resolve);
      this.ws.addEventListener("error", reject);
    });
    this.ws.addEventListener("message", ev => {
      const msg = JSON.parse(ev.data);
      if (msg.id && this.pending.has(msg.id)) {
        const { resolve, reject } = this.pending.get(msg.id);
        this.pending.delete(msg.id);
        if (msg.error) reject(new Error(`${msg.error.message} (${msg.error.code})`));
        else resolve(msg.result);
      } else if (msg.method) {
        const list = this.listeners.get(msg.method) || [];
        for (const fn of list) fn(msg.params);
      }
    });
  }
  on(method, fn) {
    if (!this.listeners.has(method)) this.listeners.set(method, []);
    this.listeners.get(method).push(fn);
  }
  async send(method, params = {}) {
    await this.ready;
    const id = this.nextId++;
    return new Promise((resolve, reject) => {
      this.pending.set(id, { resolve, reject });
      this.ws.send(JSON.stringify({ id, method, params }));
    });
  }
  async eval(expression) {
    const res = await this.send("Runtime.evaluate", {
      expression,
      awaitPromise: true,
      returnByValue: true
    });
    if (res.exceptionDetails) {
      throw new Error("Page JS error: " + (res.exceptionDetails.exception?.description || res.exceptionDetails.text));
    }
    return res.result ? res.result.value : undefined;
  }
  close() {
    try { this.ws.close(); } catch (_e) {}
  }
}

async function waitForDevTools(port, timeoutMs = 10000) {
  const deadline = Date.now() + timeoutMs;
  while (Date.now() < deadline) {
    try {
      const resp = await fetch(`http://127.0.0.1:${port}/json/list`);
      if (resp.ok) {
        const targets = await resp.json();
        const page = targets.find(t => t.type === "page" && t.webSocketDebuggerUrl);
        if (page) return page;
      }
    } catch (_e) {}
    await new Promise(r => setTimeout(r, 120));
  }
  throw new Error("Timed out waiting for headless browser DevTools endpoint");
}

function buildMinimalSmallEsm() {
  const u16 = v => { const b = Buffer.alloc(2); b.writeUInt16LE(v, 0); return b; };
  const u32 = v => { const b = Buffer.alloc(4); b.writeUInt32LE(v >>> 0, 0); return b; };
  const field = (tag, buf) => Buffer.concat([Buffer.from(tag, "ascii"), u16(buf.length), buf]);
  const rec = (tag, fid, body, fl = 0) => {
    const h = Buffer.alloc(24);
    h.write(tag, 0, 4, "ascii");
    h.writeUInt32LE(body.length, 4);
    h.writeUInt32LE(fl >>> 0, 8);
    h.writeUInt32LE(fid >>> 0, 12);
    h.writeUInt16LE(582, 20);
    return Buffer.concat([h, body]);
  };
  const grup = (lbl, items) => {
    const body = Buffer.concat(items);
    const h = Buffer.alloc(24);
    h.write("GRUP", 0, 4, "ascii");
    h.writeUInt32LE(24 + body.length, 4);
    h.write(lbl, 8, 4, "ascii");
    return Buffer.concat([h, body]);
  };
  const tes4 = rec("TES4", 0, Buffer.concat([
    field("HEDR", Buffer.concat([Buffer.alloc(4), u32(2), u32(0x01000802)])),
    field("MAST", Buffer.from("Starfield.esm\0")),
    field("DATA", Buffer.alloc(8))
  ]), 0x101);
  const npc = rec("NPC_", 0x01000801, Buffer.concat([
    field("EDID", Buffer.from("Custom_Follower_Lyra\0")),
    field("FULL", Buffer.from("Lyra Solis\0")),
    field("ACBS", Buffer.concat([u32(0x21), Buffer.alloc(20)])),
    field("RNAM", u32(0x0000347d))
  ]), 0);
  return Buffer.concat([tes4, grup("NPC_", [npc])]);
}

async function run() {
  const browserBin = findBrowser();
  assert.ok(browserBin, "Microsoft Edge or Chrome is required for headless UI verification");
  assert.ok(fs.existsSync(htmlPath), `Missing built HTML: ${htmlPath}`);

  const tmpDir = fs.mkdtempSync(path.join(os.tmpdir(), "osf-pack-maker-ui-"));
  const profileDir = path.join(tmpDir, "profile");
  fs.mkdirSync(profileDir, { recursive: true });

  // Prepare real & synthetic test inputs
  const sarahJsonPath = path.join(repoRoot, "fixtures", "osf-identity", "Packs", "osf.identity-chargen-smoke", "Starfield.esm", "00005983.json");
  const andrejaNpcPath = path.join(repoRoot, "fixtures", "osf-identity", "Packs", "osf.identity-companion-smoke", "Starfield.esm", "000059A7.npc");
  const sarahBytes = fs.readFileSync(sarahJsonPath);
  const andrejaBytes = fs.readFileSync(andrejaNpcPath);

  const batchSarah = path.join(tmpDir, "Sarah_Custom.json");
  const sarahCustomObj = JSON.parse(sarahBytes.toString("utf8"));
  sarahCustomObj.HeadPartData[0] = {
    ...sarahCustomObj.HeadPartData[0],
    Texture: "textures/actors/human/faces/chargen/postblenddetails/lipstick1/custom_glam_mask.dds"
  };
  sarahCustomObj.AdditionalSliders = { "2": 0.5, "92": 0.1 };
  fs.writeFileSync(batchSarah, JSON.stringify(sarahCustomObj));

  const batchAndreja = path.join(tmpDir, "Andreja_Reimagined.npc");
  fs.writeFileSync(batchAndreja, andrejaBytes);

  const existingPackZip = path.join(tmpDir, "Ozooma_Existing_Pack.zip");
  fs.writeFileSync(existingPackZip, await zipMod.createZip([
    { name: "OzoomaWrapper/Data/SFSE/Plugins/OSF/Identity/Packs/Ozooma_Existing_Pack/Starfield.esm/00005983.json", data: sarahBytes },
    { name: "OzoomaWrapper/Data/SFSE/Plugins/OSF/Identity/Packs/Ozooma_Existing_Pack/Starfield.esm/000059A7.npc", data: andrejaBytes }
  ]));

  const customRaceNpc = path.join(tmpDir, "Alien_Hero.npc");
  const customRaceObj = JSON.parse(andrejaBytes.toString("utf8"));
  customRaceObj.RaceFormID = "TwilekCustomRace";
  const customRaceBytes = Buffer.from(JSON.stringify(customRaceObj));
  fs.writeFileSync(customRaceNpc, customRaceBytes);

  const customRacePackZip = path.join(tmpDir, "CustomRace_Pack.zip");
  fs.writeFileSync(customRacePackZip, await zipMod.createZip([
    { name: "SFSE/Plugins/OSF/Identity/Packs/CustomRace_Pack/AlienMod.esm/00000801.npc", data: customRaceBytes }
  ]));

  const vanillaNpcPackZip = path.join(tmpDir, "VanillaNpc_Pack.zip");
  fs.writeFileSync(vanillaNpcPackZip, await zipMod.createZip([
    { name: "SFSE/Plugins/OSF/Identity/Packs/VanillaNpc_Pack/Starfield.esm/000059A7.npc", data: andrejaBytes }
  ]));

  const dummy7z = path.join(tmpDir, "NexusDownload.7z");
  fs.writeFileSync(dummy7z, "7z-placeholder");

  const modEsmPath = path.join(tmpDir, "LyraFollower.esm");
  fs.writeFileSync(modEsmPath, buildMinimalSmallEsm());

  const port = 19222 + Math.floor(Math.random() * 1000);
  const child = spawn(browserBin, [
    "--headless=new",
    "--disable-gpu",
    "--no-first-run",
    "--no-default-browser-check",
    `--remote-debugging-port=${port}`,
    `--user-data-dir=${profileDir}`,
    "about:blank"
  ], { stdio: "ignore" });

  let cdp = null;
  try {
    const target = await waitForDevTools(port);
    cdp = new CDPClient(target.webSocketDebuggerUrl);

    const pageErrors = [];
    const externalRequests = [];
    let allowedBridgeOrigin = null;
    await cdp.send("Page.enable");
    await cdp.send("Runtime.enable");
    await cdp.send("DOM.enable");
    await cdp.send("Network.enable");

    cdp.on("Runtime.exceptionThrown", p => {
      pageErrors.push(p.exceptionDetails?.exception?.description || p.exceptionDetails?.text || "unknown");
    });
    cdp.on("Network.requestWillBeSent", p => {
      const url = p.request?.url || "";
      if (/^https?:/i.test(url)) {
        if (allowedBridgeOrigin && url.startsWith(allowedBridgeOrigin)) return;
        externalRequests.push(url);
      }
    });

    async function waitForEval(expr, timeoutMs = 8000) {
      const deadline = Date.now() + timeoutMs;
      while (Date.now() < deadline) {
        const val = await cdp.eval(expr);
        if (val) return val;
        await new Promise(r => setTimeout(r, 60));
      }
      throw new Error(`Timed out waiting for condition: ${expr}`);
    }

    async function loadFreshPage() {
      const loadDone = new Promise(resolve => cdp.on("Page.loadEventFired", resolve));
      await cdp.send("Page.navigate", { url: pathToFileURL(htmlPath).href });
      await loadDone;
      await new Promise(r => setTimeout(r, 150));
    }

    async function setInputFiles(selector, files) {
      const doc = await cdp.send("DOM.getDocument", { depth: -1 });
      const node = await cdp.send("DOM.querySelector", { nodeId: doc.root.nodeId, selector });
      assert.ok(node.nodeId > 0, `Missing input ${selector}`);
      await cdp.send("DOM.setFileInputFiles", { nodeId: node.nodeId, files });
      await new Promise(r => setTimeout(r, 250));
    }

    await loadFreshPage();

    // 1. Responsive layout & offline check
    for (const width of [1440, 820, 375]) {
      await cdp.send("Emulation.setDeviceMetricsOverride", { width, height: 900, deviceScaleFactor: 1, mobile: width < 500 });
      const overflow = await cdp.eval("document.documentElement.scrollWidth > window.innerWidth");
      assert.equal(overflow, false, `Horizontal overflow detected at ${width}px`);
    }
    await cdp.send("Emulation.setDeviceMetricsOverride", { width: 1440, height: 900, deviceScaleFactor: 1, mobile: false });
    assert.deepEqual(externalRequests, [], "Offline HTML must make zero external HTTP requests");
    console.log("PASS layout check (1440/820/375px) and zero external requests");

    // 2. Batch upload + one-click Auto-Match + Custom loose face texture audit + Nexus BBCode
    await setInputFiles("#file-input", [batchSarah, batchAndreja]);
    const batchText = await cdp.eval("document.getElementById('batch-bar-host').innerText");
    assert.match(batchText, /Auto-match 2 detected NPCs/);
    await cdp.eval("document.getElementById('auto-match-all-btn').click()");

    // Verify custom texture alert, author details, and Nexus BBCode output
    await cdp.eval(`(() => {
      const a = document.getElementById('author-name'); a.value = 'ozooma10'; a.dispatchEvent(new Event('input', {bubbles:true}));
      const v = document.getElementById('pack-version'); v.value = '1.0.0'; v.dispatchEvent(new Event('input', {bubbles:true}));
    })()`);
    const authorState = await cdp.eval(`(() => ({
      packName: document.getElementById('pack-name').value,
      cards: [...document.querySelectorAll('.preset-card')].map(c => c.innerText),
      audit: document.getElementById('pack-audit').innerText,
      bbcode: document.getElementById('bbcode-preview').textContent,
      dlDisabled: document.getElementById('download-btn').disabled,
      bbDisabled: document.getElementById('copy-bbcode-btn').disabled
    }))()`);
    assert.equal(authorState.dlDisabled, false);
    assert.equal(authorState.bbDisabled, false);
    assert.match(authorState.packName, /^ozooma10_/i);
    assert.match(authorState.audit, /custom loose face texture/i);
    assert.match(authorState.audit, /Face slider mod.*\(1 preset\)/);
    assert.equal(authorState.cards.filter(t => /Needs extra face sliders \(1\): 92/.test(t)).length, 1);
    assert.match(authorState.bbcode, /face slider mod/);
    assert.match(authorState.bbcode, /custom_glam_mask\.dds/);
    assert.match(authorState.bbcode, /Sarah Morgan/);
    assert.match(authorState.bbcode, /Andreja/);
    console.log("PASS batch auto-match, custom face texture audit, and Nexus BBCode generation");

    // 3. .7z guardrail message & modded .esm plugin scan
    await setInputFiles("#file-input", [dummy7z]);
    const toast7z = await cdp.eval("document.getElementById('toast-host').innerText");
    assert.match(toast7z, /7-Zip/);

    await setInputFiles("#plugin-input", [modEsmPath]);
    const scannedText = await cdp.eval("document.getElementById('scanned-plugins').innerText");
    assert.match(scannedText, /LyraFollower\.esm \(1 NPCs · small\)/);
    console.log("PASS .7z helpful hint and modded .esm scan");

    // 4. Round-trip reload of a wrapped existing OSF Identity pack .zip
    await loadFreshPage();
    await setInputFiles("#file-input", [existingPackZip]);
    const reloadedState = await cdp.eval(`(() => ({
      packName: document.getElementById('pack-name').value,
      toast: document.getElementById('toast-host').innerText,
      cards: [...document.querySelectorAll('.preset-card')].map(c => c.innerText),
      dlDisabled: document.getElementById('download-btn').disabled
    }))()`);
    assert.equal(reloadedState.packName, "Ozooma_Existing_Pack");
    assert.equal(reloadedState.cards.length, 2);
    assert.equal(reloadedState.dlDisabled, false, "Reloaded existing pack should be immediately export-ready");
    assert.match(reloadedState.toast, /Reopened existing pack "Ozooma_Existing_Pack"/);
    assert.ok(reloadedState.cards.some(t => t.includes("Target: Sarah Morgan")));
    assert.ok(reloadedState.cards.some(t => t.includes("Target: Andreja")));
    console.log("PASS round-trip wrapped existing OSF Identity pack .zip reload");

    // 4b. Custom-race .npc pack reload + vanilla .npc audit caveat + manual target + in-place search + keyboard dropzone guard
    await loadFreshPage();
    await setInputFiles("#file-input", [customRacePackZip]);
    const customReload = await cdp.eval(`(() => ({
      dlDisabled: document.getElementById('download-btn').disabled,
      audit: document.getElementById('pack-audit').innerText
    }))()`);
    assert.equal(customReload.dlDisabled, false, "Custom-race reopened pack ZIP must not be falsely blocked as HumanRace");
    assert.match(customReload.audit, /AlienMod\.esm/);

    await loadFreshPage();
    await setInputFiles("#file-input", [vanillaNpcPackZip]);
    const vanillaNpcAudit = await cdp.eval("document.getElementById('pack-audit').innerText");
    assert.doesNotMatch(vanillaNpcAudit, /Vanilla-assets only/i, ".npc pack must not claim vanilla-assets only");
    assert.match(vanillaNpcAudit, /\.npc presets reference headparts/i);

    await loadFreshPage();
    await setInputFiles("#file-input", [customRaceNpc]);
    // Verify in-place NPC search preserves the input element node (no full card teardown)
    const searchPreserved = await cdp.eval(`(() => {
      const inp = document.querySelector('[data-slot-search]');
      inp.value = 'Sarah';
      inp.dispatchEvent(new Event('input', { bubbles: true }));
      return {
        sameNode: document.querySelector('[data-slot-search]') === inp,
        listText: document.querySelector('.npc-list').innerText
      };
    })()`);
    assert.equal(searchPreserved.sameNode, true, "Search typing must update NPC list in place without recreating input");
    assert.match(searchPreserved.listText, /Sarah Morgan/);

    // Manual entry for a known vanilla Male NPC (Sam Coe) on a Female preset must still catch sex mismatch
    const manualKnownMismatch = await cdp.eval(`(() => {
      const det = document.querySelector('.preset-card details.advanced');
      det.open = true;
      const inputs = det.querySelectorAll('input');
      inputs[0].value = 'Starfield.esm'; inputs[0].dispatchEvent(new Event('input', { bubbles: true }));
      inputs[1].value = '00005999'; inputs[1].dispatchEvent(new Event('input', { bubbles: true }));
      det.querySelector('button').click();
      return {
        dlDisabled: document.getElementById('download-btn').disabled,
        cardText: document.querySelector('.preset-card').innerText
      };
    })()`);
    assert.equal(manualKnownMismatch.dlDisabled, true, "Manual entry of known Male NPC on Female preset must block export");
    assert.match(manualKnownMismatch.cardText, /Sex mismatch/);

    // Manual entry for an unknown modded NPC on a custom-race preset must allow export (race: null preserved)
    const manualCustomOk = await cdp.eval(`(() => {
      document.querySelector('.selected-target button').click();
      const det = document.querySelector('.preset-card details.advanced');
      det.open = true;
      const inputs = det.querySelectorAll('input');
      inputs[0].value = 'AlienMod.esm'; inputs[0].dispatchEvent(new Event('input', { bubbles: true }));
      inputs[1].value = '00000802'; inputs[1].dispatchEvent(new Event('input', { bubbles: true }));
      det.querySelector('button').click();
      return {
        dlDisabled: document.getElementById('download-btn').disabled,
        cardText: document.querySelector('.preset-card').innerText
      };
    })()`);
    assert.equal(manualCustomOk.dlDisabled, false, "Custom-race manual target must allow export");
    assert.doesNotMatch(manualCustomOk.cardText, /Race mismatch/);

    // Keyboard Enter on child button inside #dropzone must NOT hijack to #file-input
    const keydownGuarded = await cdp.eval(`(() => {
      let fileClicks = 0;
      const fi = document.getElementById('file-input');
      const orig = fi.click.bind(fi);
      fi.click = () => { fileClicks++; };
      const btn = document.getElementById('browse-folder-btn');
      const ev = new KeyboardEvent('keydown', { key: 'Enter', bubbles: true, cancelable: true });
      btn.dispatchEvent(ev);
      fi.click = orig;
      return { fileClicks, defaultPrevented: ev.defaultPrevented };
    })()`);
    assert.equal(keydownGuarded.fileClicks, 0, "Enter on Open Pack Folder button must not click file-input");
    assert.equal(keydownGuarded.defaultPrevented, false, "Enter on child button must not be prevented by dropzone");
    console.log("PASS custom-race manual/reload, .npc audit caveat, in-place search, and dropzone keyboard guard");

    // 5. Log Inspector tab diagnostics (release log without [D] winners + OverlayRuntime warning)
    await cdp.eval("document.getElementById('tab-log').click()");
    const sampleLog = [
      "[08:28:12.499] [54312] [I] OSF Identity v1.0.0.0",
      "[08:28:49.410] [11372] [W] [PackScanner] preset rejected: preset='Sarah_Alt/Starfield.esm/00005983.json' unresolved dependency field='Dependencies' value='ExampleHairMod.esm' code='plugin_not_loaded' detail='required CharGen JSON plugin is not loaded'",
      "[08:28:49.420] [11372] [I] [PackScanner] preset selection overview: 1 winning, 1 unevaluated",
      "[08:28:49.422] [11372] [I] [PackScanner] preset loser: base=0x000059A7 target Starfield.esm:000059A7 pack='Z_Andreja' preset='Z_Andreja/Starfield.esm/000059A7.npc' is shadowed by pack='A_Andreja' preset='A_Andreja/Starfield.esm/000059A7.npc' reason=pin",
      "[08:28:49.431] [11372] [I] [PackScanner] startup scan complete; overlay runtime armed",
      "[08:29:05.001] [11372] [W] [OverlayRuntime] face geometry unavailable for ref=0x000059A7"
    ].join("\n");
    await cdp.eval(`(() => {
      const ta = document.getElementById('log-paste');
      ta.value = ${JSON.stringify(sampleLog)};
      ta.dispatchEvent(new Event('input', { bubbles: true }));
    })()`);
    const logUi = await cdp.eval("document.getElementById('log-results').innerText");
    assert.match(logUi, /Sarah Morgan/);
    assert.match(logUi, /Andreja/);
    assert.match(logUi, /ExampleHairMod\.esm/);
    assert.match(logUi, /A_Andreja/);
    assert.match(logUi, /NPC pin wins/);
    assert.match(logUi, /Unevaluated Presets/i);
    assert.doesNotMatch(logUi, /valid presets|rename|alphabetically shadowed/i);
    assert.match(logUi, /Runtime Warnings \(1\)/);
    assert.match(logUi, /Release builds log the total active winner count/);
    console.log("PASS Log Inspector UI diagnostics");

    // 6. 1-click fixes (BOM + wrong extension) + Reset to Original
    const bomFile = path.join(tmpDir, "Lin.json");
    const linObj = JSON.parse(sarahBytes.toString("utf8"));
    linObj.HeadPartData[0] = {
      ...linObj.HeadPartData[0],
      Texture: "textures/actors/human/faces/chargen/postblenddetails/lipstick1/lin_custom_mask.dds"
    };
    fs.writeFileSync(bomFile, Buffer.concat([Buffer.from([0xef, 0xbb, 0xbf]), Buffer.from(JSON.stringify(linObj))]));

    const wrongExtFile = path.join(tmpDir, "Renamed_Andreja.json");
    fs.writeFileSync(wrongExtFile, andrejaBytes);

    await loadFreshPage();
    await setInputFiles("#file-input", [bomFile, wrongExtFile]);
    const fixBatchText = await cdp.eval("document.getElementById('batch-bar-host').innerText");
    assert.match(fixBatchText, /Fix all 2 issues/);
    // Fix BOM on first card individually, then Reset and use batch fix
    await cdp.eval("document.querySelector('[data-fix-id=\"strip_bom\"]').click()");
    const afterBom = await cdp.eval(`(() => ({
      firstCard: document.querySelectorAll('.preset-card')[0].innerText,
      editedHidden: document.querySelectorAll('[data-slot-edited-pill]')[0].classList.contains('hidden')
    }))()`);
    assert.equal(afterBom.editedHidden, false, "Fixed preset should display Edited pill");
    assert.match(afterBom.firstCard, /Detected Supervisor Lin/, "Lin.json should auto-match Supervisor Lin");

    // Reset restores original invalid BOM state
    await cdp.eval("document.querySelectorAll('[data-slot-reset-btn]')[0].click()");
    const afterResetBom = await cdp.eval("document.querySelectorAll('.preset-card')[0].innerText");
    assert.match(afterResetBom, /utf8_bom/);

    // Batch fix resolves both BOM and wrong extension
    await cdp.eval("document.getElementById('batch-fix-all-btn').click()");
    await cdp.eval("document.getElementById('auto-match-all-btn').click()");
    const afterBatchFix = await cdp.eval(`(() => ({
      dlDisabled: document.getElementById('download-btn').disabled,
      cards: [...document.querySelectorAll('.preset-card')].map(c => c.innerText)
    }))()`);
    assert.equal(afterBatchFix.dlDisabled, false, "Batch 1-click fixes + auto-match should make pack export-ready");
    assert.match(afterBatchFix.cards[0], /Target: Supervisor Lin/);
    assert.match(afterBatchFix.cards[1], /Renamed_Andreja\.npc/);
    assert.match(afterBatchFix.cards[1], /Target: Andreja/);
    console.log("PASS 1-click fixes (BOM, wrong extension, batch fix), Reset, and Supervisor Lin auto-match");

    // 7. Preset Inspector: live tweaks (body weights/regions, missingBodyCount audit, layers, mod headparts, extra sliders) + narrow viewport overflow
    await cdp.eval("document.querySelector('.preset-card .preset-inspector > summary').click()");
    await new Promise(r => setTimeout(r, 80));

    // Overview & Body: verify live weight slider preserves DOM input node & clear body regions surfaces missingBodyCount audit
    const overviewCheck = await cdp.eval(`(() => {
      const thin = document.querySelector('[data-weight-key="thin"]');
      thin.value = '0.45';
      thin.dispatchEvent(new Event('input', { bubbles: true }));
      const sameNode = document.querySelector('[data-weight-key="thin"]') === thin;
      document.querySelector('[data-body-regions-action="clear"]').click();
      return {
        sameNode,
        audit: document.getElementById('pack-audit').innerText
      };
    })()`);
    assert.equal(overviewCheck.sameNode, true, "Weight slider input must update in place without tearing down inspector");
    assert.match(overviewCheck.audit, /1 preset omit body morph regions|1 preset omits body morph regions|omit body morph regions/i);

    // Switch to Face Layers tab: edit eyeliner color & intensity in place, then remove custom-textured layer 0
    await cdp.eval("document.querySelector('[data-inspector-tab=\"layers\"]').click()");
    const layerCheck = await cdp.eval(`(() => {
      const cp = document.querySelector('[data-layer-color="8"]');
      cp.value = '#204080';
      cp.dispatchEvent(new Event('input', { bubbles: true }));
      const slider = document.querySelector('[data-layer-intensity="8"]');
      slider.value = '64';
      slider.dispatchEvent(new Event('input', { bubbles: true }));
      const sameSlider = document.querySelector('[data-layer-intensity="8"]') === slider;
      document.querySelector('[data-layer-remove="0"]').click();
      return {
        sameSlider,
        cardText: document.querySelector('.preset-card').innerText
      };
    })()`);
    assert.equal(layerCheck.sameSlider, true, "Face layer intensity slider must update in place");
    assert.doesNotMatch(layerCheck.cardText, /lin_custom_mask\.dds/, "Removing custom-textured layer must clear custom texture warning");

    // Switch to HeadParts tab: remove both third-party mod headparts and verify dependency warning clears
    await cdp.eval("document.querySelector('[data-inspector-tab=\"headparts\"]').click()");
    await cdp.eval("document.querySelector('[data-headpart-remove]').click()");
    await cdp.eval("document.querySelector('[data-headpart-remove]').click()");
    const afterHpRemove = await cdp.eval("document.querySelector('.preset-card').innerText");
    assert.doesNotMatch(afterHpRemove, /ExampleHairMod\.esm/, "Removing all mod headparts must prune dependency warning");

    // Strip zero extra slider first, then strip all extra sliders
    await cdp.eval("document.querySelector('[data-strip-sliders=\"zero\"]').click()");
    const afterZeroStrip = await cdp.eval("document.querySelector('.preset-card').innerText");
    assert.match(afterZeroStrip, /Needs extra face sliders \(1\)/);
    await cdp.eval("document.querySelector('[data-strip-sliders=\"all\"]').click()");
    const afterAllStrip = await cdp.eval("document.querySelector('.preset-card').innerText");
    assert.doesNotMatch(afterAllStrip, /Needs extra face sliders/);

    // Check narrow-viewport overflow with inspector open on Face Layers tab
    await cdp.eval("document.querySelector('[data-inspector-tab=\"layers\"]').click()");
    for (const width of [1440, 820, 375]) {
      await cdp.send("Emulation.setDeviceMetricsOverride", { width, height: 900, deviceScaleFactor: 1, mobile: width < 500 });
      const overflow = await cdp.eval("document.documentElement.scrollWidth > window.innerWidth");
      assert.equal(overflow, false, `Horizontal overflow with Preset Inspector open at ${width}px`);
    }
    await cdp.send("Emulation.setDeviceMetricsOverride", { width: 1440, height: 900, deviceScaleFactor: 1, mobile: false });

    // Also test CK .npc Custom RGB toggle on card 2
    await cdp.eval("document.querySelectorAll('.preset-card .preset-inspector > summary')[1].click()");
    await new Promise(r => setTimeout(r, 80));
    await cdp.eval("document.querySelectorAll('.preset-card')[1].querySelector('[data-inspector-tab=\"layers\"]').click()");
    await cdp.eval("document.querySelectorAll('.preset-card')[1].querySelector('[data-layer-enable-rgb=\"0\"]').click()");
    const npcCustomRgb = await cdp.eval("document.querySelectorAll('.preset-card')[1].innerText");
    assert.match(npcCustomRgb, /Custom RGB/);
    await cdp.eval("document.querySelectorAll('.preset-card')[1].querySelector('[data-layer-clear-rgb=\"0\"]').click()");
    const npcNamedBack = await cdp.eval("document.querySelectorAll('.preset-card')[1].innerText");
    assert.match(npcNamedBack, /Tint: Orange/);
    console.log("PASS Preset Inspector live edits, custom texture/mod headpart/slider cleanup, and narrow-viewport layout");

    // 8. Optional FOMOD installer export (multi-NPC toggle, XML preview, ZIP contents, and FOMOD round-trip reload)
    // First check 1-NPC pack keeps FOMOD toggle disabled
    await loadFreshPage();
    await setInputFiles("#file-input", [batchSarah]);
    await cdp.eval("document.querySelector('.suggestion-row button').click()");
    const fomodSingle = await cdp.eval(`(() => ({
      disabled: document.getElementById('fomod-toggle').disabled,
      checked: document.getElementById('fomod-toggle').checked,
      detailsHidden: document.getElementById('fomod-details').classList.contains('hidden')
    }))()`);
    assert.equal(fomodSingle.disabled, true, "1-NPC pack must keep FOMOD toggle disabled");
    assert.equal(fomodSingle.checked, false);
    assert.equal(fomodSingle.detailsHidden, true);

    // Add a 2nd NPC from a different group (Supervisor Lin -> Elite Crew) and enable FOMOD
    const cleanLinFile = path.join(tmpDir, "Supervisor_Lin.json");
    fs.writeFileSync(cleanLinFile, sarahBytes);
    await setInputFiles("#file-input", [cleanLinFile]);
    await cdp.eval("document.querySelector('.suggestion-row button').click()");
    await cdp.eval("document.getElementById('fomod-toggle').click()");
    const fomodMulti = await cdp.eval(`(() => ({
      disabled: document.getElementById('fomod-toggle').disabled,
      checked: document.getElementById('fomod-toggle').checked,
      detailsHidden: document.getElementById('fomod-details').classList.contains('hidden'),
      dlText: document.getElementById('download-btn').textContent,
      tree: document.getElementById('tree-preview').textContent,
      xml: document.getElementById('fomod-preview').textContent,
      bbcode: document.getElementById('bbcode-preview').textContent
    }))()`);
    assert.equal(fomodMulti.disabled, false);
    assert.equal(fomodMulti.checked, true);
    assert.equal(fomodMulti.detailsHidden, false);
    assert.match(fomodMulti.dlText, /\(FOMOD\)/);
    assert.match(fomodMulti.tree, /fomod\/info\.xml/);
    assert.match(fomodMulti.tree, /fomod\/ModuleConfig\.xml/);
    assert.match(fomodMulti.xml, /Constellation &amp; Companions/);
    assert.match(fomodMulti.xml, /Elite Crew/);
    assert.match(fomodMulti.xml, /<plugin name="Sarah Morgan">/);
    assert.match(fomodMulti.xml, /<plugin name="Supervisor Lin">/);
    assert.match(fomodMulti.bbcode, /FOMOD installer/);

    // Narrow-viewport overflow check with FOMOD XML preview open
    await cdp.eval("document.getElementById('fomod-details').open = true");
    for (const width of [1440, 820, 375]) {
      await cdp.send("Emulation.setDeviceMetricsOverride", { width, height: 900, deviceScaleFactor: 1, mobile: width < 500 });
      const overflow = await cdp.eval("document.documentElement.scrollWidth > window.innerWidth");
      assert.equal(overflow, false, `Horizontal overflow with FOMOD preview open at ${width}px`);
    }
    await cdp.send("Emulation.setDeviceMetricsOverride", { width: 1440, height: 900, deviceScaleFactor: 1, mobile: false });

    // Generate actual FOMOD ZIP inside the browser, save to disk, and round-trip reopen it
    const fomodZipB64 = await cdp.eval(`(async () => {
      const app = window.OSFPackMaker.app;
      const st = app.getState();
      const ev = app.evaluatePackState();
      const entries = app.buildArchiveEntries(st.packName, ev.validSlots);
      const bytes = await window.OSFPackMaker.zip.createZip(entries);
      let bin = '';
      for (let i = 0; i < bytes.length; i++) bin += String.fromCharCode(bytes[i]);
      return btoa(bin);
    })()`);
    const roundTripFomodZip = path.join(tmpDir, "RoundTrip_Fomod_Pack.zip");
    fs.writeFileSync(roundTripFomodZip, Buffer.from(fomodZipB64, "base64"));

    await loadFreshPage();
    await setInputFiles("#file-input", [roundTripFomodZip]);
    const fomodReopened = await cdp.eval(`(() => ({
      checked: document.getElementById('fomod-toggle').checked,
      dlDisabled: document.getElementById('download-btn').disabled,
      toast: document.getElementById('toast-host').innerText,
      cards: [...document.querySelectorAll('.preset-card')].map(c => c.innerText)
    }))()`);
    assert.equal(fomodReopened.checked, true, "Reopening a FOMOD pack ZIP must auto-enable the FOMOD toggle");
    assert.equal(fomodReopened.dlDisabled, false);
    assert.match(fomodReopened.toast, /Reopened existing FOMOD pack/);
    assert.equal(fomodReopened.cards.length, 2);
    console.log("PASS optional FOMOD installer export, XML preview, narrow layout, and FOMOD ZIP round-trip reopen");

    // 9. Per-dependency NPC attribution, click-to-filter, editable Nexus URLs, and multi-NPC roster toolbar
    const brokenPreset = path.join(tmpDir, "Broken_BadJson.json");
    fs.writeFileSync(brokenPreset, "{not valid json");
    await loadFreshPage();
    await setInputFiles("#file-input", [batchSarah, batchAndreja, brokenPreset]);

    // Assign Sarah & Andreja (leaving Broken_BadJson invalid)
    await cdp.eval("document.getElementById('auto-match-all-btn').click()");

    // Verify per-dependency NPC attribution ("only Sarah Morgan") & click-to-filter from sidebar audit
    const auditBeforeFilter = await cdp.eval("document.getElementById('pack-audit').innerText");
    assert.match(auditBeforeFilter, /Used by: only Sarah Morgan/);

    await cdp.eval("document.querySelector('[data-audit-filter-key=\"plugin:examplehairmod.esm\"]').click()");
    const afterDepFilter = await cdp.eval(`(() => ({
      visibleCards: document.querySelectorAll('.preset-card').length,
      cardText: document.querySelector('.preset-card').innerText,
      activeChip: document.querySelector('[data-active-dep-filter]')?.innerText || ''
    }))()`);
    assert.equal(afterDepFilter.visibleCards, 1, "Dependency filter must show only the 1 preset requiring ExampleHairMod.esm");
    assert.match(afterDepFilter.cardText, /Sarah Morgan/);
    assert.match(afterDepFilter.activeChip, /ExampleHairMod\.esm/);

    // Clear dependency filter
    await cdp.eval("document.querySelector('[data-audit-filter-key=\"plugin:examplehairmod.esm\"]').click()");

    // Status filter tabs (Errors -> 1, Ready -> 2, All -> 3) & focus-stable roster search
    await cdp.eval("document.querySelector('[data-roster-filter=\"errors\"]').click()");
    assert.equal(await cdp.eval("document.querySelectorAll('.preset-card').length"), 1);
    await cdp.eval("document.querySelector('[data-roster-filter=\"all\"]').click()");
    const rosterSearchRes = await cdp.eval(`(() => {
      const inp = document.getElementById('roster-search-input');
      inp.value = 'Andreja';
      inp.dispatchEvent(new Event('input', { bubbles: true }));
      const count = document.querySelectorAll('.preset-card').length;
      const sameNode = document.getElementById('roster-search-input') === inp;
      inp.value = '';
      inp.dispatchEvent(new Event('input', { bubbles: true }));
      return { count, sameNode };
    })()`);
    assert.equal(rosterSearchRes.count, 1);
    assert.equal(rosterSearchRes.sameNode, true, "Roster search input must stay mounted in place while filtering");

    // Compact view + per-row Expand/Collapse + Remove Invalid
    await cdp.eval("document.getElementById('toggle-compact-btn').click()");
    assert.equal(await cdp.eval("document.querySelectorAll('.preset-card.compact-row').length"), 3);
    await cdp.eval("document.querySelector('[data-compact-expand]').click()");
    assert.equal(await cdp.eval("document.querySelectorAll('.preset-card.compact-row').length"), 2);
    assert.ok(await cdp.eval("Boolean(document.querySelector('[data-compact-collapse]'))"));
    await cdp.eval("document.getElementById('remove-invalid-btn').click()");
    assert.equal(await cdp.eval("document.querySelectorAll('.preset-card').length"), 2);

    // Editable Nexus URLs in sidebar update BBCode live without losing focus & reject unsafe schemes
    await cdp.eval("document.getElementById('dep-links-details').open = true");
    const depUrlTest = await cdp.eval(`(() => {
      const inp = document.querySelector('[data-dep-url-key="plugin:examplehairmod.esm"]');
      inp.value = 'javascript:alert(1)';
      inp.dispatchEvent(new Event('input', { bubbles: true }));
      const badFlagged = inp.classList.contains('url-invalid');
      const bbBad = document.getElementById('bbcode-preview').textContent;
      inp.value = 'https://www.nexusmods.com/starfield/mods/8364';
      inp.dispatchEvent(new Event('input', { bubbles: true }));
      const sameNode = document.querySelector('[data-dep-url-key="plugin:examplehairmod.esm"]') === inp;
      const okCleared = !inp.classList.contains('url-invalid');
      const bbGood = document.getElementById('bbcode-preview').textContent;
      return { badFlagged, bbBad, sameNode, okCleared, bbGood };
    })()`);
    assert.equal(depUrlTest.badFlagged, true);
    assert.doesNotMatch(depUrlTest.bbBad, /javascript:/);
    assert.equal(depUrlTest.sameNode, true, "Dependency URL input must remain mounted while typing");
    assert.equal(depUrlTest.okCleared, true);
    assert.match(depUrlTest.bbGood, /\[url=https:\/\/www\.nexusmods\.com\/starfield\/mods\/8364\]\[font=Courier New\]ExampleHairMod\.esm\[\/font\]\[\/url\]/);

    // Narrow viewport overflow check with Compact View + Dependency Links open
    for (const width of [1440, 820, 375]) {
      await cdp.send("Emulation.setDeviceMetricsOverride", { width, height: 900, deviceScaleFactor: 1, mobile: width < 500 });
      const overflow = await cdp.eval("document.documentElement.scrollWidth > window.innerWidth");
      assert.equal(overflow, false, `Horizontal overflow with Compact View & Dep Links open at ${width}px`);
    }
    await cdp.send("Emulation.setDeviceMetricsOverride", { width: 1440, height: 900, deviceScaleFactor: 1, mobile: false });

    // Clear All empties roster cleanly
    await cdp.eval("document.getElementById('clear-all-slots-btn').click()");
    assert.equal(await cdp.eval("document.querySelectorAll('.preset-card').length"), 0);
    console.log("PASS per-dependency NPC attribution, click-to-filter, editable Nexus URLs, and multi-NPC roster toolbar");

    // 10. Multi-Pack Mix & Conflict Resolver + Duplicate preset to multiple targets
    const packAZip = path.join(tmpDir, "A_Companions.zip");
    fs.writeFileSync(packAZip, await zipMod.createZip([
      { name: "SFSE/Plugins/OSF/Identity/Packs/A_Companions/Starfield.esm/00005983.json", data: sarahBytes },
      { name: "SFSE/Plugins/OSF/Identity/Packs/A_Companions/Starfield.esm/000059A7.npc", data: andrejaBytes }
    ]));
    const packZZip = path.join(tmpDir, "Z_Better_Sarah.zip");
    fs.writeFileSync(packZZip, await zipMod.createZip([
      { name: "SFSE/Plugins/OSF/Identity/Packs/Z_Better_Sarah/Starfield.esm/00005983.npc", data: andrejaBytes },
      { name: "SFSE/Plugins/OSF/Identity/Packs/Z_Better_Sarah/Starfield.esm/00005638.json", data: sarahBytes }
    ]));

    await loadFreshPage();
    await setInputFiles("#file-input", [packAZip, packZZip]);
    const conflictView = await cdp.eval(`(() => ({
      panelText: document.getElementById('conflict-resolver-host').innerText,
      dlDisabled: document.getElementById('download-btn').disabled,
      optionCount: document.querySelectorAll('.conflict-option-card').length
    }))()`);
    assert.equal(conflictView.dlDisabled, true, "Unresolved multi-pack conflict must block export");
    assert.equal(conflictView.optionCount, 2);
    assert.match(conflictView.panelText, /Multi-Pack Conflict Resolver/);
    assert.match(conflictView.panelText, /Alphabetical winner: A_Companions/);
    assert.match(conflictView.panelText, /Wins in-game/);
    assert.match(conflictView.panelText, /Shadowed/);

    // Narrow-viewport overflow check with Conflict Resolver visible
    for (const width of [1440, 820, 375]) {
      await cdp.send("Emulation.setDeviceMetricsOverride", { width, height: 900, deviceScaleFactor: 1, mobile: width < 500 });
      const overflow = await cdp.eval("document.documentElement.scrollWidth > window.innerWidth");
      assert.equal(overflow, false, `Horizontal overflow with Conflict Resolver open at ${width}px`);
    }
    await cdp.send("Emulation.setDeviceMetricsOverride", { width: 1440, height: 900, deviceScaleFactor: 1, mobile: false });

    // Pick the shadowed look (Z_Better_Sarah), apply 00_ override name, then trim to minimal override patch
    await cdp.eval(`(() => {
      const btn = [...document.querySelectorAll('[data-conflict-keep]')].find(b => b.textContent.includes('Z_Better_Sarah'));
      btn.click();
    })()`);
    const afterPickShadowed = await cdp.eval(`(() => ({
      dlDisabled: document.getElementById('download-btn').disabled,
      mixBar: document.getElementById('mix-summary-bar')?.innerText || '',
      cardCount: document.querySelectorAll('.preset-card').length
    }))()`);
    assert.equal(afterPickShadowed.dlDisabled, false);
    assert.equal(afterPickShadowed.cardCount, 3);
    assert.match(afterPickShadowed.mixBar, /Mixing 3 NPCs from 2 packs/);

    await cdp.eval("document.getElementById('mix-set-override-name-btn').click()");
    assert.equal(await cdp.eval("document.getElementById('pack-name').value"), "00_Custom_Mix");

    await cdp.eval("document.getElementById('mix-keep-overrides-btn').click()");
    const afterMinimalPatch = await cdp.eval(`(() => ({
      cardCount: document.querySelectorAll('.preset-card').length,
      cardText: document.querySelector('.preset-card').innerText,
      dlDisabled: document.getElementById('download-btn').disabled
    }))()`);
    assert.equal(afterMinimalPatch.cardCount, 1, "Minimal patch must keep only the 1 overridden NPC");
    assert.match(afterMinimalPatch.cardText, /Z_Better_Sarah/);
    assert.equal(afterMinimalPatch.dlDisabled, false);

    // Reload both packs, test 1-click "Keep alphabetical winners", and test Duplicate preset to another NPC
    await loadFreshPage();
    await setInputFiles("#file-input", [packAZip, packZZip]);
    await cdp.eval("document.getElementById('resolve-alpha-winners-btn').click()");
    const afterAlphaResolve = await cdp.eval(`(() => ({
      cardCount: document.querySelectorAll('.preset-card').length,
      dlDisabled: document.getElementById('download-btn').disabled,
      sarahCard: document.querySelector('.preset-card').innerText
    }))()`);
    assert.equal(afterAlphaResolve.cardCount, 3);
    assert.equal(afterAlphaResolve.dlDisabled, false);
    assert.match(afterAlphaResolve.sarahCard, /A_Companions/);

    // Duplicate first preset card onto Noel
    await cdp.eval("document.querySelector('[data-slot-duplicate]').click()");
    const afterDup = await cdp.eval(`(() => ({
      cardCount: document.querySelectorAll('.preset-card').length,
      dlDisabled: document.getElementById('download-btn').disabled
    }))()`);
    assert.equal(afterDup.cardCount, 4);
    assert.equal(afterDup.dlDisabled, true, "Newly duplicated preset needs a target NPC before export");

    await cdp.eval(`(() => {
      const noelChip = [...document.querySelectorAll('.quick-chips .chip')].find(c => c.textContent === 'Noel');
      noelChip.click();
    })()`);
    const afterDupAssign = await cdp.eval(`(() => ({
      dlDisabled: document.getElementById('download-btn').disabled,
      cardsText: [...document.querySelectorAll('.preset-card')].map(c => c.innerText).join('\\n')
    }))()`);
    assert.equal(afterDupAssign.dlDisabled, false, "Assigning duplicate preset to Noel must make 4-NPC pack ready");
    assert.match(afterDupAssign.cardsText, /Target: Noel/);
    console.log("PASS Multi-Pack Mix & Conflict Resolver, minimal 00_ override patch, and Duplicate preset to multiple NPCs");

    // 10b. Distribution Pack (.ref) workflow: drop CharGen preset ZIP -> toggle Distribution Pack -> validate & reopen .ref pack
    await loadFreshPage();

    const chargenDistZip = await zipMod.createZip([
      { name: "SFSE/Plugins/Chargen/Presets/Example Sarah.json", data: sarahBytes }
    ]);
    const chargenDistZipPath = path.join(tmpDir, "Example_Companions_CharGen.zip");
    fs.writeFileSync(chargenDistZipPath, chargenDistZip);

    await setInputFiles("#file-input", [chargenDistZipPath]);
    await waitForEval("document.querySelectorAll('.preset-card').length === 1");

    // Hint should report auto-detected CharGen preset
    assert.match(await cdp.eval("document.getElementById('dist-hint').textContent"), /Detected 1 preset from SFSE\\Plugins\\Chargen\\Presets\\/);

    // Assign Sarah Morgan and enable Distribution Pack mode
    await cdp.eval(`(() => {
      const chip = [...document.querySelectorAll('.quick-chips .chip')].find(c => c.textContent === 'Sarah Morgan');
      chip.click();
    })()`);
    await waitForEval("!document.getElementById('download-btn').disabled");

    await cdp.eval("document.getElementById('dist-toggle').click()");
    await waitForEval("Boolean(document.querySelector('[data-slot-ref-input]'))");

    const distState = await cdp.eval(`(() => {
      const app = window.OSFPackMaker.app;
      const st = app.getState();
      const entries = app.buildArchiveEntries(st.packName, app.evaluatePackState().validSlots);
      const refEntry = entries.find(e => e.name.endsWith('.ref'));
      return {
        refInputVal: document.querySelector('[data-slot-ref-input]').value,
        treePreview: document.getElementById('tree-preview').textContent,
        auditText: document.getElementById('pack-audit').innerText,
        refName: refEntry ? refEntry.name : '',
        refData: refEntry ? refEntry.data : ''
      };
    })()`);
    assert.equal(distState.refInputVal, "Example Sarah.json");
    assert.match(distState.treePreview, /Starfield\.esm\/00005983\.ref/);
    assert.match(distState.auditText, /Original CharGenMenu preset mod/);
    assert.match(distState.refName, /Starfield\.esm\/00005983\.ref$/);
    assert.equal(distState.refData, "Example Sarah.json\n");

    // Invalid reference path blocks export and shows inline error
    await cdp.eval(`(() => {
      const inp = document.querySelector('[data-slot-ref-input]');
      inp.value = '../escape.json';
      inp.dispatchEvent(new Event('input', { bubbles: true }));
    })()`);
    await waitForEval("document.getElementById('download-btn').disabled");
    assert.match(await cdp.eval("document.querySelector('[data-slot-ref-err]').textContent"), /\.\./);

    // Reopen a .ref Distribution Pack ZIP cleanly
    await loadFreshPage();
    const reopenRefZip = await zipMod.createZip([
      { name: "SFSE/Plugins/OSF/Identity/Packs/Example_Dist/Starfield.esm/00005983.ref", data: "Example Sarah.json\n" }
    ]);
    const reopenRefZipPath = path.join(tmpDir, "Example_Dist.zip");
    fs.writeFileSync(reopenRefZipPath, reopenRefZip);
    await setInputFiles("#file-input", [reopenRefZipPath]);
    await waitForEval("document.querySelectorAll('.preset-card').length === 1 && !document.getElementById('download-btn').disabled");
    const reopenedRefState = await cdp.eval(`(() => ({
      packName: document.getElementById('pack-name').value,
      refVal: document.querySelector('[data-slot-ref-input]').value,
      distDisabled: document.getElementById('dist-toggle').disabled,
      distChecked: document.getElementById('dist-toggle').checked
    }))()`);
    assert.equal(reopenedRefState.packName, "Example_Dist");
    assert.equal(reopenedRefState.refVal, "Example Sarah.json");
    assert.equal(reopenedRefState.distDisabled, true);
    assert.equal(reopenedRefState.distChecked, true);
    console.log("PASS UI Distribution Pack (.ref) export, validation, and round-trip reopen");

    assert.deepEqual(externalRequests, [], `Offline tests must make zero HTTP/HTTPS requests: ${externalRequests.join(", ")}`);

    // 11. Live MO2 / USVFS Loopback Bridge end-to-end against real osf-pack-maker.ps1 -Serve -NoBrowser
    const liveRoot = path.join(tmpDir, "live_mo2_env");
    const liveData = path.join(liveRoot, "Data");
    const livePluginsTxt = path.join(liveRoot, "Plugins.txt");
    const liveLogPath = path.join(liveRoot, "OSF Identity.log");
    const liveSfseDir = path.join(liveData, "SFSE", "Plugins");
    const livePresetsDir = path.join(liveSfseDir, "Chargen", "Presets");
    const liveExistingPackDir = path.join(liveSfseDir, "OSF", "Identity", "Packs", "00_Existing_Sarah", "Starfield.esm");
    const liveTexRel = "textures/actors/human/faces/chargen/postblenddetails/lipstick1/live_custom_glam.dds";
    const liveTexPath = path.join(liveData, ...liveTexRel.split("/"));

    fs.mkdirSync(livePresetsDir, { recursive: true });
    fs.mkdirSync(liveExistingPackDir, { recursive: true });
    fs.mkdirSync(path.dirname(liveTexPath), { recursive: true });

    fs.writeFileSync(path.join(liveData, "Starfield.esm"), Buffer.alloc(0));
    fs.writeFileSync(path.join(liveData, "LyraFollower.esm"), buildMinimalSmallEsm());
    fs.writeFileSync(path.join(liveData, "DisabledHair.esm"), Buffer.alloc(0));
    fs.writeFileSync(path.join(liveSfseDir, "OSF Identity.dll"), Buffer.from("dll"));
    fs.writeFileSync(liveTexPath, Buffer.from("DDS "));
    fs.writeFileSync(livePluginsTxt, "*LyraFollower.esm\nDisabledHair.esm\n", "utf8");
    fs.writeFileSync(path.join(liveExistingPackDir, "00005983.json"), sarahBytes);

    const livePresetObj = JSON.parse(sarahBytes.toString("utf8"));
    livePresetObj.Dependencies = ["Starfield.esm", "DisabledHair.esm", "MissingHair.esm"];
    livePresetObj.HeadParts = [
      ...livePresetObj.HeadParts.filter(hp => hp.toLowerCase().startsWith("starfield.esm|")),
      "DisabledHair.esm|801",
      "MissingHair.esm|802"
    ];
    livePresetObj.HeadPartData[0] = {
      ...livePresetObj.HeadPartData[0],
      Texture: liveTexRel
    };
    fs.writeFileSync(path.join(livePresetsDir, "LiveCharGen.json"), JSON.stringify(livePresetObj), "utf8");

    fs.writeFileSync(liveLogPath, [
      "[2026-12-16 12:00:00] [info] OSF Identity v0.1.0 loaded",
      "[2026-12-16 12:00:01] [info] [PackScanner] preset selection overview: 2 valid, 1 winning, 1 shadowed",
      "[2026-12-16 12:00:01] [warn] [PackScanner] preset loser: base=0x00005983 target Starfield.esm:00005983 pack='Z_Older_Sarah' preset='Z_Older_Sarah/Starfield.esm/00005983.json' is shadowed by alphabetically earlier pack='00_Existing_Sarah' preset='00_Existing_Sarah/Starfield.esm/00005983.json'",
      "[2026-12-16 12:00:02] [info] [PackScanner] startup scan complete; overlay runtime armed"
    ].join("\n"), "utf8");

    const ps1Path = path.join(repoRoot, "tools", "pack-maker", "osf-pack-maker.ps1");
    const bridgeChild = spawn("powershell.exe", [
      "-NoProfile",
      "-ExecutionPolicy", "Bypass",
      "-File", ps1Path,
      "-Serve",
      "-NoBrowser",
      "-GameDataPath", liveData,
      "-PluginsTxtPath", livePluginsTxt,
      "-LogPath", liveLogPath
    ], { stdio: ["ignore", "pipe", "pipe"] });

    try {
      const bridgeUrl = await new Promise((resolve, reject) => {
        let outBuf = "";
        let errBuf = "";
        const timer = setTimeout(() => reject(new Error(`Bridge startup timeout. stdout=${outBuf} stderr=${errBuf}`)), 15000);
        bridgeChild.stdout.on("data", chunk => {
          outBuf += chunk.toString("utf8");
          const m = outBuf.match(/\[OSF-BRIDGE-READY\]\s+url=(http:\/\/127\.0\.0\.1:\d+\/\?token=[0-9a-f]+)/i);
          if (m) {
            clearTimeout(timer);
            resolve(m[1]);
          }
        });
        bridgeChild.stderr.on("data", chunk => { errBuf += chunk.toString("utf8"); });
        bridgeChild.once("exit", code => {
          clearTimeout(timer);
          reject(new Error(`Bridge exited early (${code}). stdout=${outBuf} stderr=${errBuf}`));
        });
      });

      allowedBridgeOrigin = new URL(bridgeUrl).origin;
      const liveLoadDone = new Promise(resolve => cdp.on("Page.loadEventFired", resolve));
      await cdp.send("Page.navigate", { url: bridgeUrl });
      await liveLoadDone;

      await waitForEval("Boolean(document.querySelector('#mo2-bridge-bar [data-mo2-osf-installed=\"true\"]'))");

      const liveBarCheck = await cdp.eval(`(() => ({
        search: window.location.search,
        badge: document.getElementById('mode-env-badge').textContent,
        barText: document.getElementById('mo2-bridge-bar').innerText,
        finishLabel: document.getElementById('mo2-shutdown-btn').textContent,
        saveBtnHidden: document.getElementById('save-to-mo2-btn').classList.contains('hidden')
      }))()`);
      assert.equal(liveBarCheck.search, "", "Session token must be stripped from browser URL");
      assert.match(liveBarCheck.badge, /Live/);
      assert.match(liveBarCheck.barText, /OSF Identity\.dll ✓/);
      assert.match(liveBarCheck.barText, /2 enabled plugins/);
      assert.match(liveBarCheck.barText, /1 disabled/);
      assert.match(liveBarCheck.barText, /1 active pack/);
      assert.match(liveBarCheck.barText, /1 CharGen preset/);
      assert.equal(liveBarCheck.finishLabel, "Finish", "Outside MO2 (e.g. Vortex) the stop button must not mention MO2");
      assert.equal(liveBarCheck.saveBtnHidden, false);

      // Open CharGen Presets drawer & add LiveCharGen.json
      await cdp.eval("document.getElementById('mo2-toggle-presets-btn').click()");
      await waitForEval("Boolean(document.querySelector('[data-mo2-add-preset=\"LiveCharGen.json\"]'))");
      await cdp.eval("document.querySelector('[data-mo2-add-preset=\"LiveCharGen.json\"]').click()");
      await waitForEval("document.querySelectorAll('.preset-card').length === 1");

      // Assign Sarah Morgan -> verify live plugin/texture badges AND active MO2 conflict banner
      await cdp.eval(`(() => {
        const chip = [...document.querySelectorAll('.quick-chips .chip')].find(c => c.textContent === 'Sarah Morgan');
        chip.click();
      })()`);
      await waitForEval("Boolean(document.querySelector('[data-live-plugin=\"MissingHair.esm\"]') && document.querySelector('[data-live-target-conflict=\"shadowed\"]'))");

      const liveCardAudit = await cdp.eval(`(() => ({
        disabledPill: document.querySelector('[data-live-plugin="DisabledHair.esm"]')?.textContent || '',
        missingPill: document.querySelector('[data-live-plugin="MissingHair.esm"]')?.textContent || '',
        texPill: document.querySelector('[data-live-texture]')?.textContent || '',
        conflictBanner: document.querySelector('[data-live-target-conflict="shadowed"]')?.innerText || '',
        sidebarAudit: document.getElementById('pack-audit').innerText
      }))()`);
      assert.match(liveCardAudit.disabledPill, /Disabled in Plugins\.txt/);
      assert.match(liveCardAudit.missingPill, /Missing in MO2/);
      assert.match(liveCardAudit.texPill, /Found in Data\\/);
      assert.match(liveCardAudit.conflictBanner, /Active MO2 conflict: "00_Existing_Sarah" already targets Sarah Morgan/);
      assert.match(liveCardAudit.sidebarAudit, /Disabled in Plugins\.txt/);
      assert.match(liveCardAudit.sidebarAudit, /Missing in MO2/);
      assert.match(liveCardAudit.sidebarAudit, /1\/1 found loose in Data\\/);

      // Scan LyraFollower.esm straight from MO2 virtual Data
      await cdp.eval(`(() => {
        const sel = document.getElementById('mo2-plugin-select');
        sel.value = 'LyraFollower.esm';
        sel.dispatchEvent(new Event('change', { bubbles: true }));
        document.getElementById('mo2-scan-plugin-btn').click();
      })()`);
      await waitForEval("document.getElementById('scanned-plugins').innerText.includes('LyraFollower.esm')");
      assert.match(await cdp.eval("document.getElementById('scanned-plugins').innerText"), /LyraFollower\.esm \(1 NPCs/);

      // Save Pack to MO2 / Data + test 409 inline overwrite confirmation
      await cdp.eval(`(() => {
        const inp = document.getElementById('pack-name');
        inp.value = '00_Live_Saved_Pack';
        inp.dispatchEvent(new Event('input', { bubbles: true }));
      })()`);
      await cdp.eval("document.getElementById('save-to-mo2-btn').click()");
      await waitForEval("!document.getElementById('save-to-mo2-btn').disabled && document.getElementById('next-steps-host').innerText.includes('Saved \"00_Live_Saved_Pack\" to Data')");

      const savedPresetFile = path.join(liveSfseDir, "OSF", "Identity", "Packs", "00_Live_Saved_Pack", "Starfield.esm", "00005983.json");
      const savedReadmeFile = path.join(liveSfseDir, "OSF", "Identity", "Packs", "00_Live_Saved_Pack", "README.txt");
      assert.ok(fs.existsSync(savedPresetFile), "Saved preset file must exist in virtual Data");
      assert.ok(fs.existsSync(savedReadmeFile), "Saved README.txt must exist in virtual Data");
      const savedBuf = fs.readFileSync(savedPresetFile);
      assert.equal(savedBuf[0] === 0xef && savedBuf[1] === 0xbb && savedBuf[2] === 0xbf, false, "Saved preset must not contain a UTF-8 BOM");

      // Second save triggers 409 overwrite confirmation, then confirm succeeds
      await cdp.eval("document.getElementById('save-to-mo2-btn').click()");
      await waitForEval("Boolean(document.getElementById('confirm-mo2-overwrite-btn'))");
      await cdp.eval("document.getElementById('confirm-mo2-overwrite-btn').click()");
      await waitForEval("!document.getElementById('confirm-mo2-overwrite-btn')");

      // Open Active MO2 Packs drawer -> verify both packs + Load All button
      await cdp.eval("document.getElementById('mo2-toggle-packs-btn').click()");
      await waitForEval("Boolean(document.getElementById('mo2-load-all-packs-btn'))");
      const packsDrawerText = await cdp.eval("document.getElementById('mo2-drawer-packs').innerText");
      assert.match(packsDrawerText, /00_Existing_Sarah/);
      assert.match(packsDrawerText, /00_Live_Saved_Pack/);

      // Responsive overflow check with MO2 bar + drawer open
      for (const width of [1440, 820, 375]) {
        await cdp.send("Emulation.setDeviceMetricsOverride", { width, height: 900, deviceScaleFactor: 1, mobile: width < 500 });
        const overflow = await cdp.eval("document.documentElement.scrollWidth > window.innerWidth");
        assert.equal(overflow, false, `Horizontal overflow with MO2 bridge bar & drawer open at ${width}px`);
      }
      await cdp.send("Emulation.setDeviceMetricsOverride", { width: 1440, height: 900, deviceScaleFactor: 1, mobile: false });

      // Switch to Log Inspector -> auto-loads live OSF Identity.log
      await cdp.eval("document.getElementById('tab-log').click()");
      await waitForEval("document.getElementById('log-results').innerText.includes('00_Existing_Sarah')");
      const liveLogText = await cdp.eval("document.getElementById('log-results').innerText");
      assert.match(liveLogText, /Z_Older_Sarah/);
      assert.match(liveLogText, /00_Existing_Sarah/);

      // Click Finish -> bridge process exits cleanly with code 0 & UI disconnects
      await cdp.eval("document.getElementById('tab-builder').click()");
      const bridgeExitPromise = new Promise((resolve, reject) => {
        if (bridgeChild.exitCode !== null) return resolve(bridgeChild.exitCode);
        const t = setTimeout(() => reject(new Error("Bridge process did not exit after Finish")), 6000);
        bridgeChild.once("exit", code => { clearTimeout(t); resolve(code); });
      });
      await cdp.eval("document.getElementById('mo2-shutdown-btn').click()");
      await waitForEval("Boolean(document.querySelector('#mo2-bridge-bar.disconnected'))");
      const bridgeExitCode = await bridgeExitPromise;
      assert.equal(bridgeExitCode, 0, `Expected bridge process exit code 0, got ${bridgeExitCode}`);
      assert.equal(await cdp.eval("document.getElementById('save-to-mo2-btn').classList.contains('hidden')"), true);
      console.log("PASS Live MO2 / USVFS bridge end-to-end (live checks, plugin scan, direct Data save, overwrite confirm, live log, unlock)");
    } finally {
      allowedBridgeOrigin = null;
      if (bridgeChild.exitCode === null) {
        try { bridgeChild.kill(); } catch (_e) {}
      }
    }

    assert.deepEqual(externalRequests, [], `Unexpected external HTTP/HTTPS requests: ${externalRequests.join(", ")}`);
    assert.deepEqual(pageErrors, [], `Uncaught page errors: ${pageErrors.join("; ")}`);
    console.log("PASS headless browser UI verification complete");
  } finally {
    if (cdp) {
      try { await cdp.send("Browser.close"); } catch (_e) {}
      cdp.close();
    }
    const exited = new Promise(resolve => {
      if (child.exitCode !== null) return resolve();
      child.once("exit", resolve);
      setTimeout(() => { try { child.kill(); } catch (_e) {} resolve(); }, 1500);
    });
    await exited;
    try {
      fs.rmSync(tmpDir, { recursive: true, force: true, maxRetries: 15, retryDelay: 100 });
    } catch (_e) {}
  }
}

run().catch(err => {
  console.error(err);
  process.exitCode = 1;
});
