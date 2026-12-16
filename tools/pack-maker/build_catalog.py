"""Extract a compact, verified catalog of named unique HumanRace NPCs from local official Starfield ESMs.

This script is a developer build tool; it reads local Steam Starfield 1.16.244 Data files
and outputs purely factual lookup metadata (display name, owning plugin, plugin-local FormID,
sex, group, faction/location tag, EditorID) into tools/pack-maker/catalog.json.
"""

from __future__ import annotations

import argparse
import json
import re
import struct
import zlib
from collections import Counter
from pathlib import Path

HUMAN_RACE_FORM_ID = 0x0000347D

OFFICIAL_PLUGINS = [
    ("Starfield.esm", "Starfield", "Starfield - Localization.ba2", "strings/starfield_en.strings"),
    ("ShatteredSpace.esm", "Shattered Space", "ShatteredSpace - Main02.ba2", "strings/shatteredspace_en.strings"),
    ("SFBGS003.esm", "Trackers Alliance", "SFBGS003 - Main.ba2", "strings/sfbgs003_en.strings"),
    ("SFBGS00D.esm", "Starfield Update (SFBGS00D)", "SFBGS00D - Main.ba2", "strings/sfbgs00d_en.strings"),
    ("SFBGS050.esm", "Terran Armada", "SFBGS050 - Main.ba2", "strings/sfbgs050_en.strings"),
]

COMPANION_ORDER = {
    "00005983": 0,  # Sarah Morgan
    "000059A7": 1,  # Andreja
    "00005999": 2,  # Sam Coe
    "00005787": 3,  # Barrett
}

CONSTELLATION_IDS = {
    "0000598C",  # Noel
    "00005996",  # Walter Stroud
    "000059AA",  # Vladimir Sall
    "0000599F",  # Matteo Khatri
}

EXCLUDED_EDID_SUBSTRINGS = (
    "AUDIOONLY",
    "NOAPPEARANCEDATA",
    "VOICEONLY",
    "TEMPLATE",
    "PHOTOMODE",
    "EYETEST",
    "MQ302B_",
    "CORPSE",
    "RECENTDEAD",
    "DEADMAN",
    "DEADBODY",
    "DEAD_",
    "_DEAD",
    "DUMMY",
    "DEBUG",
    "TESTNPC",
    "PREVIEW",
    "CROWD",
    "GENERIC",
)

GENERIC_DISPLAY_NAMES = {
    "aegis agent",
    "akila city security",
    "announcer",
    "bartender",
    "bounty hunter",
    "businessman",
    "businesswoman",
    "captain",
    "citizen",
    "colonist",
    "commander",
    "construction worker",
    "crew",
    "crew member",
    "customer",
    "doctor",
    "ecliptic",
    "ecliptic mercenary",
    "employee",
    "engineer",
    "executor",
    "farmhand",
    "farmer",
    "first officer",
    "fleet captain",
    "fleet rook",
    "freestar collective observer",
    "freestar ranger",
    "freestar security",
    "functionary",
    "guard",
    "homesteader",
    "hunter",
    "intern",
    "janitor",
    "list settler",
    "marine",
    "mechanic",
    "mercenary",
    "miner",
    "museum patron",
    "nurse",
    "officer",
    "passenger",
    "patron",
    "pilot",
    "pirate",
    "protester",
    "ranger",
    "recruit",
    "researcher",
    "resident",
    "salesperson",
    "scientist",
    "security",
    "security guard",
    "security officer",
    "settler",
    "shaw gang",
    "ship services technician",
    "smuggler",
    "soldier",
    "spacer",
    "specialist",
    "striker",
    "survivor",
    "sysdef officer",
    "technician",
    "terran janitor",
    "tourist",
    "tracker",
    "trackers alliance agent",
    "trader",
    "uc marine",
    "uc security",
    "united colonies engineer",
    "united colonies marine",
    "united colonies researcher",
    "united colonies xenobiologist",
    "vanguard applicant",
    "vanguard captain",
    "vanguard pilot",
    "vendor",
    "visitor",
    "voice",
    "worker",
    "you?",
    "zealot",
}


def read_ba2_member(ba2_path: Path, target_member: str) -> bytes:
    target = target_member.replace("\\", "/").lower()
    with ba2_path.open("rb") as f:
        header = f.read(24)
        magic, ver, _typ, count, name_off = struct.unpack("<4sI4sIQ", header)
        if magic != b"BTDX":
            raise ValueError(f"Unsupported BA2 magic in {ba2_path}")
        if ver >= 2:
            f.read(8)
        entries = [struct.unpack("<I4sIIQIII", f.read(36)) for _ in range(count)]
        f.seek(name_off)
        for i in range(count):
            nlen = struct.unpack("<H", f.read(2))[0]
            name = f.read(nlen).decode("utf-8", "replace").replace("\\", "/").lower()
            if name == target:
                _, _, _, _, off, packed, unpacked, _ = entries[i]
                f.seek(off)
                raw = f.read(packed if packed else unpacked)
                return zlib.decompress(raw) if packed else raw
    raise FileNotFoundError(f"{target_member} not found in {ba2_path}")


