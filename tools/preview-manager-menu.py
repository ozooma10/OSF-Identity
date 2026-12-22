"""Compile and run an offline Ruffle visual + interaction preview for OSFIdentityManagerMenu."""
from pathlib import Path
import base64
import importlib.util
import os
import re
import struct
import subprocess
import sys
import time
import zlib

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "scaleform"

PREVIEW_HOST_AS = r"""
package
{
    import flash.display.BitmapData;
    import flash.display.DisplayObjectContainer;
    import flash.text.TextField;
    import flash.display.MovieClip;
    import flash.display.StageScaleMode;
    import flash.events.Event;
    import flash.geom.Matrix;
    import flash.utils.ByteArray;

    [SWF(width="1920", height="1080", frameRate="60", backgroundColor="#2F3941")]
    public final class IdentityPreviewHost extends MovieClip
    {
        private var menu:OSFIdentityManagerMenu;
        private var step:int = 0;
        private var currentTab:int = 0;       // 0=People, 1=Packs
        private var currentMode:int = 0;      // 0=List, 1=Detail
        private var selectedItem:int = 0;
        private var offset:int = 0;
        private var filter:String = "";
        private var showTech:Boolean = false;
        private var choiceSelected:int = 0;
        private var look:int = 0;
        private var gamepad:Boolean = false;
        private var pending:int = 0;
        private var dirty:Boolean = true;
        private var captureMode:Boolean = false;

        public function IdentityPreviewHost()
        {
            if (stage) {
                onAdded(null);
            } else {
                addEventListener(Event.ADDED_TO_STAGE, onAdded);
            }
        }

        private function onAdded(e:Event):void
        {
            removeEventListener(Event.ADDED_TO_STAGE, onAdded);
            stage.scaleMode = StageScaleMode.SHOW_ALL;
            captureMode = loaderInfo && loaderInfo.parameters && loaderInfo.parameters.capture == "true";

            menu = new OSFIdentityManagerMenu();
            menu.BGSCodeObj = {
                pollState: pollState,
                command: handleCommand,
                orbit: handleOrbit,
                close: handleClose
            };
            addChild(menu);
            menu.onCodeObjCreate();
            addEventListener(Event.ENTER_FRAME, onFrame);
        }

        private function handleOrbit(dx:Number, dy:Number, dz:Number):Boolean
        {
            return true;
        }

        private function handleClose(err:String = null):void
        {
            if (err) trace("[verify] FAIL menu closed with error: " + err);
        }

        // ---- Offline stand-in for ManagerViewModel ----

        private static const PEOPLE:Array = [
            ["#Needs attention"],
            ["Sam Coe", "Weathered Sam can't load", "", 2],
            ["#Nearby"],
            ["Sarah Morgan", "Frontier Sarah", "2 packs", 4],
            ["Andreja", "Lovely Companions", "", 4],
            ["Barrett", "Original look", "", 0],
            ["#Elsewhere"],
            ["Amelia Earhart", "Lovely Companions", "", 4],
            ["Andromeda Kepler", "Lovely Companions", "3 packs", 4],
            ["Autumn MacMillan", "Enhanced Settled Systems Citizens Overhaul", "2 packs", 4],
            ["Betty Howser", "Original look (pack off)", "", 0],
            ["Constellation Field Researcher Ortega", "Lovely Companions", "", 4],
            ["Hadrian", "Lovely Companions", "", 4],
            ["Jessamine Griffin", "Lovely Companions", "", 4],
            ["Lin", "Frontier Crew", "", 4],
            ["Mathis Castillo", "Frontier Crew", "", 4],
            ["Matteo Khatri", "Original look", "", 0],
            ["Noel", "Lovely Companions", "", 4],
            ["Simeon Bankole", "Frontier Crew", "", 4],
            ["Vladimir Sall", "Frontier Crew", "", 4],
            ["Walter Stroud", "Frontier Crew", "", 4]
        ];
        private static const PACKS:Array = [
            ["Frontier Sarah", "2 people", "#1", 4],
            ["Lovely Companions", "6 active \u00B7 1 overridden", "#2", 4],
            ["Weathered Sam", "0 people \u00B7 1 can't load", "#3", 2],
            ["Classic Constellation", "Turned off", "Off", 0]
        ];
        private static const ROWS:int = 17;

        private function get source():Array
        {
            if (currentTab == 1) return PACKS;
            return filter.length ? [PEOPLE[2], PEOPLE[4], PEOPLE[6], PEOPLE[7], PEOPLE[8], PEOPLE[11], PEOPLE[12]] : PEOPLE;
        }

        private function get itemCount():int
        {
            var count:int = 0;
            for each (var row:Array in source) if (row[0].charAt(0) != "#") ++count;
            return count;
        }

        private function rowFor(item:int):Array
        {
            for each (var row:Array in source) if (row[0].charAt(0) != "#" && item-- == 0) return row;
            return source[0];
        }

        private function handleCommand(cmd:String, arg:String = ""):Boolean
        {
            var value:int = int(arg);
            dirty = true;
            switch (cmd) {
                case "toggleTab":
                    value = 1 - currentTab;
                    // fall through
                case "tab":
                    currentTab = value;
                    currentMode = selectedItem = offset = 0;
                    showTech = false;
                    return true;
                case "hoverRow": selectedItem = value; return true;
                case "hoverChoice": choiceSelected = value; return true;
                case "openRow": selectedItem = value; return handleCommand("activate");
                case "scroll":
                    offset = Math.max(0, Math.min(source.length - ROWS, offset + value));
                    return true;
                case "move":
                    if (currentMode == 1) {
                        choiceSelected = Math.max(0, Math.min(choices().length - 1, choiceSelected + value));
                    } else {
                        selectedItem = Math.max(0, Math.min(itemCount - 1, selectedItem + value));
                        var flat:int = source.indexOf(rowFor(selectedItem));
                        offset = Math.max(0, Math.min(flat - 1, Math.max(offset, flat - ROWS + 1)));
                    }
                    return true;
                case "back":
                    if (currentMode == 1) { currentMode = 0; showTech = false; return true; }
                    if (filter.length) { filter = ""; selectedItem = offset = 0; return true; }
                    return false;
                case "clearPackFilter": filter = ""; selectedItem = offset = 0; return true;
                case "toggleTechnical": showTech = !showTech; return true;
                case "activate":
                    if (currentMode == 1) return handleCommand("clickChoice", String(choiceSelected));
                    currentMode = 1;
                    choiceSelected = 0;
                    return true;
                case "clickChoice":
                    choiceSelected = value;
                    var choice:Object = choices()[value];
                    if (choice.isTechnical) { showTech = !showTech; return true; }
                    if (currentTab == 1 && value == 3) {
                        filter = rowFor(selectedItem)[0];
                        currentTab = currentMode = selectedItem = offset = 0;
                        return true;
                    }
                    if (currentTab == 0 && choice.enabled) { look = value; pending = 1; return true; }
                    return false;
            }
            return false;
        }

        private function choice(label:String, sub:String, tag:String = "", kind:int = 4, active:Boolean = false, enabled:Boolean = true, technical:Boolean = false):Object
        {
            return { label: label, sublabel: sub, rightTag: tag, kind: kind, active: active, enabled: enabled, isTechnical: technical };
        }

        private function choices():Array
        {
            var list:Array;
            if (currentTab == 1) {
                list = [
                    choice("Use this pack", "", "On", 1, true),
                    choice("Move up", "Higher packs win conflicts."),
                    choice("Move down", "Higher packs win conflicts."),
                    choice("Show people", "", "7", 5)
                ];
            } else if (rowFor(selectedItem)[0] == "Sam Coe") {
                list = [
                    choice("Weathered Sam", "Needs a face slider mod that isn't installed.", "Can't load", 2, false, false),
                    choice("Frontier Sam", "", "", 1, true),
                    choice("Original look", ""),
                    choice("Automatic", "Uses your pack order.")
                ];
            } else {
                list = [
                    choice("Frontier Sarah", "", "", 1, look == 0),
                    choice("Lovely Companions", "Preset: Sarah Studio V2", "", 4, look == 1),
                    choice("Classic Constellation", "Turn this pack on in Packs first.", "Pack off", 4, false, false),
                    choice("Original look", "", "", 4, look == 3)
                ];
            }
            list.push(choice("Technical details", "", showTech ? "Hide" : "Show", 5, showTech, true, true));
            for (var i:int = 0; i < list.length; ++i) {
                list[i].index = i;
                list[i].selected = i == choiceSelected;
            }
            return list;
        }

        private function pollState(force:Boolean = false):Object
        {
            if (!dirty && !force) return { changed: false, gamepad: gamepad };
            dirty = false;

            var selected:Array = rowFor(selectedItem);
            var sam:Boolean = currentTab == 0 && selected[0] == "Sam Coe";
            var problem:String = sam ? "Needs a face slider mod that isn't installed."
                : (selected[0] == "Weathered Sam" ? "1 look can't load." : "");
            var rows:Array = [];
            var item:int = 0;
            for (var i:int = 0; i < source.length; ++i) {
                var row:Array = source[i];
                var header:Boolean = row[0].charAt(0) == "#";
                if (i >= offset && i < offset + ROWS) {
                    rows.push(header ? { isHeader: true, title: row[0].substr(1) } : {
                        isHeader: false, itemIndex: item, title: row[0], subtitle: row[1], rightTag: row[2],
                        subtitleKind: row[3] == 2 ? 2 : 4, rightTagKind: 5, selected: item == selectedItem,
                        active: currentTab == 1 ? row[3] != 0 : row[3] == 4, needsAttention: row[3] == 2
                    });
                }
                if (!header) ++item;
            }
            var detail:Boolean = currentMode == 1;
            var options:Array = detail ? choices() : [];
            return {
                changed: true, gamepad: gamepad, tab: currentTab, mode: currentMode,
                previousTabKey: "Q", nextTabKey: "T", detailsKey: "B",
                packFilterFriendly: filter, pendingChanges: pending,
                flatTotal: source.length, flatOffset: offset, selectableCount: itemCount, rows: rows,
                emptyTitle: "", emptySubtitle: "",
                backLabel: currentTab == 0 ? "People" : "Packs",
                detailTitle: selected[0],
                detailSubtitle: currentTab == 1 ? "Priority #2 of 4  \u00B7  6 active" : "Nearby",
                attentionBanner: problem, feedbackBanner: "", feedbackError: false,
                choicesHeading: currentTab == 1 ? "Options" : "Look", choiceTotal: options.length, choices: options,
                showTechnical: showTech, technicalRows: !showTech ? [] : [
                    { label: "Failed pack", value: "03_Weathered_Sam" },
                    { label: "Detail", value: "Slider ID is absent from the race and sex chargen descriptor map for this appearance." },
                    { label: "Missing IDs", value: "92, 93, 94, 95, 97, 102 (+6 more)" },
                    { label: "Error code", value: "bone_slider_not_found" },
                    { label: "Failed file", value: "03_Weathered_Sam/Starfield.esm/0029D488.ref -> Weathered_Sam_Final_V3.json" },
                    { label: "Form ID", value: "Starfield.esm:0029D488 (0x0029D488)" },
                    { label: "Editor ID", value: "Companion_SamCoe" },
                    { label: "Traits", value: "Human / Male / Unique" },
                    { label: "Active pack", value: "Frontier Sam" },
                    { label: "Preset file", value: "Frontier Sam/Starfield.esm/0029D488.npc" },
                    { label: "Layers / Parts", value: "CK  \u00B7  0 AVM  \u00B7  8 headparts" },
                    { label: "Runtime state", value: "Ready" }
                ],
                previewState: 3, previewHasNpc: true,
                previewNpcName: currentTab == 1 ? "Sarah Morgan" : selected[0],
                previewLookName: currentTab == 1 ? "Frontier Sarah" : (sam ? "Frontier Sam" : selected[1]),
                previewAvmPending: false
            };
        }

        // Each page waits a few frames so the menu has polled and drawn it.
        private function get pages():Array
        {
            return [
                ["people-list", function():void { handleCommand("hoverRow", "1"); }],
                ["people-attention", function():void { handleCommand("hoverRow", "0"); }],
                ["people-scrolled", function():void { handleCommand("move", "99"); }],
                ["person-detail", function():void { handleCommand("openRow", "1"); handleCommand("clickChoice", "1"); }],
                ["person-detail-tech", function():void {
                    handleCommand("back");
                    handleCommand("openRow", "0");
                    handleCommand("move", "4");
                    handleCommand("activate");
                }],
                ["technical-last", function():void { menu.ProcessUserEvent("Right", true); }],
                ["technical-return", function():void { menu.ProcessUserEvent("Right", true); }],
                ["packs-list", function():void { handleCommand("tab", "1"); }],
                ["pack-detail", function():void { handleCommand("openRow", "1"); }],
                ["people-filtered", function():void { handleCommand("clickChoice", "3"); }],
                ["gamepad", function():void { gamepad = true; handleCommand("openRow", "1"); }]
            ];
        }

        private function visibleText(parent:DisplayObjectContainer):String
        {
            var result:String = "";
            for (var i:int = 0; i < parent.numChildren; ++i) {
                var child:Object = parent.getChildAt(i);
                if (!child.visible) continue;
                if (child is TextField) result += child.text + "|";
                if (child is DisplayObjectContainer) result += visibleText(child as DisplayObjectContainer);
            }
            return result;
        }

        private function onFrame(e:Event):void
        {
            var page:int = int(step / 4);
            var phase:int = step % 4;
            ++step;
            if (page >= pages.length) {
                trace("[verify] PASS");
                removeEventListener(Event.ENTER_FRAME, onFrame);
            } else if (phase == 0) {
                pages[page][1]();
            } else if (phase == 3) {
                var name:String = pages[page][0];
                if (name == "person-detail-tech" || name == "technical-last" || name == "technical-return") {
                    var text:String = visibleText(menu);
                    var first:Boolean = text.indexOf("FAILED PACK|03_Weathered_Sam|DETAIL|Slider ID") >= 0 &&
                        text.indexOf("MISSING IDS|92, 93") >= 0;
                    var last:Boolean = text.indexOf("RUNTIME STATE|Ready|") >= 0;
                    if (first == last || last != (name == "technical-last")) {
                        trace("[verify] FAIL " + name + " " + text);
                        return;
                    }
                }
                if (captureMode) capturePng(name);
                trace("[verify] OK " + pages[page][0]);
            }
        }

        private function capturePng(name:String):void
        {
            var w:int = 1920;
            var h:int = 1080;
            var bmp:BitmapData = new BitmapData(w, h, false, 0x2F3941);
            var m:Matrix = new Matrix();
            m.scale(w / 1920.0, h / 1080.0);
            bmp.draw(this, m, null, null, null, true);
            var png:ByteArray = encodePng(bmp);
            bmp.dispose();
            trace("[preview-png:" + name + "] " + toBase64(png));
        }

        private static var crcTable:Array;
        private static function initCrc():void
        {
            if (crcTable) return;
            crcTable = [];
            for (var n:uint = 0; n < 256; ++n) {
                var c:uint = n;
                for (var k:uint = 0; k < 8; ++k) {
                    c = (c & 1) ? (0xedb88320 ^ (c >>> 1)) : (c >>> 1);
                }
                crcTable[n] = c;
            }
        }

        private static function writeChunk(out:ByteArray, type:String, data:ByteArray):void
        {
            initCrc();
            var len:uint = data ? data.length : 0;
            out.writeUnsignedInt(len);
            var start:uint = out.position;
            out.writeUTFBytes(type);
            if (len > 0) out.writeBytes(data);
            var crc:uint = 0xffffffff;
            for (var i:uint = start; i < out.position; ++i) {
                crc = crcTable[(crc ^ out[i]) & 0xff] ^ (crc >>> 8);
            }
            out.writeUnsignedInt(crc ^ 0xffffffff);
        }

        private static function encodePng(bmp:BitmapData):ByteArray
        {
            var out:ByteArray = new ByteArray();
            out.writeUnsignedInt(0x89504e47);
            out.writeUnsignedInt(0x0d0a1a0a);

            var ihdr:ByteArray = new ByteArray();
            ihdr.writeInt(bmp.width);
            ihdr.writeInt(bmp.height);
            ihdr.writeByte(8);
            ihdr.writeByte(2);
            ihdr.writeByte(0);
            ihdr.writeByte(0);
            ihdr.writeByte(0);
            writeChunk(out, "IHDR", ihdr);

            var raw:ByteArray = new ByteArray();
            var pixels:ByteArray = bmp.getPixels(bmp.rect);
            pixels.position = 0;
            var w:int = bmp.width;
            var h:int = bmp.height;
            for (var y:int = 0; y < h; ++y) {
                raw.writeByte(0);
                for (var x:int = 0; x < w; ++x) {
                    pixels.readUnsignedByte();
                    raw.writeByte(pixels.readUnsignedByte());
                    raw.writeByte(pixels.readUnsignedByte());
                    raw.writeByte(pixels.readUnsignedByte());
                }
            }
            raw.compress();
            writeChunk(out, "IDAT", raw);
            writeChunk(out, "IEND", null);
            return out;
        }

        private static const B64:String = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        private static function toBase64(bytes:ByteArray):String
        {
            var len:uint = bytes.length;
            var chunks:Array = [];
            for (var i:uint = 0; i < len; i += 3) {
                var b0:uint = bytes[i];
                var b1:uint = (i + 1 < len) ? bytes[i + 1] : 0;
                var b2:uint = (i + 2 < len) ? bytes[i + 2] : 0;
                var n:uint = (b0 << 16) | (b1 << 8) | b2;
                chunks.push(
                    B64.charAt((n >>> 18) & 63) +
                    B64.charAt((n >>> 12) & 63) +
                    ((i + 1 < len) ? B64.charAt((n >>> 6) & 63) : "=") +
                    ((i + 2 < len) ? B64.charAt(n & 63) : "=")
                );
            }
            return chunks.join("");
        }
    }
}
"""


