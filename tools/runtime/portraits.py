"""Replay the paired portrait captures against the staged presets."""
import json
import math
from pathlib import Path
import sys

if __package__:
    from .compare import digest, require, validate_appearance
else:
    from compare import digest, require, validate_appearance


def compare_preset(preset, data, *, face_source=0):
    """Compare captured engine values against a CharGenMenu JSON, independent of Identity."""
    differences = {}

    def check(key, want, got):
        if isinstance(want, float) and got is not None and math.isclose(want, got, abs_tol=1e-6):
            return
        if want != got:
            differences[key] = {"expected": want, "observed": got}

    check("generatedFace", True, data["generatedFace"])
    check("faceSource", face_source, data["faceSource"])
    for field, key in (("eyes", "EyeColor"), ("hairColor", "HairColor"), ("brows", "EyebrowColor"),
                       ("skinTone", "SkinTone"), ("teeth", "Teeth"), ("jewelry", "JewelryColor"),
                       ("facialColor", "FacialHairColor")):
        check(field, preset[key], data[field])
    for i, key in enumerate(("Thin", "Muscular", "Heavy")):
        check(f"weights.{key}", preset["Weight"][key], data["weights"][i])
    for i, value in enumerate(preset.get("BodyMorphRegionValues", [])):
        check(f"body.{i}", value, data["body"][i] if i < len(data["body"]) else None)
    for key, value in preset["ShapeBlendData"].items():
        check(f"shapes.{key}", value, data["shapes"].get(key))
    for key, value in preset["AdditionalSliders"].items():
        check(f"bones.{key}", value, data["bones"].get(key))
    for region, sliders in preset["Morphs"].items():
        for key, value in sliders.items():
            check(f"groups.{region}.{key}", value, data["groups"].get(region, {}).get(key))

    parts = [part.lower() for part in preset["HeadParts"]]
    if data["hairSource"].lower() not in parts:
        check("hairSource", parts, data["hairSource"].lower())
    for part in preset["HeadParts"]:
        plugin, local = part.split("|")
        if plugin == "Starfield.esm":
            check(f"headParts.{part}", True, int(local, 16) in data["headParts"])

    def texture(path):
        return path.replace("\\", "/").lower()

    check("layerCount", len(preset["HeadPartData"]), len(data["layers"]))
    layers = {v["category"]: dict(v, texture=texture(v["texture"])) for v in data["layers"]}
    for v in preset["HeadPartData"]:
        want = dict(category=v["Group"], name=v["Name"], type=v["Type"], texture=texture(v["Texture"]),
                    intensity=round(v["Intensity"] * 128), color=[v["Color"][c] for c in "abgr"])
        check(f"layers.{v['Group']}", want, layers.get(v["Group"]))
    return differences


def compare_pack(preset, template, before, after, base):
    """Check every value of a CharGenMenu JSON, including sliders added by other mods."""
    differences = compare_preset(preset, after, face_source=0 if base == template else template)
    changed = sorted(k for k in before if before[k] != after[k])
    return dict(checks=dict(preset=not differences, changed=bool(set(changed) - {"faceSource", "generatedFace"})),
                differences=differences, changed=changed)


def score(folder):
    def read(relative):
        return json.loads((folder / relative).read_text(encoding="utf-8-sig"))

    phases = ("baseline", "active")
    records = [read(f"appearances/{phase}-portraits.json") for phase in phases]
    pack = folder / "packs/portrait-pack/Starfield.esm"
    require(pack.is_dir(), "Missing staged portrait pack")
    targets = {name: row["template"] for name, row in records[0]["actors"].items()}
    require(targets and sorted(targets.values()) == sorted(p.stem for p in pack.iterdir()), "Wrong portrait targets")
    a, b = (r["session"] for r in records)
    require(a["run"] == b["run"] and a["session"] != b["session"] and a["processStart"] != b["processStart"]
            and not a["identity"] and digest(b["identity"]) and
            all(digest(a[k]) and a[k] == b[k] for k in ("fixture", "observer")), "Unmatched sessions")
    require(records[0]["cell"] == records[1]["cell"] != 0 and all(
        abs(records[0]["position"][k] - records[1]["position"][k]) < 0.01 for k in "xyz"), "Different scene")
    for phase, record in zip(phases, records):
        require(record["session"]["phase"] == phase and record["actors"].keys() == targets.keys(),
                f"Incomplete {phase}")
    result = {}
    for name, target in targets.items():
        faces = []
        for record in records:
            row = record["actors"][name]
            actor = row["observed"]
            require(row["template"] == target and actor["loaded"] and actor["ref"] >> 24 == 255
                    and f'{actor["ref"]:08X}' == row["ref"] and f'{actor["base"]:08X}' == row["base"],
                    f"Wrong actor for {name}")
            validate_appearance(actor["appearance"], name)
            faces.append(actor["appearance"])
        ref_file = pack / f"{target}.ref"
        if ref_file.is_file():
            ref_rel = ref_file.read_text(encoding="utf-8-sig").strip().replace("\\", "/")
            preset = read(f"chargen/{ref_rel}")
        else:
            preset = read(f"packs/portrait-pack/Starfield.esm/{target}.json")
        result[name] = compare_pack(preset, int(target, 16),
                                    *faces, records[1]["actors"][name]["observed"]["base"])
    return result


if __name__ == "__main__":
    report = score(Path(sys.argv[1]))
    print(json.dumps(report, indent=2))
    sys.exit(0 if all(all(row["checks"].values()) for row in report.values()) else 1)