def read_ba2_strings(ba2_path: Path, target_member: str) -> dict[int, str]:
    raw = read_ba2_member(ba2_path, target_member)
    scount, _dsize = struct.unpack_from("<II", raw, 0)
    base = 8 + scount * 8
    table: dict[int, str] = {}
    for j in range(scount):
        sid, soff = struct.unpack_from("<II", raw, 8 + j * 8)
        end = raw.index(b"\0", base + soff)
        table[sid] = raw[base + soff : end].decode("utf-8", "replace")
    return table


def read_vanilla_face_sliders(data_dir: Path) -> dict[str, list[int]]:
    """HumanRace face slider IDs by sex. Identity rejects a preset that uses any other ID
    unless a mod replaces these files and adds it."""
    root = "meshes/actors/human/characterassets"
    members = {
        "F": f"{root}/female/humanracefacialboneregionsfemale.txt",
        "M": f"{root}/humanracefacialboneregionsmale.txt",
    }
    sliders: dict[str, list[int]] = {}
    for sex, member in members.items():
        doc = json.loads(read_ba2_member(data_dir / "Starfield - Animations.ba2", member).decode("utf-8-sig"))
        sliders[sex] = sorted({s["ID"] for region in doc["Regions"] for s in region["SlidersA"]})
        if not sliders[sex]:
            raise ValueError(f"No face sliders found in {member}")
    return sliders


def infer_tag(plugin: str, edid: str, group: str) -> str:
    if group in ("companion", "constellation"):
        return "Constellation"
    if plugin == "ShatteredSpace.esm":
        return "Shattered Space"
    if plugin == "SFBGS003.esm":
        return "Trackers Alliance"
    if plugin == "SFBGS050.esm":
        return "Terran Armada"
    if plugin == "SFBGS00D.esm":
        return "Starfield Update"

    up = edid.upper()
    if group == "crew":
        return "Elite Crew"
    if up.startswith("CF_") or up.startswith("CF0"):
        return "Crimson Fleet / SysDef"
    if "NEON_RT_" in up or up.startswith("RI_") or up.startswith("RI0") or "RYUJIN" in up:
        return "Ryujin / Neon"
    if "NEON" in up:
        return "Neon"
    if "UC_NA_" in up or "CITY_NA_" in up or up.startswith("NA_"):
        return "New Atlantis"
    if "UC_CY_" in up or "CITY_CY_" in up or "CYDONIA" in up:
        return "Cydonia"
    if "UC_GG_" in up or "GAGARIN" in up:
        return "Gagarin"
    if "UC_NH_" in up or "NEWHOMESTEAD" in up or "TITAN" in up:
        return "New Homestead"
    if "FC_AC_" in up or "CITY_AC_" in up or "AKILA" in up or "FC_RANGER" in up:
        return "Akila City / Freestar"
    if "FC_HT_" in up or "HOPETOWN" in up:
        return "Hopetown"
    if "FC_CLINIC" in up:
        return "The Clinic"
    if "PARADISO" in up or up.startswith("PD_"):
        return "Paradiso"
    if "REDMILE" in up or "RM_" in up:
        return "Red Mile"
    if "CRUCIBLE" in up or "SCS_" in up:
        return "Crucible"
    if "ECS_" in up or "CONSTANT" in up:
        return "ECS Constant"
    if up.startswith("MQ"):
        return "Main Quest"
    if up.startswith("UC"):
        return "United Colonies"
    if up.startswith("FC"):
        return "Freestar Collective"
    if up.startswith("COM_"):
        return "Companion Quest"
    return "Settled Systems"


def classify_group(plugin: str, local_id: str, edid: str) -> str:
    if plugin == "Starfield.esm":
        if local_id in COMPANION_ORDER:
            return "companion"
        if local_id in CONSTELLATION_IDS:
            return "constellation"
    up = edid.upper()
    if up.startswith("CREW_ELITE_") or "CREW_ELITE_" in up:
        return "crew"
    return "named"


def is_excluded_npc(edid: str, display_name: str, local_id: int) -> bool:
    if local_id == 0x7 or edid == "Player":
        return True
    name = display_name.strip()
    if not name or len(name) < 2:
        return True
    if name.startswith("[") or name.startswith("<") or re.fullmatch(r"[0-9_.\- ]+", name):
        return True
    up = edid.upper()
    if any(token in up for token in EXCLUDED_EDID_SUBSTRINGS):
        return True
    if name.lower() in GENERIC_DISPLAY_NAMES:
        return True
    return False


