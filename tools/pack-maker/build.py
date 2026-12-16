"""Bundle tools/pack-maker sources + verified NPC catalog into a single offline HTML file."""

from __future__ import annotations

import argparse
import json
import re
from pathlib import Path


def escape_inline_script(text: str) -> str:
    # Prevent accidental </script> termination inside inline script blocks (any casing).
    return re.sub(r"</(script)", r"<\/\1", text, flags=re.IGNORECASE)


def build_html(pack_maker_dir: Path, repo_root: Path, out_path: Path) -> Path:
    src_dir = pack_maker_dir / "src"
    catalog_path = pack_maker_dir / "catalog.json"
    emblem_path = repo_root / "packaging" / "branding" / "osf-identity-emblem.svg"

    catalog_text = catalog_path.read_text(encoding="utf-8").strip()
    catalog = json.loads(catalog_text)
    summary = f"{len(catalog['npcs'])} official NPCs across {len(catalog['plugins'])} plugins"

    template = (src_dir / "template.html").read_text(encoding="utf-8")
    css = (src_dir / "app.css").read_text(encoding="utf-8").strip()
    validator_js = escape_inline_script((src_dir / "validator.js").read_text(encoding="utf-8").strip())
    editor_js = escape_inline_script((src_dir / "editor.js").read_text(encoding="utf-8").strip())
    fomod_js = escape_inline_script((src_dir / "fomod.js").read_text(encoding="utf-8").strip())
    mixer_js = escape_inline_script((src_dir / "mixer.js").read_text(encoding="utf-8").strip())
    bridge_js = escape_inline_script((src_dir / "bridge.js").read_text(encoding="utf-8").strip())
    zip_js = escape_inline_script((src_dir / "zip.js").read_text(encoding="utf-8").strip())
    esm_js = escape_inline_script((src_dir / "esm.js").read_text(encoding="utf-8").strip())
    log_inspector_js = escape_inline_script((src_dir / "log_inspector.js").read_text(encoding="utf-8").strip())
    ui_js = escape_inline_script((src_dir / "ui.js").read_text(encoding="utf-8").strip())
    emblem_svg = emblem_path.read_text(encoding="utf-8").strip()

    replacements = {
        "__CSS__": css,
        "__EMBLEM_SVG__": emblem_svg,
        "__CATALOG_SUMMARY__": summary,
        "__CATALOG_JSON__": escape_inline_script(catalog_text),
        "__VALIDATOR_JS__": validator_js,
        "__EDITOR_JS__": editor_js,
        "__FOMOD_JS__": fomod_js,
        "__MIXER_JS__": mixer_js,
        "__BRIDGE_JS__": bridge_js,
        "__ZIP_JS__": zip_js,
        "__ESM_JS__": esm_js,
        "__LOG_INSPECTOR_JS__": log_inspector_js,
        "__UI_JS__": ui_js,
    }

    html = template
    for token, value in replacements.items():
        if token not in html:
            raise ValueError(f"Template token missing: {token}")
        html = html.replace(token, value, 1)

    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(html, encoding="utf-8", newline="\n")
    return out_path


def main() -> None:
    pack_maker_dir = Path(__file__).resolve().parent
    repo_root = pack_maker_dir.parent.parent

    parser = argparse.ArgumentParser(description="Build self-contained offline OSF Identity Pack Maker HTML.")
    parser.add_argument(
        "--out",
        type=Path,
        default=pack_maker_dir / "OSF-Identity-Pack-Maker.html",
        help="Output HTML path",
    )
    args = parser.parse_args()

    out = build_html(pack_maker_dir, repo_root, args.out)
    print(f"Built {out} ({out.stat().st_size:,} bytes)")


if __name__ == "__main__":
    main()
