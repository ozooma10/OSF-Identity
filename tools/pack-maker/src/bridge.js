/* OSF Identity Pack Maker — Loopback MO2 / Live Load-Order Bridge Client
 * Activates ONLY when served by osf-pack-maker.ps1 -Serve on 127.0.0.1 / localhost
 * with a per-session ?token=... parameter. Makes zero requests when opened offline or on GitHub Pages.
 */
(function (root) {
  "use strict";

  const state = {
    active: false,
    disconnected: false,
    token: ""
  };

  function initFromLocation(loc, hist) {
    state.active = false;
    state.disconnected = false;
    state.token = "";
    if (!loc || !loc.hostname) return false;
    const host = String(loc.hostname).toLowerCase();
    if (host !== "127.0.0.1" && host !== "localhost") return false;

    const params = new URLSearchParams(loc.search || "");
    const tok = (params.get("token") || "").trim();
    if (!/^[0-9a-f]{16,128}$/i.test(tok)) return false;

    state.token = tok;
    state.active = true;

    // Strip the session token from the browser address bar so URLs/screenshots never leak it
    if (hist && typeof hist.replaceState === "function") {
      try {
        params.delete("token");
        const rem = params.toString();
        const cleanUrl = (loc.pathname || "/") + (rem ? `?${rem}` : "") + (loc.hash || "");
        hist.replaceState(null, "", cleanUrl);
      } catch (_e) {}
    }
    return true;
  }

  function isActive() {
    return state.active && !state.disconnected;
  }

  function wasConnected() {
    return state.active;
  }

  function isDisconnected() {
    return state.disconnected;
  }

  function bytesToBase64(bytes) {
    const arr = bytes instanceof Uint8Array ? bytes : new Uint8Array(bytes);
    const chunkSize = 0x8000;
    const parts = [];
    for (let i = 0; i < arr.length; i += chunkSize) {
      const slice = arr.subarray(i, Math.min(i + chunkSize, arr.length));
      let bin = "";
      for (let j = 0; j < slice.length; j++) {
        bin += String.fromCharCode(slice[j]);
      }
      parts.push(bin);
    }
    return btoa(parts.join(""));
  }

  async function apiFetch(path, options) {
    if (!state.active || state.disconnected) {
      throw new Error("MO2 live bridge is not connected.");
    }
    const opts = options || {};
    const headers = Object.assign({}, opts.headers || {}, {
      "X-OSF-Token": state.token
    });
    const resp = await fetch(path, Object.assign({}, opts, { headers, cache: "no-store" }));
    return resp;
  }

  async function apiJson(path, options) {
    const resp = await apiFetch(path, options);
    let data = null;
    try {
      data = await resp.json();
    } catch (_e) {
      data = { ok: false, error: `Unexpected bridge response (HTTP ${resp.status}).` };
    }
    if (!resp.ok && !data.alreadyExists) {
      throw new Error(data.error || `Bridge request failed (HTTP ${resp.status}).`);
    }
    return { status: resp.status, data };
  }

  async function getStatus() {
    const { data } = await apiJson("/api/status", { method: "GET" });
    return data;
  }

  async function checkAssets(payload) {
    const { data } = await apiJson("/api/check-assets", {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify(payload || {})
    });
    return data;
  }

  async function listPresets() {
    const { data } = await apiJson("/api/presets", { method: "GET" });
    return data.presets || [];
  }

  async function fetchPresetFile(source, name) {
    const q = new URLSearchParams({ source: String(source || "data"), name: String(name || "") });
    const resp = await apiFetch(`/api/preset-file?${q.toString()}`, { method: "GET" });
    if (!resp.ok) throw new Error(`Could not load preset "${name}" (HTTP ${resp.status}).`);
    return new Uint8Array(await resp.arrayBuffer());
  }

  async function fetchPackFile(pack, plugin, file) {
    const q = new URLSearchParams({ pack: String(pack || ""), plugin: String(plugin || ""), file: String(file || "") });
    const resp = await apiFetch(`/api/pack-file?${q.toString()}`, { method: "GET" });
    if (!resp.ok) throw new Error(`Could not load "${pack}/${plugin}/${file}" (HTTP ${resp.status}).`);
    return new Uint8Array(await resp.arrayBuffer());
  }

  async function fetchPluginFile(name) {
    const q = new URLSearchParams({ name: String(name || "") });
    const resp = await apiFetch(`/api/plugin-file?${q.toString()}`, { method: "GET" });
    if (!resp.ok) throw new Error(`Could not read plugin "${name}" (HTTP ${resp.status}).`);
    return new Uint8Array(await resp.arrayBuffer());
  }

  async function fetchPluginStrings(name) {
    const q = new URLSearchParams({ name: String(name || "") });
    const resp = await apiFetch(`/api/plugin-strings?${q.toString()}`, { method: "GET" });
    if (resp.status === 404) return null;
    if (!resp.ok) return null;
    return new Uint8Array(await resp.arrayBuffer());
  }

  async function fetchLog() {
    const { data } = await apiJson("/api/log", { method: "GET" });
    return data;
  }

  async function savePack(packName, files, overwrite) {
    const encoded = (files || []).map(f => ({
      relPath: f.relPath,
      base64: bytesToBase64(f.data instanceof Uint8Array ? f.data : new TextEncoder().encode(String(f.data)))
    }));
    const { status, data } = await apiJson("/api/save-pack", {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({
        packName,
        overwrite: Boolean(overwrite),
        files: encoded
      })
    });
    return { status, ...data };
  }

  async function shutdown() {
    if (!state.active || state.disconnected) return;
    try {
      await apiFetch("/api/shutdown", { method: "POST" });
    } catch (_e) {}
    state.disconnected = true;
  }

  function summarizePluginStatus(status) {
    if (status === "enabled") return { cls: "ok", text: "✓ Enabled in load order" };
    if (status === "disabled") return { cls: "warn", text: "⚠ Disabled in Plugins.txt" };
    if (status === "missing") return { cls: "err", text: "✕ Missing in MO2" };
    return null;
  }

  function summarizeTextureStatus(status) {
    if (status === "found_loose") return { cls: "ok", text: "✓ Found in Data\\" };
    if (status === "not_found_loose") return { cls: "warn", text: "⚠ Not found loose in Data\\" };
    return null;
  }

  // Auto-initialize in browser environments (never touches network during init)
  if (typeof window !== "undefined" && window.location) {
    initFromLocation(window.location, window.history);
  }

  const api = {
    initFromLocation,
    isActive,
    wasConnected,
    isDisconnected,
    bytesToBase64,
    getStatus,
    checkAssets,
    listPresets,
    fetchPresetFile,
    fetchPackFile,
    fetchPluginFile,
    fetchPluginStrings,
    fetchLog,
    savePack,
    shutdown,
    summarizePluginStatus,
    summarizeTextureStatus
  };

  if (typeof module !== "undefined" && module.exports) {
    module.exports = api;
  } else {
    root.OSFPackMaker = Object.assign(root.OSFPackMaker || {}, { bridge: api });
  }
})(typeof globalThis !== "undefined" ? globalThis : this);
