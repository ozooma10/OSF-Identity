"""Build two disposable compact masters from the user's Steam 1.16.244 game data."""
import argparse
import json
import struct
import zlib
from pathlib import Path

if __package__:
    from .compare import digest, validate_appearance
else:
    from compare import digest, validate_appearance


def records(master, required):
    """Read only the top-level human race, Lin and the preset's head parts."""
    found = {}
    with master.open("rb") as src:
        header = src.read(24)
        if header[:4] != b"TES4":
            raise ValueError("Invalid Starfield.esm")
        src.seek(int.from_bytes(header[4:8], "little"), 1)
        while len(found) < len(required) and (group := src.read(24)):
            size = int.from_bytes(group[4:8], "little")
            if group[:4] != b"GRUP" or size < 24:
                raise ValueError("Invalid top-level group")
            end = src.tell() + size - 24
            if group[8:12] in (b"NPC_", b"RACE", b"HDPT"):
                while src.tell() < end:
                    kind, length, flags, form = struct.unpack("<4sIII8x", src.read(24))
                    if kind == b"GRUP" or src.tell() + length > end:
                        raise ValueError("Unexpected record layout")
                    if required.get(form) != kind:
                        src.seek(length, 1)
                        continue
                    data = src.read(length)
                    if flags & 0x40000:
                        data = zlib.decompress(data[4:])
                    found[form] = data
            src.seek(end)
    if found.keys() != required.keys():
        raise ValueError("Missing compatibility fixture records")
    return found


def field(name, data):
    return struct.pack("<4sH", name, len(data)) + data


def record(kind, form, data, flags=0):
    return struct.pack("<4sIIIIHH", kind, len(data), flags, form, 0, 582, 0) + data


def copy_record(raw, kind, local, name, race=None, extra_parts=None):
    # Replace localized names, omit scripts, and leave the copied head parts
    # unrestricted so the new race can use them without editing any vanilla form.
    data = bytearray()
    pos = 0
    inherited = skipping_subgraphs = False
    while pos < len(raw):
        key, size = struct.unpack_from("<4sH", raw, pos)
        pos += 6
        value = raw[pos:pos + size]
        pos += size
        if key == b"XXXX" or len(value) != size:
            raise ValueError("Unsupported source field")
        if key in (b"VMAD", b"DESC") or (kind == b"HDPT" and key == b"RNAM"):
            continue
        if key in (b"EDID", b"FULL"):
            value = name.encode("ascii") + b"\0"
        if kind == b"NPC_" and key == b"RNAM" and race:
            value = struct.pack("<I", 0x01000000 | race)
        if kind == b"RACE" and key == b"SAKD" and not inherited:
            # A distinct race needs the human skin and animation bindings.
            # Use the parent graph instead of duplicating its subgraphs.
            data += field(b"RNAM", struct.pack("<I", 0x347D))
            data += field(b"SRAC", struct.pack("<I", 0x347D))
            inherited = skipping_subgraphs = True
        if skipping_subgraphs:
            if key != b"PTOP":
                continue
            skipping_subgraphs = False
        if kind == b"HDPT" and key == b"HNAM":
            # ChangeHeadPart recursively adds the linked extras. Point each
            # copy at its own plugin's versions, including brows and lashes.
            original, = struct.unpack("<I", value)
            value = struct.pack("<I", 0x01000000 | extra_parts[original])
        data += field(key, value)
    if kind == b"RACE" and (not inherited or skipping_subgraphs):
        raise ValueError("Missing human race subgraph collection")
    return record(kind, 0x01000000 | local, data)


def write_master(path, flags, groups, next_id):
    count = sum(1 + len(items) for _, items in groups)
    header = (field(b"HEDR", struct.pack("<fII", 0.96, count, 0x01000000 | next_id))
              + field(b"MAST", b"Starfield.esm\0") + field(b"BNAM", b"Main\0") + field(b"INCC", bytes(4)))
    with path.open("xb") as out:
        out.write(record(b"TES4", 0, header, flags))
        for kind, items in groups:
            content = b"".join(items)
            out.write(struct.pack("<4sI4s12x", b"GRUP", 24 + len(content), kind))
            out.write(content)


