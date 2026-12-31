"""Offline scoring for one Identity run. Never reads game state or plugin logs."""
import argparse
import json
import math
from pathlib import Path
import re

PHASES = ("baseline", "active", "fallback", "removed", "uninstalled")
SLOTS = {"quick": "qsave", "auto": 'cgf "Game.RequestAutoSave"'}
ALL_SAVE_PHASES = PHASES + tuple(f"{kind}-{phase}" for phase in PHASES[2:] for kind in SLOTS)
CONTROL_PHASES = ("baseline", "control", "controlReload")
TARGETS = {
    "sarah": (0x5986, 0x5983), "andreja": (0x59A9, 0x59A7),
    "template": (0, 0x124AD), "json": (0, 0x143A0), "noLayers": (0, 0x5638)
}
LAYER_COUNTS = {"sarah": 10, "andreja": 9, "template": 15, "clone": 15, "json": 12, "noLayers": 0}
FIELDS = {"headParts", "hair", "hairSource", "eyes", "hairColor", "facialColor", "brows", "jewelry",
          "teeth", "skinTone", "weights", "body", "bones", "groups", "shapes", "layers",
          "faceSource", "generatedFace"}


def require(condition, message):
    if not condition:
        raise ValueError(message)


def digest(value):
    return isinstance(value, str) and re.fullmatch("[0-9A-F]{64}", value)


def valid_number(n):
    return type(n) in (int, float) and math.isfinite(n)


def validate_appearance(data, label):
    require(isinstance(data, dict) and set(data) == FIELDS, f"{label}: missing appearance data")
    require(all(isinstance(data[k], str) for k in
                ("hair", "hairSource", "eyes", "hairColor", "facialColor", "brows", "jewelry", "teeth"))
            and type(data["generatedFace"]) is bool
            and type(data["faceSource"]) is int and type(data["skinTone"]) is int
            and isinstance(data["headParts"], list)
            and all(type(i) is int for i in data["headParts"])
            and isinstance(data["weights"], list) and len(data["weights"]) == 3
            and isinstance(data["body"], list)
            and all(map(valid_number, data["weights"] + data["body"]))
            and isinstance(data["groups"], dict)
            and all(isinstance(m, dict) and all(map(valid_number, m.values()))
                    for m in (data["shapes"], data["bones"], *data["groups"].values()))
            and isinstance(data["layers"], list), f"{label}: invalid field type")
    for layer in data["layers"]:
        require(all(isinstance(layer[k], str) for k in ("category", "name", "texture"))
                and type(layer["intensity"]) is int and type(layer["type"]) is int
                and len(layer["color"]) == 4 and all(type(c) is int for c in layer["color"]),
                f"{label}: invalid layer")


def appearances(sample, phase):
    require(sample["schema"] == 1 and sample["phase"] == phase, f"{phase}: wrong capture")
    snap = sample["snapshot"]
    actors = snap["actors"]
    require(snap["cell"] and set(actors) == set(TARGETS), f"{phase}: missing target or cell")
    for name, (ref, base) in TARGETS.items():
        row = actors[name]
        require((row["ref"], row["base"]) == (ref, base) and (not ref or row["loaded"] is True),
                f"{phase}: wrong or unloaded {name}")
    # Reload can renumber both generated forms. The observer enumerates only
    # ExtraLeveledCreature matches for 124AD in this exact fixture cell.
    require(len(snap["clones"]) == 1, f"{phase}: missing or ambiguous saved clone")
    clone = snap["clones"][0]
    require(clone["scale"] == 125 and clone["loaded"] is True
            and all(0xFF000000 < clone[k] <= 0xFFFFFFFF for k in ("ref", "base")),
            f"{phase}: missing clone marker, generated identity or loaded 3D")
    values = {k: row["appearance"] for k, row in {**actors, "clone": clone}.items()}
    for name, data in values.items():
        validate_appearance(data, f"{phase}/{name}")
    return values


def capture_phases(apply_only, control, all_saves, exit_save=False):
    require(not exit_save or all_saves, "Exit saves require the other slots")
    if all_saves:
        require(not apply_only and not control, "Multiple save types require a full run")
        return ALL_SAVE_PHASES + (tuple(f"exit-{phase}" for phase in PHASES[2:]) if exit_save else ())
    return CONTROL_PHASES if control else PHASES[:2] if apply_only else PHASES