def scan_official_plugin(
    esm_path: Path, plugin_name: str, strings_table: dict[int, str]
) -> list[dict[str, str]]:
    records: list[dict[str, str]] = []
    with esm_path.open("rb") as f:
        hdr = f.read(24)
        if hdr[:4] != b"TES4":
            raise ValueError(f"Not a valid Bethesda plugin: {esm_path}")
        hsize, hflags = struct.unpack("<II", hdr[4:12])
        localized = bool(hflags & 0x80)
        tier = "small" if (hflags & 0x100) else ("medium" if (hflags & 0x400) else "full")
        hraw = f.read(hsize)

        masters: list[str] = []
        pos = 0
        while pos + 6 <= len(hraw):
            k, l = struct.unpack_from("<4sH", hraw, pos)
            pos += 6
            val = hraw[pos : pos + l]
            pos += l
            if k == b"MAST":
                masters.append(val.rstrip(b"\0").decode("utf-8", "replace"))

        mask = 0xFFF if tier == "small" else (0xFFFF if tier == "medium" else 0xFFFFFF)

        while group_hdr := f.read(24):
            gsize = int.from_bytes(group_hdr[4:8], "little")
            end = f.tell() + gsize - 24
            if group_hdr[:4] != b"GRUP" or gsize < 24:
                raise ValueError(f"Unexpected top-level group in {esm_path}")
            if group_hdr[8:12] == b"NPC_":
                while f.tell() < end:
                    kind, length, rflags, form_id = struct.unpack("<4sIII8x", f.read(24))
                    raw = f.read(length)
                    if kind != b"NPC_":
                        continue
                    mod_idx = (form_id >> 24) & 0xFF
                    if mod_idx < len(masters):
                        # Override of a master plugin record; owned by the master, not this plugin.
                        continue
                    if rflags & 0x40000:
                        raw = zlib.decompress(raw[4:])

                    p2 = 0
                    edid = ""
                    full = ""
                    acbs = None
                    rnam = None
                    while p2 + 6 <= len(raw):
                        k, l = struct.unpack_from("<4sH", raw, p2)
                        p2 += 6
                        if k == b"XXXX":
                            real_len = struct.unpack_from("<I", raw, p2)[0]
                            p2 += l
                            k, _ = struct.unpack_from("<4sH", raw, p2)
                            p2 += 6
                            val = raw[p2 : p2 + real_len]
                            p2 += real_len
                        else:
                            val = raw[p2 : p2 + l]
                            p2 += l

                        if k == b"EDID":
                            edid = val.rstrip(b"\0").decode("utf-8", "replace")
                        elif k == b"FULL":
                            if localized and len(val) == 4:
                                sid = struct.unpack("<I", val)[0]
                                full = strings_table.get(sid, "")
                            else:
                                full = val.rstrip(b"\0").decode("utf-8", "replace")
                        elif k == b"ACBS":
                            acbs = val
                        elif k == b"RNAM" and len(val) == 4:
                            rnam = struct.unpack("<I", val)[0]

                    if not acbs or len(acbs) < 4:
                        continue
                    actor_flags = struct.unpack_from("<I", acbs, 0)[0]
                    is_unique = bool(actor_flags & 0x20)
                    is_female = bool(actor_flags & 0x01)
                    if not is_unique:
                        continue
                    # RNAM in official plugins referencing Starfield.esm HumanRace has local ID 0x347D and master index 0.
                    if rnam != HUMAN_RACE_FORM_ID:
                        continue

                    local_id = form_id & mask
                    if is_excluded_npc(edid, full, local_id):
                        continue

                    local_hex = f"{local_id:08X}"
                    group = classify_group(plugin_name, local_hex, edid)
                    records.append(
                        {
                            "n": full.strip(),
                            "p": plugin_name,
                            "id": local_hex,
                            "s": "F" if is_female else "M",
                            "g": group,
                            "tag": infer_tag(plugin_name, edid, group),
                            "e": edid,
                        }
                    )
            f.seek(end)
    return records


def fnv1a_32_hex(text: str) -> str:
    h = 0x811C9DC5
    for b in text.encode("utf-8"):
        h ^= b
        h = (h * 0x01000193) & 0xFFFFFFFF
    return f"{h:08x}"


def scan_ba2_face_textures(ba2_path: Path) -> set[str]:
    hashes: set[str] = set()
    with ba2_path.open("rb") as f:
        header = f.read(24)
        magic, _ver, _typ, count, name_off = struct.unpack("<4sI4sIQ", header)
        if magic != b"BTDX":
            return hashes
        f.seek(name_off)
        for _ in range(count):
            nlen = struct.unpack("<H", f.read(2))[0]
            name = f.read(nlen).decode("utf-8", "replace").replace("\\", "/").lower()
            if name.endswith(".dds") and ("postblend" in name or "faces/chargen" in name):
                hashes.add(fnv1a_32_hex(name))
    return hashes