def load_builder():
    spec = importlib.util.spec_from_file_location("build_manager_menu", Path(__file__).with_name("build-manager-menu.py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def read_game_fonts():
    """Read fonts_en.swf from the installed game. The fonts stay in build/ and are never packaged."""
    game = Path(os.environ.get("XSE_SF_GAME_PATH") or "C:/Program Files (x86)/Steam/steamapps/common/Starfield")
    archive = game / "Data/Starfield - Interface.ba2"
    if not archive.is_file():
        sys.exit(f"Missing {archive}. Set XSE_SF_GAME_PATH to the Starfield folder.")
    with archive.open("rb") as stream:
        magic, version, kind, count, names = struct.unpack("<4sI4sIQ", stream.read(24))
        if magic != b"BTDX" or kind != b"GNRL" or version not in (1, 2):
            sys.exit(f"Unexpected archive format in {archive}")
        stream.seek(32 if version == 2 else 24)
        records = [struct.unpack("<I4sIIQIII", stream.read(36)) for _ in range(count)]
        stream.seek(names)
        for record in records:
            name = stream.read(struct.unpack("<H", stream.read(2))[0]).replace(b"\\", b"/").lower()
            if name == b"interface/fonts_en.swf":
                break
        else:
            sys.exit("fonts_en.swf is not in the interface archive")
        offset, packed, unpacked = record[4:7]
        stream.seek(offset)
        movie = zlib.decompress(stream.read(packed)) if packed else stream.read(unpacked)

    body = zlib.decompress(movie[8:]) if movie[:3] == b"CWS" else movie[8:]
    offset = (5 + 4 * (body[0] >> 3) + 7) // 8 + 4
    glyphs, fonts = {}, {}
    while offset < len(body):
        code, size = divmod(struct.unpack_from("<H", body, offset)[0], 64)
        offset += 2
        if size == 63:
            size = struct.unpack_from("<I", body, offset)[0]
            offset += 4
        data = body[offset:offset + size]
        offset += size
        if code == 75:  # DefineFont3
            glyphs[struct.unpack_from("<H", data)[0]] = data
        elif code == 76:  # SymbolClass
            cursor = 2
            for _ in range(struct.unpack_from("<H", data)[0]):
                end = data.index(b"\0", cursor + 2)
                fonts[data[cursor + 2:end]] = struct.unpack_from("<H", data, cursor)[0]
                cursor = end + 1
    return {name: glyphs[font_id] for name, font_id in fonts.items() if font_id in glyphs}


def main():
    capture = "--capture" in sys.argv
    large = "--large" in sys.argv
    tools_root = Path(os.environ.get("OSF_SCALEFORM_TOOLS", ROOT.parent / "OSF Settings" / "external"))
    flex = Path(os.environ["OSF_FLEX_ROOT"]) if os.environ.get("OSF_FLEX_ROOT") else tools_root / "flex"
    jdk = Path(os.environ["OSF_JDK_ROOT"]) if os.environ.get("OSF_JDK_ROOT") else tools_root / "temurin8"
    ruffle = tools_root / "ruffle" / "ruffle.exe"

    compiler = flex / "bin/mxmlc.bat"
    player = flex / "frameworks/libs/player/10.3/playerglobal.swc"
    if not all(p.is_file() for p in (compiler, player, jdk / "bin/java.exe", ruffle)):
        sys.exit(f"Missing Flex/JDK/Ruffle under {tools_root}")

    tag_name = "large" if large else "normal"
    out_dir = ROOT / "build" / "preview" / tag_name
    out_dir.mkdir(parents=True, exist_ok=True)
    host_as = out_dir / "IdentityPreviewHost.as"
    host_as.write_text(PREVIEW_HOST_AS, encoding="utf-8")
    host_swf = out_dir / "IdentityPreviewHost.swf"

    subprocess.run(
        [
            str(compiler),
            "-load-config=",
            "-target-player=10.3",
            "-swf-version=12",
            f"-external-library-path+={player}",
            f"-source-path+={SOURCE}",
            f"-source-path+={out_dir}",
            "-use-network=false",
            "-debug=false",
            "-omit-trace-statements=false",
            f"-define=CONFIG::largeText,{'true' if large else 'false'}",
            "-define=CONFIG::previewMode,true",
            f"-output={host_swf}",
            str(host_as),
        ],
        env={**os.environ, "JAVA_HOME": str(jdk)},
        check=True,
    )

    # The same text symbols as the shipped movie, with the fonts embedded because Ruffle has no font library.
    host_swf.write_bytes(load_builder().link_movie(host_swf.read_bytes(), "", read_game_fonts()))

    log_path = out_dir / f"ruffle-{tag_name}.log"
    err_path = out_dir / f"ruffle-{tag_name}-err.log"
    env = {**os.environ, "RUST_LOG": "warn,avm_trace=info"}
    args = [
        str(ruffle),
        f"-Pcapture={'true' if capture else 'false'}",
        "--width", "1280",
        "--height", "720",
        "--storage", "memory",
        "--config", str(out_dir / "config"),
        "--cache-directory", str(out_dir / "ruffle-cache"),
        "--filesystem-access-mode", "allow",
        "--dummy-external-interface",
        "--open-url-mode", "deny",
        "--tcp-connections", "deny",
        str(host_swf),
    ]

    startupinfo = None
    if os.name == "nt":
        startupinfo = subprocess.STARTUPINFO()
        startupinfo.dwFlags |= subprocess.STARTF_USESHOWWINDOW
        startupinfo.wShowWindow = 0  # SW_HIDE (matches PowerShell -WindowStyle Hidden)

    with log_path.open("wb") as out_f, err_path.open("wb") as err_f:
        proc = subprocess.Popen(args, cwd=str(out_dir), env=env, stdout=out_f, stderr=err_f, startupinfo=startupinfo)
        try:
            deadline = time.monotonic() + (60.0 if capture else 25.0)
            while time.monotonic() < deadline:
                time.sleep(0.1)
                out_text = log_path.read_text(encoding="utf-8", errors="replace")
                err_text = err_path.read_text(encoding="utf-8", errors="replace")
                combined = out_text + "\n" + err_text
                if "[verify] PASS" in combined or "[verify] FAIL" in combined or proc.poll() is not None:
                    break
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait(timeout=5)

    combined = log_path.read_text(encoding="utf-8", errors="replace") + "\n" + err_path.read_text(encoding="utf-8", errors="replace")
    for line in re.findall(r"\[verify\][^\r\n]*", combined):
        print(line)

    images = re.findall(r"\[preview-png:([a-z0-9-]+)\]\s+([A-Za-z0-9+/=]+)", combined)
    for name, b64 in images:
        png_path = out_dir / f"{tag_name}-{name}.png"
        png_path.write_bytes(base64.b64decode(b64))
        print(f"[preview] wrote {png_path}")

    if "[verify] PASS" not in combined or "[verify] FAIL" in combined:
        sys.exit(f"Ruffle preview failed or timed out. See {log_path} and {err_path}")
    if capture and not images:
        sys.exit(f"Ruffle preview passed without PNG captures. See {log_path}")


if __name__ == "__main__":
    main()
