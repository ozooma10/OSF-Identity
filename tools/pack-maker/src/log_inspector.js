/* OSF Identity Pack Maker — OSF Identity.log Inspector
 * Parses real log lines emitted by PackScanner.cpp, OverlayRuntime.cpp, FaceSaveGuard.cpp,
 * FaceTextureCompositor.cpp, and main.cpp into plain-English troubleshooting diagnostics.
 */
(function (root) {
  "use strict";

  function buildCatalogLookup(catalog) {
    const byKey = new Map();
    if (catalog && Array.isArray(catalog.npcs)) {
      for (const npc of catalog.npcs) {
        byKey.set(`${npc.p.toLowerCase()}:${npc.id.toUpperCase()}`, npc);
      }
    }
    return byKey;
  }

  function lookupNpcName(byKey, plugin, hexId) {
    if (!plugin || !hexId) return null;
    const npc = byKey.get(`${plugin.toLowerCase()}:${hexId.toUpperCase().padStart(8, "0")}`);
    return npc ? npc.n : null;
  }

  function hintForRejection(code, field, value) {
    switch (code) {
      case "plugin_not_loaded":
        return `Enable "${value}" in MO2/Vortex and fully restart Starfield.`;
      case "target_sex_mismatch":
        return "This preset's gender does not match the target NPC. OSF Identity does not convert between Male and Female.";
      case "target_race_mismatch":
        return "This preset's race differs from the target NPC's race. Export a preset using the target NPC's race.";
      case "texture_not_found":
        return `Install the texture/makeup mod that provides "${value}".`;
      case "headpart_not_found":
        return `Headpart "${value}" could not be found. Check that all required hair/eye mods are installed and up to date.`;
      case "headpart_not_valid_for_race":
        return `Headpart "${value}" is not valid for the target NPC's race.`;
      case "color_catalog_atom_not_found":
        return `Color "${value}" (${field}) is missing from the game's FaceDB catalog or selected headpart palette.`;
      case "bone_slider_not_found":
        return "This preset uses face sliders your game doesn't have. Install the face slider mod it was made with (such as Facial Preset Settings) and fully restart Starfield.";
      case "package_root_missing":
        return "No packs folder exists yet. Install at least one OSF Identity appearance pack under Data/SFSE/Plugins/OSF/Identity/Packs/.";
      case "invalid_convention_layout":
        return "Move preset files inside Packs/<PackName>/<OwningPlugin>/<LocalFormID>.<json|npc|ref>.";
      case "invalid_convention_plugin":
        return "Rename the target folder to an owning plugin filename ending in .esm, .esp, or .esl.";
      case "invalid_convention_form_id":
        return "Rename the preset to the target's 1–8 digit hexadecimal plugin-local FormID (without 0x, <= 00FFFFFF).";
      case "duplicate_target":
        return "This pack contains two presets for the same NPC. Keep only one (.json, .npc, or .ref).";
      case "referenced_preset_missing":
        return "Install the required CharGenMenu preset mod so the referenced preset exists under Data/SFSE/Plugins/Chargen/Presets/, then restart Starfield.";
      case "invalid_reference":
        return "Fix the .ref file so it contains a single relative path ending in .json or .npc under Data/SFSE/Plugins/Chargen/Presets/.";
      case "unsupported_version":
        return "Re-export the preset using CharGenMenu Version 2.";
      case "missing_dependency":
        return "CharGenMenu JSON Dependencies must list every plugin referenced by Race and HeadParts.";
      case "missing_slider_group":
        return "In Creation Kit .npc presets, a facial bone slider with ID 0 must specify a non-empty GroupName.";
      case "duplicate_numeric_id":
        return "Remove duplicate numeric ID spellings (such as '0108' and '108') from Morphs or AdditionalSliders.";
      case "reserved_pack_name":
        return "Rename this folder under Packs/. 'CharUI Studio' is reserved for edits saved in CharUI Studio.";
      default:
        return "Check the preset in Pack Builder to verify its format, target plugin, and required mods.";
    }
  }

  function parseIdentityLog(logText, catalog) {
    const byKey = buildCatalogLookup(catalog);
    const lines = String(logText || "").split(/\r?\n/);

    const result = {
      version: null,
      armed: false,
      noValidAssignments: false,
      runtimeDisabled: false,
      overview: null,
      startupApply: null,
      winners: [],
      shadowed: [],
      issues: [],
      runtimeWarnings: [],
      critical: [],
      lineCount: lines.length
    };

    for (const rawLine of lines) {
      const line = rawLine.trim();
      if (!line) continue;

      let m;
      if ((m = line.match(/OSF Identity v([0-9.]+)/))) {
        result.version = m[1];
        continue;
      }
      if (line.includes("[PackScanner] startup scan complete; overlay runtime armed")) {
        result.armed = true;
        continue;
      }
      if (line.includes("[PackScanner] startup scan found no active assignments; overlay runtime armed")) {
        result.noValidAssignments = true;
        result.armed = true;
        continue;
      }
      if (line.includes("[PackScanner] startup scan found no valid assignments")) {
        result.noValidAssignments = true;
        continue;
      }
      if ((m = line.match(/\[PackScanner\] preset selection overview:\s*(\d+)\s+winning,\s*(\d+)\s+unevaluated/))) {
        result.overview = { winning: Number(m[1]), shadowed: Number(m[2]) };
        continue;
      }
      if ((m = line.match(/\[PackScanner\] preset selection overview:\s*(\d+)\s+valid,\s*(\d+)\s+winning,\s*(\d+)\s+shadowed/))) {
        result.overview = {
          valid: Number(m[1]),
          winning: Number(m[2]),
          shadowed: Number(m[3])
        };
        continue;
      }
      if ((m = line.match(/\[OverlayRuntime\] startup apply complete:\s*ready=(\d+)\s+awaitingAVM=(\d+)\s+failed=(\d+)/))) {
        result.startupApply = {
          ready: Number(m[1]),
          awaitingAVM: Number(m[2]),
          failed: Number(m[3])
        };
        continue;
      }
      if ((m = line.match(/\[PackScanner\] preset winner:\s*base=0x([0-9A-Fa-f]+)\s+target\s+([^:]+):([0-9A-Fa-f]{1,8})\s+pack='(.+?)'\s+preset='(.+)'$/))) {
        const plugin = m[2];
        const hexId = m[3].toUpperCase().padStart(8, "0");
        result.winners.push({
          baseFormId: m[1].toUpperCase(),
          plugin,
          localFormId: hexId,
          npcName: lookupNpcName(byKey, plugin, hexId),
          pack: m[4],
          preset: m[5]
        });
        continue;
      }
      if ((m = line.match(/\[PackScanner\] preset loser:\s*base=0x([0-9A-Fa-f]+)\s+target\s+([^:]+):([0-9A-Fa-f]{1,8})\s+pack='(.+?)'\s+preset='(.+?)'\s+is shadowed by (?:alphabetically earlier )?pack='(.+?)'\s+preset='(.+)'(?: reason=(pin|priority|alphabetical))?$/))) {
        const plugin = m[2];
        const hexId = m[3].toUpperCase().padStart(8, "0");
        result.shadowed.push({
          baseFormId: m[1].toUpperCase(),
          plugin,
          localFormId: hexId,
          npcName: lookupNpcName(byKey, plugin, hexId),
          losingPack: m[4],
          losingPreset: m[5],
          winningPack: m[6],
          winningPreset: m[7],
          reason: m[8] || "unknown",
          hint: {
            pin: "An NPC pin wins. Change this character’s look in People or choose Automatic.",
            priority: "Pack priority wins. Move the preferred pack higher in Packs or choose this character’s look in People.",
            alphabetical: "Folder names broke the tie. Choose the preferred look in People or set the order in Packs."
          }[m[8]] || "Check the selected look in People and the priority order in Packs."
        });
        continue;
      }
      if ((m = line.match(/\[PackScanner\] preset rejected:\s*preset='(.+?)'\s+unresolved dependency field='([^']*)'\s+value='([^']*)'\s+code='([^']+)'\s+detail='(.*)'$/))) {
        const presetPath = m[1];
        const pathMatch = presetPath.replace(/\\/g, "/").match(/([^/]+\.(?:esm|esp|esl))\/([0-9A-Fa-f]{1,8})\.(?:json|npc|ref)(?:\s*->|$)/i);
        const npcName = pathMatch ? lookupNpcName(byKey, pathMatch[1], pathMatch[2]) : null;
        if (m[4] === "bone_slider_not_found") {
          // One line is logged per missing slider. Show one issue per preset.
          const same = result.issues.find(i => i.code === m[4] && i.preset === presetPath);
          if (same) {
            same.value += `, ${m[3]}`;
            continue;
          }
        }
        result.issues.push({
          kind: "rejected",
          preset: presetPath,
          npcName,
          field: m[2],
          value: m[3],
          code: m[4],
          detail: m[5],
          hint: hintForRejection(m[4], m[2], m[3])
        });
        continue;
      }
      if ((m = line.match(/\[PackScanner\] (discovery|studio discovery|preset) issue:\s*(.+?):(\d+):\s*([a-z0-9_]+)\s*\((.+?)\)?$/i))) {
        const presetPath = m[2];
        const pathMatch = presetPath.replace(/\\/g, "/").match(/([^/]+\.(?:esm|esp|esl))\/([0-9A-Fa-f]{1,8})\.(?:json|npc|ref)(?:\s*->|$)/i);
        const npcName = pathMatch ? lookupNpcName(byKey, pathMatch[1], pathMatch[2]) : null;
        result.issues.push({
          kind: m[1].toLowerCase(),
          preset: presetPath,
          npcName,
          field: "",
          value: "",
          code: m[4],
          detail: m[5],
          hint: hintForRejection(m[4], "", "")
        });
        continue;
      }
      if ((m = line.match(/\[PackScanner\] assignment skipped:\s*target\s+([^:]+):(\d+)\s+(.+)$/))) {
        const plugin = m[1];
        const decId = Number(m[2]);
        const hexId = Number.isFinite(decId) ? (decId >>> 0).toString(16).toUpperCase().padStart(8, "0") : m[2];
        const detail = m[3];
        const code = detail.includes("plugin not loaded") ? "plugin_not_loaded" : "target_unresolved";
        result.issues.push({
          kind: "skipped",
          preset: `${plugin}/${hexId}`,
          npcName: lookupNpcName(byKey, plugin, hexId),
          field: "target",
          value: plugin,
          code,
          detail,
          hint: code === "plugin_not_loaded"
            ? `Enable "${plugin}" in MO2/Vortex and restart Starfield.`
            : `Verify that ${plugin}:${hexId} is a valid TESNPC base record (not a placed reference or runtime ID).`
        });
        continue;
      }
      if ((line.includes("[OverlayRuntime]") || line.includes("[FaceTextureCompositor]") ||
           line.includes("[ManagerConfig]") || line.includes("[IdentityService]") ||
           line.includes("[NpcPreviewStage]") || line.includes("[SettingsBridge]")) &&
          (line.includes("[W]") || line.includes("[WARN]"))) {
        result.runtimeWarnings.push(line);
        continue;
      }
      if (line.includes("[CRITICAL]") || line.includes("[C]") || line.includes("[E]") ||
          line.includes("save protection unavailable") || line.includes("appearance runtime disabled")) {
        if (line.includes("appearance runtime disabled")) {
          result.runtimeDisabled = true;
        }
        result.critical.push(line);
      }
    }

    return result;
  }

  const api = { parseIdentityLog };

  if (typeof module !== "undefined" && module.exports) {
    module.exports = api;
  } else {
    root.OSFPackMaker = Object.assign(root.OSFPackMaker || {}, { logInspector: api });
  }
})(typeof globalThis !== "undefined" ? globalThis : this);
