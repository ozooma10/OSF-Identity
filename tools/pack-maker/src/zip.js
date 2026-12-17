/* OSF Identity Pack Maker — Zero-dependency PKZIP 2.0 Writer & Reader
 * Supports creating MO2/Vortex-compatible .zip archives (DEFLATE via CompressionStream
 * with lossless STORE fallback) and reading dropped Nexus CharGenMenu preset .zip files.
 */
(function (root) {
  "use strict";

  const CRC_TABLE = (() => {
    const t = new Uint32Array(256);
    for (let i = 0; i < 256; i++) {
      let c = i;
      for (let k = 0; k < 8; k++) {
        c = (c & 1) ? (0xedb88320 ^ (c >>> 1)) : (c >>> 1);
      }
      t[i] = c >>> 0;
    }
    return t;
  })();

  function crc32(bytes) {
    let c = 0xffffffff;
    for (let i = 0; i < bytes.length; i++) {
      c = CRC_TABLE[(c ^ bytes[i]) & 0xff] ^ (c >>> 8);
    }
    return (c ^ 0xffffffff) >>> 0;
  }

  function toDosDateTime(date) {
    const d = date || new Date();
    const year = Math.max(1980, Math.min(2107, d.getFullYear()));
    const dosTime = ((d.getHours() & 0x1f) << 11) | ((d.getMinutes() & 0x3f) << 5) | ((d.getSeconds() >> 1) & 0x1f);
    const dosDate = (((year - 1980) & 0x7f) << 9) | (((d.getMonth() + 1) & 0x0f) << 5) | (d.getDate() & 0x1f);
    return { dosTime, dosDate };
  }

  async function deflateRaw(bytes) {
    if (typeof CompressionStream === "undefined") {
      return null;
    }
    try {
      const cs = new CompressionStream("deflate-raw");
      const writer = cs.writable.getWriter();
      const writePromise = writer.write(bytes).then(() => writer.close());
      writePromise.catch(() => {});
      const chunks = [];
      const reader = cs.readable.getReader();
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
    } catch (_e) {
      return null;
    }
  }

  async function inflateRaw(bytes, maxSize) {
    if (typeof DecompressionStream === "undefined") {
      throw new Error("Browser does not support DecompressionStream to extract compressed ZIP files.");
    }
    const ds = new DecompressionStream("deflate-raw");
    const writer = ds.writable.getWriter();
    const writePromise = writer.write(bytes).then(() => writer.close());
    writePromise.catch(() => {});
    const chunks = [];
    const reader = ds.readable.getReader();
    let total = 0;
    while (true) {
      const { done, value } = await reader.read();
      if (done) break;
      total += value.byteLength;
      if (maxSize > 0 && total > maxSize) {
        try { await reader.cancel(); } catch (_e) {}
        try { await writer.abort(); } catch (_e) {}
        throw new Error(`Decompressed ZIP entry exceeds maximum size (${maxSize} bytes).`);
      }
      chunks.push(value);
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

  async function createZip(entries, options) {
    const opts = options || {};
    const encoder = new TextEncoder();
    const { dosTime, dosDate } = toDosDateTime(opts.date || new Date(2026, 0, 1, 0, 0, 0));

    // Deterministic sorting matching build-release.ps1
    const normalized = entries.map(e => {
      const name = String(e.name).replace(/\\/g, "/").replace(/^\/+/, "");
      const segments = name.split("/");
      if (!name || name.endsWith("/") || segments.some(seg => !seg || seg === "." || seg === "..")) {
        throw new Error(`Invalid ZIP entry path: ${e.name}`);
      }
      const rawBytes = e.data instanceof Uint8Array
        ? e.data
        : (typeof e.data === "string" ? encoder.encode(e.data) : new Uint8Array(e.data));
      return { name, rawBytes };
    }).sort((a, b) => {
      const la = a.name.toLowerCase();
      const lb = b.name.toLowerCase();
      return la !== lb ? (la < lb ? -1 : 1) : (a.name < b.name ? -1 : a.name > b.name ? 1 : 0);
    });

    const seen = new Set();
    const prepared = [];
    for (const item of normalized) {
      const key = item.name.toLowerCase();
      if (seen.has(key)) {
        throw new Error(`Duplicate archive entry: ${item.name}`);
      }
      seen.add(key);

      const nameBytes = encoder.encode(item.name);
      const crc = crc32(item.rawBytes);
      let method = 0;
      let payload = item.rawBytes;

      if (opts.compress !== false && item.rawBytes.byteLength > 64) {
        const deflated = await deflateRaw(item.rawBytes);
        if (deflated && deflated.byteLength < item.rawBytes.byteLength) {
          method = 8;
          payload = deflated;
        }
      }
      prepared.push({
        nameBytes,
        crc,
        method,
        payload,
        uncompressedSize: item.rawBytes.byteLength,
        compressedSize: payload.byteLength,
        offset: 0
      });
    }

    let localSize = 0;
    let centralSize = 0;
    for (const p of prepared) {
      p.offset = localSize;
      localSize += 30 + p.nameBytes.byteLength + p.compressedSize;
      centralSize += 46 + p.nameBytes.byteLength;
    }

    const totalSize = localSize + centralSize + 22;
    const out = new Uint8Array(totalSize);
    const view = new DataView(out.buffer);
    let pos = 0;

    // Local file headers + payloads
    for (const p of prepared) {
      view.setUint32(pos, 0x04034b50, true);      // Local file header signature
      view.setUint16(pos + 4, 20, true);          // Version needed to extract (2.0)
      view.setUint16(pos + 6, 0x0800, true);      // General purpose bit flag (UTF-8)
      view.setUint16(pos + 8, p.method, true);    // Compression method
      view.setUint16(pos + 10, dosTime, true);
      view.setUint16(pos + 12, dosDate, true);
      view.setUint32(pos + 14, p.crc, true);
      view.setUint32(pos + 18, p.compressedSize, true);
      view.setUint32(pos + 22, p.uncompressedSize, true);
      view.setUint16(pos + 26, p.nameBytes.byteLength, true);
      view.setUint16(pos + 28, 0, true);          // Extra field length
      pos += 30;
      out.set(p.nameBytes, pos);
      pos += p.nameBytes.byteLength;
      out.set(p.payload, pos);
      pos += p.compressedSize;
    }

    const centralOffset = pos;
    for (const p of prepared) {
      view.setUint32(pos, 0x02014b50, true);      // Central directory file header
      view.setUint16(pos + 4, 20, true);          // Version made by
      view.setUint16(pos + 6, 20, true);          // Version needed
      view.setUint16(pos + 8, 0x0800, true);      // UTF-8 flag
      view.setUint16(pos + 10, p.method, true);
      view.setUint16(pos + 12, dosTime, true);
      view.setUint16(pos + 14, dosDate, true);
      view.setUint32(pos + 16, p.crc, true);
      view.setUint32(pos + 20, p.compressedSize, true);
      view.setUint32(pos + 24, p.uncompressedSize, true);
      view.setUint16(pos + 28, p.nameBytes.byteLength, true);
      view.setUint16(pos + 30, 0, true);          // Extra
      view.setUint16(pos + 32, 0, true);          // Comment
      view.setUint16(pos + 34, 0, true);          // Disk start
      view.setUint16(pos + 36, 0, true);          // Internal attrs
      view.setUint32(pos + 38, 0, true);          // External attrs
      view.setUint32(pos + 42, p.offset, true);   // Relative offset of local header
      pos += 46;
      out.set(p.nameBytes, pos);
      pos += p.nameBytes.byteLength;
    }

    // End of central directory record
    view.setUint32(pos, 0x06054b50, true);
    view.setUint16(pos + 4, 0, true);
    view.setUint16(pos + 6, 0, true);
    view.setUint16(pos + 8, prepared.length, true);
    view.setUint16(pos + 10, prepared.length, true);
    view.setUint32(pos + 12, centralSize, true);
    view.setUint32(pos + 16, centralOffset, true);
    view.setUint16(pos + 20, 0, true);

    return out;
  }

  async function extractPackArchive(buffer) {
    const bytes = buffer instanceof Uint8Array ? buffer : new Uint8Array(buffer);
    const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
    if (bytes.byteLength < 22) {
      throw new Error("File is too small to be a valid ZIP archive.");
    }

    // Locate End of Central Directory (search backwards up to 64 KiB + 22 bytes)
    const minPos = Math.max(0, bytes.byteLength - 65557);
    let eocd = -1;
    for (let i = bytes.byteLength - 22; i >= minPos; i--) {
      if (view.getUint32(i, true) === 0x06054b50) {
        const commentLen = view.getUint16(i + 20, true);
        if (i + 22 + commentLen === bytes.byteLength) {
          eocd = i;
          break;
        }
      }
    }
    if (eocd < 0) {
      throw new Error("Could not find ZIP central directory (is this a .7z or .rar file? Extract it first and drop the .json/.npc file).");
    }

    const totalEntries = view.getUint16(eocd + 10, true);
    const cdSize = view.getUint32(eocd + 12, true);
    const cdOffset = view.getUint32(eocd + 16, true);
    if (cdOffset + cdSize > eocd) {
      throw new Error("Corrupted ZIP central directory.");
    }

    const decoder = new TextDecoder("utf-8", { fatal: false });
    const extracted = [];
    let hasFomod = false;
    let pos = cdOffset;

    for (let i = 0; i < totalEntries && pos + 46 <= cdOffset + cdSize; i++) {
      if (view.getUint32(pos, true) !== 0x02014b50) {
        throw new Error("Unexpected central directory signature in ZIP archive.");
      }
      const method = view.getUint16(pos + 10, true);
      const expectedCrc = view.getUint32(pos + 16, true);
      const compSize = view.getUint32(pos + 20, true);
      const uncompSize = view.getUint32(pos + 24, true);
      const nameLen = view.getUint16(pos + 28, true);
      const extraLen = view.getUint16(pos + 30, true);
      const commentLen = view.getUint16(pos + 32, true);
      const localOff = view.getUint32(pos + 42, true);

      const entryName = decoder.decode(bytes.subarray(pos + 46, pos + 46 + nameLen)).replace(/\\/g, "/");
      pos += 46 + nameLen + extraLen + commentLen;

      if (!entryName || entryName.endsWith("/") || entryName.includes("__MACOSX/")) continue;
      const lower = entryName.toLowerCase();
      if (/(?:^|\/)fomod\/moduleconfig\.xml$/.test(lower)) {
        hasFomod = true;
        continue;
      }
      if (!lower.endsWith(".json") && !lower.endsWith(".npc") && !lower.endsWith(".ref")) continue;
      // Ignore common non-preset metadata JSONs inside archives
      const base = entryName.split("/").pop();
      const baseLower = base.toLowerCase();
      if (baseLower === "manifest.json" || baseLower === "package.json" || baseLower === "metadata.json") continue;
      const maxSize = lower.endsWith(".ref") ? 4096 : 32 * 1024 * 1024;
      if (uncompSize === 0 || uncompSize > maxSize) continue;

      if (localOff + 30 > bytes.byteLength || view.getUint32(localOff, true) !== 0x04034b50) {
        throw new Error(`Invalid local header for ZIP member "${entryName}".`);
      }
      const lNameLen = view.getUint16(localOff + 26, true);
      const lExtraLen = view.getUint16(localOff + 28, true);
      const dataStart = localOff + 30 + lNameLen + lExtraLen;
      if (dataStart + compSize > bytes.byteLength) {
        throw new Error(`Truncated data for ZIP member "${entryName}".`);
      }

      const compSlice = bytes.subarray(dataStart, dataStart + compSize);
      let raw;
      if (method === 0) {
        if (compSlice.byteLength > maxSize) {
          throw new Error(`ZIP entry "${entryName}" exceeds maximum size (${maxSize} bytes).`);
        }
        raw = compSlice.slice();
      } else if (method === 8) {
        raw = await inflateRaw(compSlice, maxSize);
      } else {
        throw new Error(`Unsupported ZIP compression method (${method}) for "${entryName}". Extract the archive first and drop the .json/.npc file.`);
      }
      if (crc32(raw) !== expectedCrc) {
        throw new Error(`CRC-32 checksum mismatch when reading "${entryName}" from ZIP.`);
      }

      extracted.push({
        entryPath: entryName,
        fileName: base,
        bytes: raw,
        packInfo: parseIdentityPackEntryPath(entryName),
        charGenRefPath: parseCharGenPresetEntryPath(entryName)
      });
    }

    return { presets: extracted, hasFomod };
  }

  async function extractPresetsFromZip(buffer) {
    const res = await extractPackArchive(buffer);
    return res.presets;
  }

  function parseCharGenPresetEntryPath(entryPath) {
    const norm = String(entryPath || "").replace(/\\/g, "/").replace(/^\/+/, "");
    const m = norm.match(/(?:^|\/)sfse\/plugins\/chargen\/presets\/(.+\.(?:json|npc))$/i);
    if (!m) return null;
    const rel = m[1];
    if (rel.split("/").some(seg => !seg || seg === "." || seg === "..")) {
      return null;
    }
    return rel;
  }

  function parseIdentityPackEntryPath(entryPath) {
    const norm = String(entryPath || "").replace(/\\/g, "/").replace(/^\/+/, "");
    // Match SFSE/Plugins/OSF/Identity/Packs/<Pack>/<Plugin.esm>/<HexFormID>.<json|npc|ref>
    // with any optional leading Data/ or wrapper mod folder (e.g. MO2 mod folders & Nexus ZIPs).
    const fullMatch = norm.match(/(?:^|\/)sfse\/plugins\/osf\/identity\/packs\/([^/]+)\/([^/]+\.(?:esm|esp|esl))\/([0-9a-f]{1,8})\.(json|npc|ref)$/i);
    if (fullMatch) {
      const fid = parseInt(fullMatch[3], 16);
      if (Number.isFinite(fid) && fid > 0 && fid <= 0x00ffffff) {
        return {
          packName: fullMatch[1],
          plugin: fullMatch[2],
          localFormId: fid.toString(16).toUpperCase().padStart(8, "0"),
          ext: fullMatch[4].toLowerCase()
        };
      }
    }
    // Also match loose folder drops: <Pack>/<Plugin.esm>/<HexFormID>.<json|npc|ref>
    const shortMatch = norm.match(/^([^/]+)\/([^/]+\.(?:esm|esp|esl))\/([0-9a-f]{1,8})\.(json|npc|ref)$/i);
    if (shortMatch) {
      const fid = parseInt(shortMatch[3], 16);
      if (Number.isFinite(fid) && fid > 0 && fid <= 0x00ffffff) {
        return {
          packName: shortMatch[1],
          plugin: shortMatch[2],
          localFormId: fid.toString(16).toUpperCase().padStart(8, "0"),
          ext: shortMatch[4].toLowerCase()
        };
      }
    }
    return null;
  }

  const api = { crc32, createZip, extractPackArchive, extractPresetsFromZip, parseIdentityPackEntryPath, parseCharGenPresetEntryPath };

  if (typeof module !== "undefined" && module.exports) {
    module.exports = api;
  } else {
    root.OSFPackMaker = Object.assign(root.OSFPackMaker || {}, { zip: api });
  }
})(typeof globalThis !== "undefined" ? globalThis : this);