def generate(master, folder, preset):
    parts = [int(s.split("|")[1], 16) for s in preset["HeadParts"]]
    if preset["Race"] != "Starfield.esm|347D" or not all(s.startswith("Starfield.esm|") for s in preset["HeadParts"]):
        raise ValueError("Expected vanilla female test preset")
    source = records(master, {0x347D: b"RACE", 0x5638: b"NPC_", **dict.fromkeys(parts, b"HDPT")})
    medium, small = "IdentityMedium.esm", "IdentitySmall.esm"
    npc = copy_record(source[0x5638], b"NPC_", 0x1280, "IdentityMediumNPC")
    write_master(folder / medium, 0x401, [(b"NPC_", [npc])], 0x1281)
    race = copy_record(source[0x347D], b"RACE", 0x800, "IdentityFixtureRace")
    links = {part: 0x810 + i for i, part in enumerate(parts)}
    head = [copy_record(source[part], b"HDPT", links[part], f"IdentityPart{i}", extra_parts=links)
            for i, part in enumerate(parts)]
    npc = copy_record(source[0x5638], b"NPC_", 0x801, "IdentitySmallNPC", 0x800)
    write_master(folder / small, 0x101, [(b"HDPT", head), (b"RACE", [race]), (b"NPC_", [npc])], 0x810 + len(head))
    # The cloned race has the named groups but not HumanRace's numeric
    # slider registry. Keep named morphs and omit those race-specific IDs.
    custom = dict(preset, Dependencies=[small], Race=small + "|800", AdditionalSliders={},
                  HeadParts=[f"{small}|{0x810+i:X}" for i in range(len(parts))])
    for plugin, local, doc in [(medium, "1280", preset), (small, "801", custom)]:
        root = folder / "packs" / "compatibility" / plugin
        root.mkdir(parents=True)
        (root / f"{local}.json").write_text(json.dumps(doc, allow_nan=False), encoding="utf-8")


def score(folder):
    def read(path):
        return json.loads((folder / path).read_text(encoding="utf-8-sig"))

    baseline, active = (read(f"appearances/{phase}.json") for phase in ("baseline", "active"))
    if (baseline["phase"] != "baseline" or active["phase"] != "active" or
            baseline["run"] != active["run"] or baseline["session"] == active["session"] or
            baseline["processStart"] == active["processStart"] or
            not all(digest(active[k]) for k in ("fixture", "observer", "identity")) or
            baseline["identity"] or active["identity"] != read("release.json")["dll"] or
            any(baseline[k] != active[k] for k in ("fixture", "observer"))):
        raise ValueError("Unmatched sessions or release")
    before, after = baseline["snapshot"], active["snapshot"]
    initial = read("appearances/active-initial.json")
    if not before["cell"] == after["cell"] == initial["cell"] or not after["cell"]:
        raise ValueError("Unexpected cell transition")
    checks = {}
    for key, tier, mask, local, path in (
            ("medium", 0xFD, 0xFFFF, 0x1280, "compatibility/IdentityMedium.esm/1280.json"),
            ("small", 0xFE, 0xFFF, 0x801, "compatibility/IdentitySmall.esm/801.json"),
            ("lin", 0, 0xFFFFFF, 0x5638, "02-vanilla-json/Starfield.esm/00005638.json")):
        preset = read("packs/" + path)
        row = after["actors"][key]
        base = row["base"]
        race = (base & ~mask) | 0x800 if key == "small" else 0x347D
        checks[key + " target and race"] = all(
            s["actors"][key]["base"] == base and base >> 24 == tier and base & mask == local
            and s["races"][key] == race for s in (before, initial, after))
        old = before["actors"][key]["appearance"]
        face = row["appearance"]
        validate_appearance(old, f"{key} baseline")
        validate_appearance(face, f"{key} active")
        expected = sorted((base & ~mask if key == "small" else 0) | int(ref.split("|")[1], 16)
                          for ref in preset["HeadParts"])
        checks[key + " exact head parts"] = (sorted(face["headParts"]) == expected
                                            and sorted(old["headParts"]) != expected)
        checks[key + " neutral body regions"] = (any(old["body"]) and not any(face["body"]))
        checks[key + " applied appearance"] = (
            face["generatedFace"] and face["eyes"] == preset["EyeColor"] and
            face["hairColor"] == preset["HairColor"] and
            sorted(l["texture"].lower().replace(chr(92), "/") for l in face["layers"]) ==
            sorted(l["Texture"].lower().replace(chr(92), "/") for l in preset["HeadPartData"]))
        if key != "lin":
            checks[key + " loaded actor"] = (
                initial["actors"][key]["ref"] == 0 and
                all(s["actors"][key]["loaded"] is True and
                    0xFF000000 < s["actors"][key]["ref"] <= 0xFFFFFFFF and
                    s["actors"]["medium"]["ref"] != s["actors"]["small"]["ref"] for s in (before, after)))
            checks[key + " texture published after spawn"] = (
                initial["actors"][key]["appearance"]["generatedFace"] is False
                and bool(face["layers"]) and face["hairSource"].lower() == preset["HeadParts"][0].lower())
    return checks


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--score", action="store_true")
    parser.add_argument("master", type=Path, nargs="?")
    parser.add_argument("folder", type=Path)
    args = parser.parse_args()
    if args.score:
        try:
            checks = score(args.folder)
        except (KeyError, IndexError, TypeError, ValueError, OSError) as error:
            parser.error(f"Invalid compatibility evidence: {error}")
        print(json.dumps(checks, indent=2))
        raise SystemExit(0 if checks and all(checks.values()) else 1)
    if not args.master:
        parser.error("Expected Starfield.esm")
    target = args.folder / "packs/02-vanilla-json/Starfield.esm/000143A0.json"
    generate(args.master, args.folder, json.loads(target.read_text(encoding="utf-8-sig")))
