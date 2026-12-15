"""Reconstruct one independent CharGen v2 assignment per Neon actor."""
import argparse
import json
from pathlib import Path

if __package__:
    from .city_preset import encode, read
else:
    from city_preset import encode, read


TARGETS = tuple(Path(__file__).with_name("scale_ids.txt").read_text().splitlines())


def actors(snapshot, generated):
    result = {}
    for key, actor in snapshot["actors"].items():
        base, _, ref = key.partition("/")
        if base not in TARGETS:
            continue
        appearance = dict(actor["appearance"])
        if (base in result or not actor["loaded"] or int(ref, 16) != actor["ref"]
                or appearance["faceSource"] != int(base, 16)
                or appearance.pop("generatedFace") is not generated or not appearance["layers"]):
            raise ValueError(f"Unexpected actor or appearance for {base}")
        result[base] = (actor["ref"], actor["base"], appearance)
    if (snapshot["cell"] != 0x71D5A or len(result) != len(TARGETS) or len(result) != 16
            or any(len({a[i] for a in result.values()}) != 16 for i in (0, 1))
            or len({json.dumps(a[2]["layers"], sort_keys=True) for a in result.values()}) != 16):
        raise ValueError("Need 16 unique loaded actors, bases and texture inputs")
    return result


def faces(folder, generated):
    directory = folder / "appearances"
    ambient = read(directory / "ambient.json")
    if ambient["cell"] != 0x71D5A or any(k.partition("/")[0] in TARGETS for k in ambient["actors"]):
        raise ValueError("Invalid starting crowd")
    crowd = actors(read(directory / "spawn.json"), generated)
    if crowd != actors(read(directory / "crowded.json"), generated):
        raise ValueError("Target crowd changed during capture")
    return {base: data[2] for base, data in crowd.items()}


def presets(appearances):
    return {base: json.dumps(encode(face, "Female"), sort_keys=True, allow_nan=False).encode()
            for base, face in appearances.items()}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline", type=Path)
    parser.add_argument("packs", type=Path)
    args = parser.parse_args()
    meta, result = read(args.baseline / "city.json"), read(args.baseline / "result.json")
    if (meta["city"] != "ScaleEmpty" or result["outcome"] != "passed" or result["id"] != meta["run"]
            or result["saveCleanup"] != "removed" or result["temporaryCleanup"]["status"] != "removed"):
        raise ValueError("A completed ScaleEmpty reference is required")
    dest = args.packs / "scale" / "Starfield.esm"
    dest.mkdir(parents=True)
    for base, raw in presets(faces(args.baseline, False)).items():
        (dest / (base + ".json")).write_bytes(raw)


if __name__ == "__main__":
    main()
