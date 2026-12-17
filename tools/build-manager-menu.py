"""Build OSFIdentityManagerMenu.swf and _LRG.swf and bind Starfield's native font and menu events."""
from pathlib import Path
import os
import struct
import subprocess
import sys
import zlib

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "scaleform"
MENU = "OSFIdentityManagerMenu"


def tag(code, data=b""):
    size = len(data)
    header = struct.pack("<H", (code << 6) | min(size, 63))
    return header + (struct.pack("<I", size) if size >= 63 else b"") + data


# Library classes in scaleform/ and the native font each one binds.
FONT_FIELDS = (
    (b"IdentityLightField", b"$MAIN_Font"),
    (b"IdentityLabelField", b"$MAIN_Font_Bold"),
    (b"IdentityBodyField", b"$NB_Grotesk_Semibold"),
    (b"IdentityGlyphField", b"$Controller_Buttons"),
)


def text_symbols(embedded=None):
    """DefineEditText symbols that name Starfield's shared fonts, with no embedded glyphs.

    The offline preview has no game fonts to import, so it passes {font name: DefineFont3 data}.
    """
    bits = "10000" + "".join(f"{v:016b}" for v in (0, 20000, 0, 2000)) + "000"
    rect = int(bits, 2).to_bytes(9, "big")
    out = bytearray()
    symbols = struct.pack("<H", len(FONT_FIELDS))
    for index, (class_name, font_name) in enumerate(FONT_FIELDS):
        text_id, sprite_id, font_id = index + 1, index + 11, index + 21
        if embedded:
            out += tag(75, struct.pack("<H", font_id) + embedded[font_name][2:])
            font = b"\x8d\x31" + struct.pack("<H", font_id)
        else:
            font = b"\x8c\xb1" + font_name + b"\0"
        out += tag(37, struct.pack("<H", text_id) + rect + font + struct.pack("<HI", 560, 0xFFFFFFFF) + bytes(11))
        place = tag(26, b"\x26\x01\x00" + struct.pack("<H", text_id) + b"\x00textField\0")
        out += tag(39, struct.pack("<HH", sprite_id, 1) + place + tag(1) + tag(0))
        symbols += struct.pack("<H", sprite_id) + class_name + b"\0"
    out += tag(76, symbols)
    return bytes(out)


def link_movie(raw, suffix, embedded=None):
    if raw[:3] not in (b"CWS", b"FWS"):
        raise ValueError("Invalid SWF header")
    body = zlib.decompress(raw[8:]) if raw[:3] == b"CWS" else raw[8:]
    first = (5 + 4 * (body[0] >> 3) + 7) // 8 + 4
    if len(body) + 8 != int.from_bytes(raw[4:8], "little") or body[first:first + 2] != tag(69, bytes(4))[:2]:
        raise ValueError("Invalid SWF length or FileAttributes")
    # Flex must emit code only. The font symbols own every character ID.
    offset = first
    frame = None
    while offset < len(body):
        code, size = divmod(struct.unpack_from("<H", body, offset)[0], 64)
        if code not in (0, 1, 9, 41, 43, 65, 69, 76, 77, 82):
            raise ValueError(f"Unexpected compiled asset tag {code}")
        if code == 1 and frame is None:
            frame = offset
        offset += 2
        if size == 63:
            size = struct.unpack_from("<I", body, offset)[0]
            offset += 4
        offset += size
    if frame is None or offset != len(body):
        raise ValueError("Incomplete movie")
    imports = b"" if embedded else b"".join(
        tag(71, name.encode("ascii") + b"\0\x01\0\0\0")
        for name in ("fonts_en.swf", f"SettingsPanel{suffix}.swf")
    )
    body = body[:first + 6] + imports + body[first + 6:frame] + text_symbols(embedded) + body[frame:]
    return b"FWS" + raw[3:4] + struct.pack("<I", len(body) + 8) + body


def resolve_toolchain():
    flex_env = os.environ.get("OSF_FLEX_ROOT")
    jdk_env = os.environ.get("OSF_JDK_ROOT")
    if flex_env and jdk_env:
        flex, jdk = Path(flex_env), Path(jdk_env)
    else:
        tools = Path(os.environ.get("OSF_SCALEFORM_TOOLS", ROOT.parent / "OSF Settings" / "external"))
        flex, jdk = tools / "flex", tools / "temurin8"
    compiler = flex / "bin/mxmlc.bat"
    player = flex / "frameworks/libs/player/10.3/playerglobal.swc"
    java = jdk / "bin/java.exe"
    if not all(path.is_file() for path in (java, player, compiler)):
        sys.exit(
            "Flex SDK / Temurin 8 toolchain not found. Set OSF_SCALEFORM_TOOLS (or OSF_FLEX_ROOT and OSF_JDK_ROOT) "
            f"to a directory containing flex/ and temurin8/ (checked: {flex}, {jdk})."
        )
    return compiler, player, jdk, java


def build(output: Path):
    compiler, player, jdk, java = resolve_toolchain()
    output.mkdir(parents=True, exist_ok=True)
    as_files = sorted(SOURCE.glob("*.as"))
    newest = max(p.stat().st_mtime_ns for p in [Path(__file__), compiler, java, player, *as_files])
    for suffix, large in (("", "false"), ("_LRG", "true")):
        movie = output / f"{MENU}{suffix}.swf"
        if movie.exists() and movie.stat().st_mtime_ns >= newest:
            continue
        raw = movie.with_suffix(".raw.swf")
        subprocess.run(
            [
                str(compiler),
                "-load-config=",
                "-target-player=10.3",
                "-swf-version=12",
                f"-external-library-path+={player}",
                "-use-network=false",
                "-debug=false",
                "-optimize=true",
                f"-define=CONFIG::largeText,{large}",
                "-define=CONFIG::previewMode,false",
                f"-output={raw}",
                str(SOURCE / f"{MENU}.as"),
            ],
            env={**os.environ, "JAVA_HOME": str(jdk)},
            check=True,
        )
        raw.write_bytes(link_movie(raw.read_bytes(), suffix))
        raw.replace(movie)


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit("Usage: build-manager-menu.py <output-dir>")
    build(Path(sys.argv[1]).resolve())
