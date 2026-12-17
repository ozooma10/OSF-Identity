/* OSF Identity Pack Maker — FOMOD 5.0 Installer XML Generator
 * Generates MO2 & Vortex compatible fomod/info.xml and fomod/ModuleConfig.xml
 * for multi-NPC appearance packs while preserving direct-extraction layout.
 */
(function (root) {
  "use strict";

  const validator = (typeof module !== "undefined" && module.exports)
    ? require("./validator.js")
    : root.OSFPackMaker.validator;

  const FOMOD_XSI_NS = "http://www.w3.org/2001/XMLSchema-instance";
  const FOMOD_SCHEMA_LOC = "http://qconsulting.ca/fo3/ModConfig5.0.xsd";

  const GROUP_ORDER = [
    { id: "constellation", label: "Constellation & Companions" },
    { id: "crew", label: "Elite Crew" },
    { id: "named", label: "Named NPCs" },
    { id: "modded", label: "Modded & Custom Targets" }
  ];

  function stripInvalidXmlChars(text) {
    // Strip characters illegal in XML 1.0 (preserving tab, LF, CR)
    return String(text == null ? "" : text).replace(/[\x00-\x08\x0B\x0C\x0E-\x1F\x7F]/g, "");
  }

  function escapeXml(text) {
    return stripInvalidXmlChars(text)
      .replace(/&/g, "&amp;")
      .replace(/</g, "&lt;")
      .replace(/>/g, "&gt;")
      .replace(/"/g, "&quot;")
      .replace(/'/g, "&apos;");
  }

  function classifyNpcFomodGroup(entry) {
    const t = entry && entry.target;
    if (!t) return "named";
    if (t.manual || t.group === "mod") return "modded";
    if (t.group === "companion" || t.group === "constellation") return "constellation";
    if (t.group === "crew") return "crew";
    if (t.group === "named") return "named";
    const tag = String(t.tag || "").toLowerCase();
    if (tag === "constellation") return "constellation";
    if (tag === "elite crew") return "crew";
    if (tag === "manual target" || tag === "loaded from pack") return "modded";
    return "named";
  }

  function formatMachineVersion(raw) {
    const trimmed = String(raw || "").trim().replace(/^v/i, "");
    const m = trimmed.match(/^(\d+)(?:\.(\d+))?(?:\.(\d+))?(?:\.(\d+))?$/);
    if (!m) return null;
    return [m[1], m[2] || "0", m[3] || "0", m[4] || "0"].join(".");
  }

  function buildNpcPluginDescription(packName, entry, fid, ext) {
    const t = entry.target;
    const meta = entry.meta || {};
    const ins = entry.inspection || null;
    const lines = [];

    const npcTitle = t.name ? `${t.name} (${t.plugin}:${fid})` : `${t.plugin}:${fid}`;
    lines.push(`Target NPC: ${npcTitle}`);

    const details = [];
    if (meta.sexLabel) details.push(meta.sexLabel);
    if (meta.formatLabel) details.push(meta.formatLabel);
    if (ins && ins.summary) {
      if (ins.summary.hairColor) details.push(`Hair: ${ins.summary.hairColor}`);
      if (ins.summary.eyeColor) details.push(`Eyes: ${ins.summary.eyeColor}`);
      details.push(`Skin tone ${ins.summary.skinTone}`);
    }
    if (typeof meta.tintLayerCount === "number") {
      details.push(`${meta.tintLayerCount} face layer${meta.tintLayerCount === 1 ? "" : "s"}`);
    }
    if (details.length > 0) {
      lines.push(`Preset: ${details.join(" · ")}`);
    }

    const reqs = [];
    const refPath = String(entry.referencePath || (meta && meta.referencePath) || "").trim();
    if (refPath) {
      reqs.push(`CharGenMenu preset file: SFSE\\Plugins\\Chargen\\Presets\\${refPath.replace(/\//g, "\\")}`);
    }
    if (validator.foldAscii(t.plugin) !== "starfield.esm") {
      reqs.push(`Target NPC plugin: ${t.plugin}`);
    }
    if (meta.thirdPartyDeps && meta.thirdPartyDeps.length > 0) {
      reqs.push(`Hair/headpart mod plugin(s): ${meta.thirdPartyDeps.join(", ")}`);
    }
    if (meta.textureDlcPlugins && meta.textureDlcPlugins.length > 0) {
      reqs.push(`Face texture DLC: ${meta.textureDlcPlugins.join(", ")}`);
    }
    if (meta.customTextures && meta.customTextures.length > 0) {
      reqs.push(`Custom face texture(s): ${meta.customTextures.join(", ")}`);
    }
    if (meta.extraFaceSliders && meta.extraFaceSliders.length > 0) {
      reqs.push(`Face slider mod required (extra slider IDs: ${meta.extraFaceSliders.join(", ")})`);
    }

    if (reqs.length > 0) {
      lines.push("", "Requirements for this NPC:");
      for (const r of reqs) lines.push(`- ${r}`);
    } else if (meta.format === "json") {
      lines.push("", "Assets: Vanilla Starfield assets only (no extra hair/texture mods required).");
    }

    if (meta.hasBodyMorphs === false) {
      lines.push("Note: Omits body morph regions (target body region sliders will reset to neutral).");
    }

    lines.push("", `Installs: SFSE\\Plugins\\OSF\\Identity\\Packs\\${packName}\\${t.plugin}\\${fid}.${ext}`);
    return lines.join("\n");
  }

  function buildFomodInfoXml(packName, entries, authorMeta) {
    const info = authorMeta || {};
    const count = (entries || []).length;
    const author = String(info.author || "").trim();
    const version = String(info.version || "").trim();
    const summary = String(info.summary || "").trim();
    const description = summary
      ? `${summary} OSF Identity appearance pack (${count} NPC${count === 1 ? "" : "s"}) — choose which NPCs to install.`
      : `OSF Identity appearance pack (${count} NPC${count === 1 ? "" : "s"}) packaged with OSF Identity Pack Maker. Choose which NPCs to install.`;

    const lines = [
      '<?xml version="1.0" encoding="utf-8"?>',
      "<fomod>",
      `  <Name>${escapeXml(packName)}</Name>`
    ];
    if (author) {
      lines.push(`  <Author>${escapeXml(author)}</Author>`);
    }
    if (version) {
      const mv = formatMachineVersion(version);
      if (mv) {
        lines.push(`  <Version MachineVersion="${escapeXml(mv)}">${escapeXml(version)}</Version>`);
      } else {
        lines.push(`  <Version>${escapeXml(version)}</Version>`);
      }
    }
    lines.push(
      `  <Description>${escapeXml(description)}</Description>`,
      "  <Groups>",
      "    <element>NPC</element>",
      "    <element>Models and Textures</element>",
      "  </Groups>",
      "</fomod>",
      ""
    );
    return lines.join("\n");
  }

  function buildFomodModuleConfigXml(packName, entries, _authorMeta) {
    const items = (entries || []).map(entry => {
      const parsedId = validator.parseLocalFormId(entry.target.localFormId);
      const fid = validator.formatLocalFormId(parsedId !== null ? parsedId : 0);
      const refPath = String(entry.referencePath || (entry.meta && entry.meta.referencePath) || "").trim();
      const ext = refPath ? "ref" : entry.meta.format;
      const baseLabel = entry.target.name ? String(entry.target.name).trim() : `${entry.target.plugin}:${fid}`;
      return {
        entry,
        fid,
        ext,
        baseLabel,
        groupId: classifyNpcFomodGroup(entry),
        winRelPath: `SFSE\\Plugins\\OSF\\Identity\\Packs\\${packName}\\${entry.target.plugin}\\${fid}.${ext}`
      };
    });

    // Disambiguate any duplicate plugin display names across the installer
    const nameCounts = new Map();
    for (const item of items) {
      const key = item.baseLabel.toLowerCase();
      nameCounts.set(key, (nameCounts.get(key) || 0) + 1);
    }
    for (const item of items) {
      if ((nameCounts.get(item.baseLabel.toLowerCase()) || 0) > 1) {
        item.pluginName = `${item.baseLabel} (${item.entry.target.plugin}:${item.fid})`;
      } else {
        item.pluginName = item.baseLabel;
      }
    }

    const buckets = new Map();
    for (const g of GROUP_ORDER) buckets.set(g.id, []);
    for (const item of items) {
      if (!buckets.has(item.groupId)) buckets.set(item.groupId, []);
      buckets.get(item.groupId).push(item);
    }

    const activeGroups = GROUP_ORDER
      .map(g => ({ id: g.id, label: g.label, items: buckets.get(g.id) || [] }))
      .filter(g => g.items.length > 0);

    const groupType = activeGroups.length === 1 ? "SelectAtLeastOne" : "SelectAny";
    const readmeWinPath = `SFSE\\Plugins\\OSF\\Identity\\Packs\\${packName}\\README.txt`;

    const lines = [
      '<?xml version="1.0" encoding="utf-8"?>',
      `<config xmlns:xsi="${FOMOD_XSI_NS}" xsi:noNamespaceSchemaLocation="${FOMOD_SCHEMA_LOC}">`,
      `  <moduleName>${escapeXml(packName)}</moduleName>`,
      "  <requiredInstallFiles>",
      `    <file source="${escapeXml(readmeWinPath)}" destination="${escapeXml(readmeWinPath)}" priority="0" />`,
      "  </requiredInstallFiles>",
      '  <installSteps order="Explicit">',
      '    <installStep name="Select NPCs">',
      '      <optionalFileGroups order="Explicit">'
    ];

    for (const group of activeGroups) {
      const groupTitle = activeGroups.length === 1 ? "Included NPCs" : group.label;
      lines.push(
        `        <group name="${escapeXml(groupTitle)}" type="${groupType}">`,
        '          <plugins order="Explicit">'
      );
      for (const item of group.items) {
        const desc = buildNpcPluginDescription(packName, item.entry, item.fid, item.ext);
        lines.push(
          `            <plugin name="${escapeXml(item.pluginName)}">`,
          `              <description>${escapeXml(desc)}</description>`,
          "              <files>",
          `                <file source="${escapeXml(item.winRelPath)}" destination="${escapeXml(item.winRelPath)}" priority="0" />`,
          "              </files>",
          "              <typeDescriptor>",
          '                <type name="Recommended" />',
          "              </typeDescriptor>",
          "            </plugin>"
        );
      }
      lines.push(
        "          </plugins>",
        "        </group>"
      );
    }

    lines.push(
      "      </optionalFileGroups>",
      "    </installStep>",
      "  </installSteps>",
      "</config>",
      ""
    );
    return lines.join("\n");
  }

  function buildFomodFiles(packName, entries, authorMeta) {
    return [
      {
        name: "fomod/info.xml",
        data: buildFomodInfoXml(packName, entries, authorMeta)
      },
      {
        name: "fomod/ModuleConfig.xml",
        data: buildFomodModuleConfigXml(packName, entries, authorMeta)
      }
    ];
  }

  const api = {
    FOMOD_XSI_NS,
    FOMOD_SCHEMA_LOC,
    escapeXml,
    classifyNpcFomodGroup,
    buildFomodInfoXml,
    buildFomodModuleConfigXml,
    buildFomodFiles
  };

  if (typeof module !== "undefined" && module.exports) {
    module.exports = api;
  } else {
    root.OSFPackMaker = Object.assign(root.OSFPackMaker || {}, { fomod: api });
  }
})(typeof globalThis !== "undefined" ? globalThis : this);
