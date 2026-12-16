/* OSF Identity Pack Maker — Multi-Pack Conflict & Mix Resolver Engine
 * Mirrors src/Config/AssignmentSelection.cpp ordinal ASCII tie-breaking so
 * players can simulate in-game pack precedence and mix looks from 2+ packs.
 */
(function (root) {
  "use strict";

  const validator = (typeof module !== "undefined" && module.exports)
    ? require("./validator.js")
    : root.OSFPackMaker.validator;

  function compareOrdinal(a, b) {
    const sa = String(a || "");
    const sb = String(b || "");
    const len = Math.min(sa.length, sb.length);
    for (let i = 0; i < len; i++) {
      const diff = sa.charCodeAt(i) - sb.charCodeAt(i);
      if (diff !== 0) return diff;
    }
    return sa.length - sb.length;
  }

  // Exact mirror of Config::IdentityLess in src/Config/AssignmentSelection.cpp
  function compareCandidateIdentity(left, right) {
    const lp = String(left.packId || "");
    const rp = String(right.packId || "");
    let c = compareOrdinal(validator.foldAscii(lp), validator.foldAscii(rp));
    if (c !== 0) return c;
    c = compareOrdinal(lp, rp);
    if (c !== 0) return c;

    const lpl = String(left.plugin || "");
    const rpl = String(right.plugin || "");
    c = compareOrdinal(validator.foldAscii(lpl), validator.foldAscii(rpl));
    if (c !== 0) return c;
    c = compareOrdinal(lpl, rpl);
    if (c !== 0) return c;

    const lfid = typeof left.localFormIdNum === "number"
      ? left.localFormIdNum
      : (validator.parseLocalFormId(left.localFormId) || 0);
    const rfid = typeof right.localFormIdNum === "number"
      ? right.localFormIdNum
      : (validator.parseLocalFormId(right.localFormId) || 0);
    if (lfid !== rfid) return lfid - rfid;

    return (left.index || 0) - (right.index || 0);
  }

  function comparePackIdOrdinal(a, b) {
    const c = compareOrdinal(validator.foldAscii(a), validator.foldAscii(b));
    return c !== 0 ? c : compareOrdinal(a, b);
  }

  function analyzeMultiPackState(slots) {
    const list = Array.isArray(slots) ? slots : [];
    const packSet = new Set();
    const byTarget = new Map(); // foldedPlugin:FIDHEX -> array of { slot, index, packId, plugin, localFormId, localFormIdNum }

    for (let i = 0; i < list.length; i++) {
      const slot = list[i];
      if (!slot) continue;
      const packId = String(slot.sourcePackName || "").trim();
      if (packId) packSet.add(packId);
      if (!slot.target) continue;
      const fidNum = validator.parseLocalFormId(slot.target.localFormId);
      if (fidNum === null || fidNum === 0) continue;
      const fidHex = validator.formatLocalFormId(fidNum);
      const key = `${validator.foldAscii(slot.target.plugin)}:${fidHex}`;
      if (!byTarget.has(key)) byTarget.set(key, []);
      byTarget.get(key).push({
        slot,
        slotId: slot.id,
        index: i,
        packId,
        plugin: slot.target.plugin,
        localFormId: fidHex,
        localFormIdNum: fidNum
      });
    }

    const sourcePacks = [...packSet].sort(comparePackIdOrdinal);
    const conflicts = [];
    const conflictSlotIds = new Set();

    for (const [targetKey, group] of byTarget.entries()) {
      if (group.length < 2) continue;
      const hasPackPrecedence = group.every(item => Boolean(item.packId));
      const ordered = hasPackPrecedence
        ? [...group].sort(compareCandidateIdentity)
        : [...group];
      const winner = ordered[0];
      const npcName = (winner.slot.target && winner.slot.target.name)
        ? winner.slot.target.name
        : `${winner.plugin}:${winner.localFormId}`;

      for (const item of ordered) {
        conflictSlotIds.add(item.slotId);
      }

      conflicts.push({
        targetKey,
        npcName,
        plugin: winner.plugin,
        localFormId: winner.localFormId,
        hasPackPrecedence,
        winnerSlotId: winner.slotId,
        winnerPackId: hasPackPrecedence ? winner.packId : null,
        candidates: ordered.map((item, idx) => ({
          slotId: item.slotId,
          slot: item.slot,
          packId: item.packId,
          isAlphabeticalWinner: hasPackPrecedence && idx === 0,
          shadowedByPack: (hasPackPrecedence && idx > 0) ? winner.packId : null
        }))
      });
    }

    conflicts.sort((a, b) => compareOrdinal(a.npcName.toLowerCase(), b.npcName.toLowerCase()));

    return {
      sourcePacks,
      isMultiPack: sourcePacks.length >= 2,
      conflicts,
      conflictSlotIds
    };
  }

  function suggestOverridePackName(currentName, sourcePacks, authorName) {
    const trimmed = String(currentName || "").trim();
    const packSet = new Set((sourcePacks || []).map(p => validator.foldAscii(p)));
    const stripped = trimmed.replace(/^(00_|zzz_)/i, "");
    const authorPrefix = String(authorName || "").trim()
      ? `${validator.sanitizePackName(authorName)}_`
      : "";

    if (!stripped || packSet.has(validator.foldAscii(trimmed)) || packSet.has(validator.foldAscii(stripped))) {
      return `00_${validator.sanitizePackName(`${authorPrefix}Custom_Mix`)}`;
    }
    return `00_${validator.sanitizePackName(stripped)}`;
  }

  const api = {
    compareOrdinal,
    comparePackIdOrdinal,
    compareCandidateIdentity,
    analyzeMultiPackState,
    suggestOverridePackName
  };

  if (typeof module !== "undefined" && module.exports) {
    module.exports = api;
  } else {
    root.OSFPackMaker = Object.assign(root.OSFPackMaker || {}, { mixer: api });
  }
})(typeof globalThis !== "undefined" ? globalThis : this);