def compare(samples, apply_only=False, control=False, all_saves=False, exit_save=False):
    phases = capture_phases(apply_only, control, all_saves, exit_save)
    results = []
    first = samples["baseline"]
    winner = first["sarahPreset"]
    require(winner == "Smoke", "Unknown Sarah preset scenario")
    sessions, starts = set(), set()
    values = {}
    slots = {}
    if all_saves:
        active = samples["active"]
        required = dict(SLOTS, exit="savequit") if exit_save else SLOTS
        require(set(active["extraSaves"]) == set(required), "Unscored or missing save slot")
        for kind, command in required.items():
            slot = active["extraSaves"][kind]
            require(slot["command"] == command and re.fullmatch(kind + r"save[^/\\]*", slot["name"], re.I)
                    and digest(slot["sha256"]), f"{kind}: invalid save receipt")
            slots[kind] = slot["sha256"]
        require(len({active["saved"], active["fixture"], *slots.values()}) == len(required) + 2, "Reused save hash")
    for label in phases:
        kind, _, phase = label.rpartition("-")
        sample = samples[label]
        values[label] = appearances(sample, label)
        if control and phase != "baseline":
            require(sample["sourceRun"] == first["run"] != sample["run"]
                    and sample["run"] == samples["control"]["run"], f"{phase}: wrong control source")
        else:
            require(sample["run"] == first["run"] and sample["sarahPreset"] == winner, f"{phase}: wrong run")
        require(sample["run"] and digest(sample["observer"]) and sample["observer"] == first["observer"]
                and sample["snapshot"]["cell"] == first["snapshot"]["cell"]
                and sample["session"] and sample["session"] not in sessions
                and sample["processStart"] and sample["processStart"] not in starts,
                f"{phase}: wrong run, observer, cell or reused process")
        sessions.add(sample["session"])
        starts.add(sample["processStart"])
        if control or phase in ("baseline", "uninstalled"):
            require(sample["identity"] is None, f"{phase}: Identity still loaded")
        else:
            require(digest(sample["identity"]) and sample["identity"] == samples["active"]["identity"],
                    f"{phase}: unexpected Identity build")
        require(digest(sample["fixture"]), f"{phase}: missing fixture hash")
        if kind:
            require(sample["fixture"] == slots[kind], f"{label}: wrong save")
        elif phase != "baseline":
            parent = "baseline" if phase == phases[1] else phases[1]
            require(sample["fixture"] == samples[parent]["saved"]
                    and sample["fixture"] != samples[parent]["fixture"], f"{phase}: wrong save")

    def check(phase, name, condition, detail):
        results.append(dict(phase=phase, target=name, passed=bool(condition), detail=detail))

    original = values["baseline"]
    for label in phases[1:]:
        phase = label.rpartition("-")[2]
        for name, data in values[label].items():
            changed = sorted(k for k in FIELDS if data[k] != original[name][k])
            detail = {"changedFields": changed}
            if phase == "active" or (phase == "fallback" and name == "sarah"):
                # A flag change alone is not an appearance change.
                expected = {
                    "sarah": ("Human_Female_Hair_Faded_Afro", "Blue" if phase == "fallback" else "Green"),
                    "andreja": ("Human_Female_Hair_Faded_Afro", "Blue"),
                    "template": ("Human_Male_Hair_Messy_Bob", "Brown"),
                    "clone": ("Human_Male_Hair_Messy_Bob", "Brown"),
                }
                want = {"faceSource": 0x124AD if name == "clone" else 0, "generatedFace": True,
                        "layerCount": 9 if phase == "fallback" else LAYER_COUNTS[name]}
                if name in expected:
                    hair, eyes = expected[name]
                    want.update(hair=hair, eyes=eyes)
                else:
                    eyes, color = ("Brown", "Jet") if name == "noLayers" else ("Blue", "Auburn")
                    want.update(eyes=eyes, hairColor=color)
                actual = {k: len(data["layers"]) if k == "layerCount" else data[k] for k in want}
                detail.update(expected=want, observed=actual)
                ok = actual == want and data["headParts"] and set(changed) - {"faceSource", "generatedFace"}
                if phase == "active" and name in ("sarah", "template", "clone"):
                    ok = ok and any(x["category"] == "Lipstick1" and x["name"] == "Lipstick_Soft"
                                    and x["intensity"] == (64 if name == "sarah" else 128)
                                    for x in data["layers"])
                if name == "clone":
                    ok = ok and data["layers"] == values[label]["template"]["layers"]
                if phase == "fallback":
                    ok = ok and data != values["active"]["sarah"]
            else:
                ok = not changed
                detail["expected"] = "exact baseline"
                if changed:
                    detail["differences"] = {k: {"before": original[name][k], "after": data[k]} for k in changed}
            check(label, name, ok, detail)
    return results


