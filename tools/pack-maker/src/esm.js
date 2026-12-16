/* OSF Identity Pack Maker — Zero-dependency Starfield .esm/.esp/.esl NPC Scanner
 * Reads TES4 header (plugin tier, masters, localized flag) and top-level NPC_ / RACE groups
 * locally in the browser or Node so users can target modded NPCs without touching FormIDs.
 */
(function (root) {
  "use strict";

  const HUMAN_RACE_LOCAL = 0x0000347d;

  function readAscii(bytes, offset, len) {
    let out = "";
    for (let i = 0; i < len; i++) {
      out += String.fromCharCode(bytes[offset + i]);
    }
    return out;
  }

  function decodeNullTerminatedUtf8(bytes) {
    let end = bytes.length;
    while (end > 0 && bytes[end - 1] === 0) end--;
    return new TextDecoder("utf-8", { fatal: false }).decode(bytes.subarray(0, end));
  }

  async function inflateZlib(bytes) {
    if (typeof DecompressionStream !== "undefined") {
      const ds = new DecompressionStream("deflate");
      const writer = ds.writable.getWriter();
      const writePromise = writer.write(bytes).then(() => writer.close());
      writePromise.catch(() => {});
      const chunks = [];
      const reader = ds.readable.getReader();
      let total = 0;
      while (true) {
        const { done, value } = await reader.read();
        if (done) break;
        chunks.push(value);
        total += value.byteLength;
      }
      await writePromise;
      const out = new Uint8Array(total);
      let off = 0;
      for (const ch of chunks) {
        out.set(ch, off);
        off += ch.byteLength;
      }
      return out;
    }
    if (typeof require === "function") {
      return new Uint8Array(require("zlib").inflateSync(bytes));
    }
    throw new Error("DecompressionStream is unavailable in this environment.");
  }

  function prettifyEditorId(edid) {
    if (!edid) return "";
    return edid
      .replace(/^[^_]+_/, "")
      .replace(/_/g, " ")
      .replace(/([a-z])([A-Z])/g, "$1 $2")
      .replace(/\s+/g, " ")
      .trim() || edid;
  }

  function parseStringsFile(buffer) {
    const bytes = buffer instanceof Uint8Array ? buffer : new Uint8Array(buffer);
    if (bytes.byteLength < 8) return new Map();
    const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
    const count = view.getUint32(0, true);
    const base = 8 + count * 8;
    if (base > bytes.byteLength) return new Map();
    const decoder = new TextDecoder("utf-8", { fatal: false });
    const map = new Map();
    for (let i = 0; i < count; i++) {
      const id = view.getUint32(8 + i * 8, true);
      const rel = view.getUint32(12 + i * 8, true);
      const start = base + rel;
      if (start >= bytes.byteLength) continue;
      let end = start;
      while (end < bytes.byteLength && bytes[end] !== 0) end++;
      map.set(id, decoder.decode(bytes.subarray(start, end)));
    }
    return map;
  }

  function formatHex8(n) {
    return (n >>> 0).toString(16).toUpperCase().padStart(8, "0");
  }

  async function scanPluginBuffer(pluginFileName, buffer, options) {
    const opts = options || {};
    const stringsMap = opts.stringsMap || null;
    const bytes = buffer instanceof Uint8Array ? buffer : new Uint8Array(buffer);
    const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);

    if (bytes.byteLength < 24 || readAscii(bytes, 0, 4) !== "TES4") {
      throw new Error(`"${pluginFileName}" is not a valid Bethesda .esm/.esp/.esl plugin (missing TES4 header).`);
    }

    const headerSize = view.getUint32(4, true);
    const headerFlags = view.getUint32(8, true);
    const localized = (headerFlags & 0x80) !== 0;
    const isEslExt = String(pluginFileName || "").toLowerCase().endsWith(".esl");
    const tier = ((headerFlags & 0x100) || isEslExt) ? "small" : ((headerFlags & 0x400) ? "medium" : "full");
    const ownedMask = tier === "small" ? 0x00000fff : (tier === "medium" ? 0x0000ffff : 0x00ffffff);

    let pos = 24;
    const headerEnd = 24 + headerSize;
    if (headerEnd > bytes.byteLength) {
      throw new Error(`"${pluginFileName}" has a truncated TES4 header.`);
    }

    const masters = [];
    while (pos + 6 <= headerEnd) {
      const subType = readAscii(bytes, pos, 4);
      const subLen = view.getUint16(pos + 4, true);
      pos += 6;
      if (pos + subLen > headerEnd) break;
      if (subType === "MAST") {
        masters.push(decodeNullTerminatedUtf8(bytes.subarray(pos, pos + subLen)));
      }
      pos += subLen;
    }

    const starfieldMasterIdx = masters.findIndex(m => m.toLowerCase() === "starfield.esm");
    const customRaces = new Map();
    const npcs = [];
    pos = headerEnd;

    while (pos + 24 <= bytes.byteLength) {
      const groupSig = readAscii(bytes, pos, 4);
      const groupSize = view.getUint32(pos + 4, true);
      const groupLabel = readAscii(bytes, pos + 8, 4);
      if (groupSig !== "GRUP" || groupSize < 24 || pos + groupSize > bytes.byteLength) {
        break;
      }
      const groupEnd = pos + groupSize;
      pos += 24;

      if (groupLabel === "RACE" || groupLabel === "NPC_") {
        while (pos + 24 <= groupEnd) {
          const recSig = readAscii(bytes, pos, 4);
          const recSize = view.getUint32(pos + 4, true);
          const recFlags = view.getUint32(pos + 8, true);
          const rawFormId = view.getUint32(pos + 12, true);
          pos += 24;
          if (pos + recSize > groupEnd) break;

          let payload = bytes.subarray(pos, pos + recSize);
          pos += recSize;

          if (recSig !== groupLabel) continue;
          if ((recFlags & 0x40000) !== 0) {
            if (payload.byteLength < 4) continue;
            payload = await inflateZlib(payload.subarray(4));
          }

          let p2 = 0;
          const pv = new DataView(payload.buffer, payload.byteOffset, payload.byteLength);
          let edid = "";
          let full = "";
          let acbsFlags = null;
          let rnam = null;

          while (p2 + 6 <= payload.byteLength) {
            let k = readAscii(payload, p2, 4);
            let l = pv.getUint16(p2 + 4, true);
            p2 += 6;
            if (k === "XXXX") {
              if (p2 + 4 > payload.byteLength) break;
              const realLen = pv.getUint32(p2, true);
              p2 += l;
              if (p2 + 6 > payload.byteLength) break;
              k = readAscii(payload, p2, 4);
              p2 += 6;
              l = realLen;
            }
            if (p2 + l > payload.byteLength) break;
            const slice = payload.subarray(p2, p2 + l);
            p2 += l;

            if (k === "EDID") {
              edid = decodeNullTerminatedUtf8(slice);
            } else if (k === "FULL") {
              if (localized && slice.byteLength === 4) {
                const sid = new DataView(slice.buffer, slice.byteOffset, 4).getUint32(0, true);
                full = (stringsMap && stringsMap.get(sid)) || "";
              } else {
                full = decodeNullTerminatedUtf8(slice);
              }
            } else if (k === "ACBS" && slice.byteLength >= 4) {
              acbsFlags = new DataView(slice.buffer, slice.byteOffset, 4).getUint32(0, true);
            } else if (k === "RNAM" && slice.byteLength === 4) {
              rnam = new DataView(slice.buffer, slice.byteOffset, 4).getUint32(0, true);
            }
          }

          const modIdx = (rawFormId >>> 24) & 0xff;
          const isOwned = modIdx >= masters.length;

          if (groupLabel === "RACE") {
            const raceLocal = isOwned ? (rawFormId & ownedMask) : (rawFormId & 0x00ffffff);
            const raceOwner = isOwned ? pluginFileName : masters[modIdx];
            customRaces.set(rawFormId, {
              edid: edid || `Race_${formatHex8(raceLocal)}`,
              ref: `${raceOwner}|${raceLocal.toString(16).toUpperCase()}`
            });
            continue;
          }

          if (acbsFlags === null) continue;
          const isFemale = (acbsFlags & 0x01) !== 0;
          const isUnique = (acbsFlags & 0x20) !== 0;
          const ownerPlugin = isOwned ? pluginFileName : masters[modIdx];
          const localId = isOwned ? (rawFormId & ownedMask) : (rawFormId & 0x00ffffff);
          if (localId === 0 || (ownerPlugin.toLowerCase() === "starfield.esm" && localId === 7)) continue;

          const upperEdid = edid.toUpperCase();
          if (upperEdid.includes("AUDIOONLY") || upperEdid.includes("NOAPPEARANCEDATA")) continue;

          const displayName = (full && full.trim()) || prettifyEditorId(edid) || `NPC ${formatHex8(localId)}`;
          npcs.push({
            n: displayName,
            p: ownerPlugin,
            id: formatHex8(localId),
            s: isFemale ? "F" : "M",
            g: "mod",
            tag: isOwned ? pluginFileName : `Override of ${ownerPlugin}`,
            e: edid,
            unique: isUnique,
            override: !isOwned,
            race: "Unknown",
            isHuman: false,
            sourcePlugin: pluginFileName,
            _rnam: rnam
          });
        }
      }
      pos = groupEnd;
    }

    for (const npc of npcs) {
      const rnam = npc._rnam;
      delete npc._rnam;
      if (rnam === null) continue;
      const rModIdx = (rnam >>> 24) & 0xff;
      const rLocal = rnam & 0x00ffffff;
      if ((starfieldMasterIdx >= 0 && rModIdx === starfieldMasterIdx && rLocal === HUMAN_RACE_LOCAL) ||
          (pluginFileName.toLowerCase() === "starfield.esm" && rnam === HUMAN_RACE_LOCAL)) {
        npc.race = "HumanRace";
        npc.isHuman = true;
      } else if (customRaces.has(rnam)) {
        const cr = customRaces.get(rnam);
        npc.race = `${cr.edid} (${cr.ref})`;
      } else if (rModIdx < masters.length) {
        npc.race = `${masters[rModIdx]}|${rLocal.toString(16).toUpperCase()}`;
      } else {
        npc.race = `${pluginFileName}|${(rnam & ownedMask).toString(16).toUpperCase()}`;
      }
    }

    npcs.sort((a, b) => {
      if (a.override !== b.override) return a.override ? 1 : -1;
      if (a.unique !== b.unique) return a.unique ? -1 : 1;
      const na = a.n.toLowerCase();
      const nb = b.n.toLowerCase();
      return na !== nb ? (na < nb ? -1 : 1) : a.id.localeCompare(b.id);
    });

    return {
      plugin: pluginFileName,
      tier,
      localized,
      masters,
      npcs
    };
  }

  const api = { scanPluginBuffer, parseStringsFile };

  if (typeof module !== "undefined" && module.exports) {
    module.exports = api;
  } else {
    root.OSFPackMaker = Object.assign(root.OSFPackMaker || {}, { esm: api });
  }
})(typeof globalThis !== "undefined" ? globalThis : this);
