"""Reapply an observed Neon crowd appearance through the release CharGen v2 path."""
import argparse
import json
from pathlib import Path


def encode(face, gender):
    # Empty unique slots remove existing parts. Recreate the entire original list.
    hair = face["hairSource"]
    if (not hair.startswith("Starfield.esm|") or int(hair.split("|")[1], 16) not in face["headParts"]
            or not all(0 < part <= 0xFFFFFF for part in face["headParts"])):
        raise ValueError("Expected Starfield head parts on the reference actor")
    return dict(Version=2, Name="Neon control", Gender=gender, Pronoun=0, unk470="",
                Race="Starfield.esm|347D", Dependencies=["Starfield.esm"],
                HeadParts=[f"Starfield.esm|{part:X}" for part in face["headParts"]],
                SkinTone=face["skinTone"], Teeth=face["teeth"], EyeColor=face["eyes"],
                FacialHairColor=face["facialColor"], HairColor=face["hairColor"],
                EyebrowColor=face["brows"], JewelryColor=face["jewelry"],
                BodyMorphRegionValues=face["body"], ShapeBlendData=face["shapes"],
                Morphs=face["groups"], AdditionalSliders=face["bones"],
                Weight=dict(zip(("Thin", "Muscular", "Heavy"), face["weights"], strict=True)),
                HeadPartData=[dict(Group=l["category"], Name=l["name"], Texture=l["texture"],
                                   Type=l["type"], Intensity=l["intensity"]/128, unk04=0,
                                   Color=dict(zip("abgr", l["color"], strict=True))) for l in face["layers"]])


def read(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def verify(folder, target, generated, reference=None):
    for window in ("spawn", "crowded"):
        snapshot = read(folder / (window + ".json"))
        actors = snapshot["clones"]
        if snapshot["cell"] != 0x71D5A or len(actors) != 24 or len({a["ref"] for a in actors}) != 24:
            raise ValueError("Expected 24 Neon actors")
        for actor in actors:
            face = dict(actor["appearance"])
            if not actor["loaded"] or face["faceSource"] != target or face.pop("generatedFace") is not generated:
                raise ValueError("Unexpected template, generated face flag or unloaded actor")
            if reference is None:
                reference = face
            if face != reference:
                raise ValueError(f"Different {window} fields: " + ", ".join(
                    k for k in face.keys() | reference.keys() if face.get(k) != reference.get(k)))
    return reference


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline", type=Path)
    parser.add_argument("destination", type=Path)
    parser.add_argument("target", choices=["000124AD", "000124A4"])
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    meta, result = read(args.baseline / "city.json"), read(args.baseline / "result.json")
    if meta["city"] not in ("Off", "Empty") or result["outcome"] != "passed" or result["id"] != meta["run"]:
        raise ValueError("Supply a successful Off or Empty trial")
    target = int(args.target, 16)
    face = verify(args.baseline / "appearances", target, False)
    if args.check:
        verify(args.destination, target, True, face)
    else:
        preset = encode(face, "Male" if target == 0x124AD else "Female")
        with (args.destination / (args.target + ".json")).open("x", encoding="utf-8") as stream:
            json.dump(preset, stream, sort_keys=True, allow_nan=False)


if __name__ == "__main__":
    main()
