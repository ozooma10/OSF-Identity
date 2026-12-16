"""Private Stella/Hana test inputs. Only read the two pinned JSON members."""
import argparse
import hashlib
import json
import math
from pathlib import Path
import zipfile


# Pin the unmodified JSON, independent of MO2's archive name and ZIP metadata.
PRESETS = {
    "Stella": ("12925", "Stella_Player_Preset.json", "01-stella",
               "58eb28b5e7ef5d96579f2830c3db3e094525d2d5a3b3fefa818b35b2adc2e026"),
    "Hana": ("18164", "Hana.json", "00-hana",
             "69f0673548b1c7aed293c4fd1a1409937e302b6996547280f9d5ee0f4750dcac"),
}


def read_archive(downloads, name):
    mod, filename, _, expected = PRESETS[name]
    for path in sorted(downloads.glob(f"*{mod}*.zip")):
        with zipfile.ZipFile(path) as archive:
            for member in archive.infolist():
                if Path(member.filename).name == filename and member.file_size <= 65536:
                    raw = archive.read(member)
                    if hashlib.sha256(raw).hexdigest() == expected:
                        return raw
    raise ValueError(f"Missing or changed {name} preset (Nexus {mod}, {filename}) in {downloads}")


def target(root, name):
    return root / PRESETS[name][2] / "Starfield.esm" / "00005983.json"


def stage(downloads, root):
    files = {name: read_archive(downloads, name) for name in PRESETS}
    for name, raw in files.items():
        path = target(root, name)
        path.parent.mkdir(parents=True, exist_ok=True)
        with path.open("xb") as out:
            out.write(raw)


def load_staged(root):
    presets = {}
    for name, (_, _, _, digest) in PRESETS.items():
        raw = target(root, name).read_bytes()
        if hashlib.sha256(raw).hexdigest() != digest:
            raise ValueError(f"Changed {name} preset in evidence")
        presets[name] = json.loads(raw)
    return presets


def compare_preset(preset, data, *, face_source=0):
    """Compare captured engine values against the original JSON, independent of Identity."""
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

    # Exports list head parts in any order, so the live hair must be one of them.
    parts = [part.lower() for part in preset["HeadParts"]]
    if data["hairSource"].lower() not in parts:
        check("hairSource", parts, data["hairSource"].lower())
    for part in preset["HeadParts"]:
        plugin, local = part.split("|")
        if plugin == "Starfield.esm":
            check(f"headParts.{part}", True, int(local, 16) in data["headParts"])

    def texture(path):
        return path.replace("\\", "/").lower()

    # SetAVMData can update a category in place. Compare by category and
    # check the total separately so a duplicate cannot hide a missing layer.
    check("layerCount", len(preset["HeadPartData"]), len(data["layers"]))
    # The engine stores layer colors as alpha, blue, green, red. Unpatched NPCs hold
    # the game's own palette in this order.
    layers = {v["category"]: dict(v, texture=texture(v["texture"])) for v in data["layers"]}
    for v in preset["HeadPartData"]:
        want = dict(category=v["Group"], name=v["Name"], type=v["Type"], texture=texture(v["Texture"]),
                    intensity=round(v["Intensity"] * 128), color=[v["Color"][c] for c in "abgr"])
        check(f"layers.{v['Group']}", want, layers.get(v["Group"]))
    return differences


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("downloads", type=Path)
    parser.add_argument("packs", type=Path)
    args = parser.parse_args()
    try:
        stage(args.downloads, args.packs)
    except (OSError, ValueError, zipfile.BadZipFile) as exc:
        parser.exit(2, f"{exc}\n")