def score_lifecycle(directory, active):
    def read(name):
        return json.loads((directory / f"{name}.json").read_text(encoding="utf-8-sig"))

    events = read("lifecycle")
    require(events["session"] == active["session"], "Lifecycle session changed")
    expected = active["snapshot"]
    clone = expected["clones"][0]
    quick = active.get("extraSaves", events)["quick"]
    require(quick["command"] == "qsave" and digest(quick["sha256"]) and digest(events["pair"])
            and len({events["pair"], quick["sha256"], active["saved"], active["fixture"]}) == 4,
            "Missing distinct lifecycle saves")
    checks = {}
    start, last = events["start"], events["refused"]
    checks["refusal"] = (last["refusals"] > start["refusals"] and last["loads"] == start["loads"]
                         and last["resets"] == start["resets"] and read("after-refusal") == expected)
    loads = [("pair", [125, 135]), ("quick-one", [125]), ("named-pair", [125, 135]), ("quick-two", [125])]
    if "exit" in active.get("extraSaves", {}):
        loads.append(("before-exit", [125]))
    for label, scales in loads:
        snapshot = read(label)
        rows = snapshot["clones"]
        require(len(rows) == len(scales), f"{label}: missing or ambiguous clones")
        valid = (snapshot["cell"] == expected["cell"] and snapshot["actors"] == expected["actors"]
                 and sorted(row["scale"] for row in rows) == scales
                 and all(len({row[k] for row in rows}) == len(rows) for k in ("base", "ref"))
                 and all(row["loaded"] is True and row["appearance"] == clone["appearance"]
                         and all(0xFF000000 < row[k] <= 0xFFFFFFFF for k in ("base", "ref")) for row in rows))
        if label != "pair":
            current = events[label]
            valid = valid and current["loads"] == last["loads"] + 1
            last = current
        checks[label] = valid
    lodge = read("lodge-clone")
    checks["lodge"] = (lodge["loaded"] is True and lodge["appearance"] == clone["appearance"]
                       and all(lodge[k] != clone[k] for k in ("base", "ref")))
    menu = events["menu"]
    checks["menu"] = menu["menus"] > last["menus"] and menu["resets"] > last["resets"]
    if active.get("alternate"):
        require(digest(active["alternate"]) and digest(active["driver"]), "Unverified alternate save or driver")
        other = read("alternate")
        require(len(other["clones"]) == 1, "Missing alternate clone")
        spawned = other["clones"][0]
        proof = events["characterSave"]
        require(proof["command"] == SLOTS["auto"] and digest(proof["sha256"])
                and proof["sha256"] not in (active["alternate"], quick["sha256"], active["saved"]),
                "Missing fresh alternate character autosave")

        def character(name):
            match = re.match(r"^(?:auto|quick|exit)?save\d+_([0-9a-f]{8})M((?:[0-9a-f]{2})+)_", name, re.I)
            require(match, "Missing save character identifier")
            return int(match[1], 16), match[2].upper()

        previous, source, saved = map(character, (quick["name"], proof["source"], proof["name"]))
        # Named loads can reset the numeric ID to zero in both the manager
        # and the next save. Require distinct names and match the pinned file.
        require(previous[1] != source[1], "Choose an alternate character with a different name")
        checks["alternate"] = (saved[1] == source[1] and saved[0] in (0, source[0])
                               and other["cell"] != 0
                               and events["alternate"]["loads"] == menu["loads"] + 1
                               and spawned["loaded"] is True and spawned["appearance"] == clone["appearance"])
    if active["recovery"]:
        fault = events["recovery"]
        held, returned = read("held"), read("returned")
        require(len(held["clones"]) == len(returned["clones"]) == 1, "Missing recovery actor")
        checks["reentry"] = (held["cell"] == returned["cell"] == fault["cell"] != fault["away"]
                             and held["clones"][0]["ref"] == clone["ref"]
                             and returned["clones"][0] == clone
                             and all(returned["actors"][key] == expected["actors"][key]
                                     and returned["actors"][key]["loaded"] is True
                                     for key in ("sarah", "andreja")))
        post = read("timeout")
        checks["timeout"] = (post["timeoutBaseGenerated"] is False and fault["timeoutBase"] == 0x124A4
                             and post["actors"]["json"]["appearance"] == expected["actors"]["json"]["appearance"])
    return checks