def scan_official_face_texture_hashes(data_dir: Path) -> tuple[list[str], dict[str, list[str]]]:
    vanilla: set[str] = set()
    for ba2 in sorted(data_dir.glob("Starfield - Textures*.ba2")):
        vanilla.update(scan_ba2_face_textures(ba2))

    dlc: dict[str, list[str]] = {}
    for plugin_name, glob_pat in [
        ("ShatteredSpace.esm", "ShatteredSpace - Textures*.ba2"),
        ("SFBGS003.esm", "SFBGS003 - Textures*.ba2"),
        ("SFBGS00D.esm", "SFBGS00D - Textures*.ba2"),
        ("SFBGS050.esm", "SFBGS050 - Textures*.ba2"),
    ]:
        found: set[str] = set()
        for ba2 in sorted(data_dir.glob(glob_pat)):
            found.update(scan_ba2_face_textures(ba2))
        extra = sorted(found - vanilla)
        if extra:
            dlc[plugin_name] = extra

    return sorted(vanilla), dlc


def build_catalog(data_dir: Path) -> dict:
    all_npcs: list[dict[str, str]] = []
    plugins_meta: list[dict[str, str]] = []

    for plugin_name, label, ba2_name, strings_member in OFFICIAL_PLUGINS:
        esm_path = data_dir / plugin_name
        ba2_path = data_dir / ba2_name
        if not esm_path.exists() or not ba2_path.exists():
            raise FileNotFoundError(f"Missing required official data file: {esm_path} or {ba2_path}")
        strings_table = read_ba2_strings(ba2_path, strings_member)
        entries = scan_official_plugin(esm_path, plugin_name, strings_table)
        all_npcs.extend(entries)
        plugins_meta.append({"id": plugin_name, "label": label, "count": len(entries)})

    # Filter out any remaining unnamed generic titles that occur 4+ times with identical display names
    # (unless they are companions/constellation/crew).
    name_counts = Counter(item["n"].lower() for item in all_npcs)
    filtered: list[dict[str, str]] = []
    for item in all_npcs:
        if item["g"] == "named" and name_counts[item["n"].lower()] >= 4:
            continue
        filtered.append(item)

    group_rank = {"companion": 0, "constellation": 1, "crew": 2, "named": 3}

    def sort_key(item: dict[str, str]):
        gr = group_rank[item["g"]]
        if gr == 0:
            return (0, COMPANION_ORDER.get(item["id"], 99), item["n"].lower(), item["p"].lower(), item["id"])
        return (gr, 0, item["n"].lower(), item["p"].lower(), item["id"])

    filtered.sort(key=sort_key)

    # Recompute exact per-plugin counts after filtering
    plugin_counts = Counter(item["p"] for item in filtered)
    for meta in plugins_meta:
        meta["count"] = plugin_counts[meta["id"]]

    vanilla_tex_hashes, dlc_tex_hashes = scan_official_face_texture_hashes(data_dir)

    return {
        "schemaVersion": 3,
        "gameVersion": "1.16.244.0",
        "humanRace": "Starfield.esm|347D",
        "plugins": plugins_meta,
        "vanillaFaceTexHashes": vanilla_tex_hashes,
        "dlcFaceTexHashes": dlc_tex_hashes,
        "vanillaFaceSliders": read_vanilla_face_sliders(data_dir),
        "npcs": filtered,
    }


def main() -> None:
    parser = argparse.ArgumentParser(description="Build verified official Starfield NPC catalog for Pack Maker.")
    parser.add_argument(
        "--data-dir",
        type=Path,
        default=Path(r"C:\Program Files (x86)\Steam\steamapps\common\Starfield\Data"),
        help="Path to Starfield Data directory",
    )
    parser.add_argument(
        "--out",
        type=Path,
        default=Path(__file__).resolve().parent / "catalog.json",
        help="Output catalog JSON path",
    )
    args = parser.parse_args()

    catalog = build_catalog(args.data_dir)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps(catalog, ensure_ascii=False, separators=(",", ":")) + "\n", encoding="utf-8", newline="\n")

    counts_by_group = Counter(n["g"] for n in catalog["npcs"])
    print(f"Wrote {len(catalog['npcs'])} NPCs to {args.out} ({args.out.stat().st_size:,} bytes)")
    print("By group:", dict(counts_by_group))
    print("By plugin:", {p["id"]: p["count"] for p in catalog["plugins"]})


if __name__ == "__main__":
    main()
