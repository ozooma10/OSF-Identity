"""Replay the paired portrait captures against the staged presets."""
import json
import math
from pathlib import Path
import sys

if __package__:
    from . import nexus
    from .compare import digest, require, validate_appearance
else:
    import nexus
    from compare import digest, require, validate_appearance


TARGETS = {"Vel-Sartha": "000124A4", "Garm-Bel-Iblis": "000124B8",
           "Ardus-Kaine": "000124AD", "Davits-Draven": "0029A8EB"}


def compare_face(preset, before, after):
    layers = sorted((x["Name"], x["Value"]["Value"], round(128 * x["Intensity"]))
                    for x in preset["PostBlendFaceCustomization"]["LayersA"])
    actual = sorted((x["category"], x["name"], x["intensity"]) for x in after["layers"])
    expected = {"skinTone": preset["SkinTone"] & 255, "eyes": preset["EyeColor"],
                "hair": preset["UniqueHeadPartsA"][3], "generatedFace": True}
    checks = {key: after[key] == value for key, value in expected.items()}
    checks.update(layerValues=layers == actual, texturePaths=all(x["texture"] for x in after["layers"]),
                  changedLayers=before["layers"] != after["layers"])
    shapes = {x["Name"]: x["Value"] for x in preset["FacialMorphSliderDataA"]}
    checks["shapeValues"] = all(math.isclose(after["shapes"].get(key, 0), value, abs_tol=1e-5)
                                for key, value in shapes.items())
    return dict(checks=checks, expected=expected, expectedLayers=layers, actualLayers=actual,
                changed=sorted(k for k in before if before[k] != after[k]),
                skinTone=[before["skinTone"], after["skinTone"]],
                layerCounts=[len(before["layers"]), len(after["layers"])])


def compare_pack(preset, template, before, after, base):
    """Check every value of a CharGenMenu JSON, including sliders added by other mods."""
    differences = nexus.compare_preset(preset, after, face_source=0 if base == template else template)
    changed = sorted(k for k in before if before[k] != after[k])
    return dict(checks=dict(preset=not differences, changed=bool(set(changed) - {"faceSource", "generatedFace"})),
                differences=differences, changed=changed)


def score(folder):
    def read(relative):
        return json.loads((folder / relative).read_text(encoding="utf-8-sig"))

    phases = ("baseline", "active")
    records = [read(f"appearances/{phase}-portraits.json") for phase in phases]
    targets = TARGETS
    pack = folder / "packs/portrait-pack/Starfield.esm"
    if pack.is_dir():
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
        if pack.is_dir():
            ref_file = pack / f"{target}.ref"
            if ref_file.is_file():
                ref_rel = ref_file.read_text(encoding="utf-8-sig").strip().replace("\\", "/")
                preset = read(f"chargen/{ref_rel}")
            else:
                preset = read(f"packs/portrait-pack/Starfield.esm/{target}.json")
            result[name] = compare_pack(preset, int(target, 16),
                                        *faces, records[1]["actors"][name]["observed"]["base"])
            continue
        preset = read(f"packs/starwars-test/Starfield.esm/{target}.npc")
        result[name] = compare_face(preset, *faces)
    return result


if __name__ == "__main__":
    report = score(Path(sys.argv[1]))
    print(json.dumps(report, indent=2))
    sys.exit(0 if all(all(row["checks"].values()) for row in report.values()) else 1)