def score_sophia(directory):
    """Compare the base across saves and check the actual attached head in Neon."""
    checks = {}
    try:
        for phase in ("first", "same", "away", "return", "left", "reentry"):
            sample = json.loads((directory / f"{phase}.json").read_text(encoding="utf-8-sig"))
            actor = sample["actor"]
            near = phase not in ("away", "left")
            require(sample["cell"] == (0x2BF5F4 if near else 0x33B76A) and actor["base"] == 0x147958
                    and actor["ref"] == (0x147954 if near else 0) and actor["loaded"] is near,
                    f"{phase}: wrong cell or actor")
            face = actor["appearance"]
            validate_appearance(face, phase)
            if phase == "first":
                expected = face
            changed = sorted(k for k in FIELDS if face[k] != expected[k])
            base = (not changed and face["generatedFace"] and face["hairSource"] == "Starfield.esm|5B53C"
                    and face["skinTone"] == 0 and len(face["layers"]) == 7)
            mesh = not near or (sample["head"] and sample["updo"] and sample["sternBrows"]
                                and not sample["mohawk"] and not sample["simpleBrows"])
            checks[phase] = dict(passed=base and mesh, changed=changed, hair=face["hair"],
                                 attachedHair=sample["updo"] if near else None)
        return dict(checks=checks, outcome="passed" if all(c["passed"] for c in checks.values()) else "failed")
    except (ValueError, OSError, KeyError, TypeError) as exc:
        return dict(checks=checks, outcome="blocked", error=str(exc))


def score(directory, apply_only=False, control=False, all_saves=False, exit_save=False):
    report = {"skipped": PHASES[2:] if apply_only else [], "checks": []}
    try:
        if not control and not apply_only:
            active = json.loads((directory / "active.json").read_text(encoding="utf-8-sig"))
            all_saves = all_saves or "extraSaves" in active
            exit_save = exit_save or "exit" in active.get("extraSaves", {})
            require(not exit_save or active.get("lifecycle"), "Exit save requires a measured menu reset")
        phases = capture_phases(apply_only, control, all_saves, exit_save)
        report["phases"] = phases
        inputs = {p: json.loads((directory / f"{p}.json").read_text(encoding="utf-8-sig")) for p in phases}
        report["sarahPreset"] = None if control else inputs["baseline"]["sarahPreset"]
        report["checks"] = compare(inputs, apply_only, control, all_saves, exit_save)
        passed = all(r["passed"] for r in report["checks"])
        if not control and not apply_only:
            live = {}
            for kind in (("save", *SLOTS) if all_saves else ("save",)):
                resumed = json.loads((directory / f"after-{kind}.json").read_text(encoding="utf-8-sig"))
                appearances({**inputs["active"], "snapshot": resumed}, "active")
                live[kind] = resumed == inputs["active"]["snapshot"]
            report["liveAfterSave"] = live
            report["afterSaveMatches"] = all(live.values())
            passed = passed and report["afterSaveMatches"]
            if inputs["active"].get("lifecycle"):
                report["lifecycle"] = score_lifecycle(directory, inputs["active"])
                passed = passed and all(report["lifecycle"].values())
        report["outcome"] = "passed" if passed else "failed"
    except (ValueError, OSError, KeyError, TypeError, OverflowError) as exc:
        report.update(outcome="blocked", error=str(exc))
    return report


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--apply-only", action="store_true")
    mode.add_argument("--control", action="store_true")
    mode.add_argument("--all-saves", action="store_true")
    mode.add_argument("--sophia", action="store_true")
    parser.add_argument("--exit-save", action="store_true")
    args = parser.parse_args()
    result = score_sophia(args.directory) if args.sophia else score(
        args.directory, args.apply_only, args.control, args.all_saves, args.exit_save)
    print(json.dumps(result, indent=2))
    raise SystemExit({"passed": 0, "failed": 1, "blocked": 2}[result["outcome"]])
