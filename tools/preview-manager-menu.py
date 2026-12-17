"""Compile and run an offline Ruffle visual + interaction preview for OSFIdentityManagerMenu."""
from pathlib import Path
import base64
import os
import re
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "scaleform"

PREVIEW_HOST_AS = r"""
package
{
    import flash.display.BitmapData;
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
        private var selectedItem:int = 1;     // Sarah Morgan selected initially
        private var detailPerson:String = "sarah";
        private var showTech:Boolean = false;
        private var choiceSelected:int = 0;
        private var sarahLook:String = "frontier";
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
            if (err) {
                trace("[verify] FAIL menu closed with error: " + err);
            }
        }

        private function handleCommand(cmd:String, arg:String = ""):Boolean
        {
            if (cmd == "tab") {
                currentTab = int(arg);
                currentMode = 0;
                selectedItem = 0;
                showTech = false;
                dirty = true;
                return true;
            }
            if (cmd == "openRow") {
                selectedItem = int(arg);
                currentMode = 1;
                showTech = false;
                choiceSelected = 0;
                if (currentTab == 0) {
                    detailPerson = (selectedItem == 0) ? "sam" : "sarah";
                }
                dirty = true;
                return true;
            }
            if (cmd == "hoverRow") {
                selectedItem = int(arg);
                dirty = true;
                return true;
            }
            if (cmd == "move") {
                var d:int = int(arg);
                if (currentMode == 1) {
                    var maxIdx:int = detailPerson == "sarah" ? 3 : 2;
                    choiceSelected = Math.max(0, Math.min(maxIdx, choiceSelected + d));
                    dirty = true;
                    return true;
                }
            }
            if (cmd == "activate") {
                if (currentMode == 1) {
                    return handleCommand("clickChoice", String(choiceSelected));
                }
            }
            if (cmd == "back") {
                if (currentMode == 1) {
                    currentMode = 0;
                    showTech = false;
                    dirty = true;
                    return true;
                }
                return false;
            }
            if (cmd == "toggleTechnical") {
                showTech = !showTech;
                dirty = true;
                return true;
            }
            if (cmd == "clickChoice") {
                var idx:int = int(arg);
                choiceSelected = idx;
                if (currentTab == 0 && detailPerson == "sarah") {
                    if (idx == 0) sarahLook = "frontier";
                    else if (idx == 1) sarahLook = "lovely";
                    else if (idx == 2) sarahLook = "vanilla";
                    else if (idx == 3) { showTech = !showTech; dirty = true; return true; }
                    pending = (sarahLook == "frontier") ? 0 : 1;
                    dirty = true;
                    return true;
                } else if (currentTab == 0 && detailPerson == "sam") {
                    if (idx == 2) { showTech = !showTech; dirty = true; return true; }
                }
            }
            return false;
        }

        private function pollState(force:Boolean = false):Object
        {
            if (!dirty && !force) {
                return { changed: false, gamepad: false };
            }
            dirty = false;

            var sarahSubtitle:String = sarahLook == "frontier" ? "Frontier Sarah"
                : (sarahLook == "lovely" ? "Lovely Sarah" : "Original look");

            var base:Object = {
                changed: true,
                gamepad: false,
                tab: currentTab,
                mode: currentMode,
                packFilter: "",
                packFilterFriendly: "",
                pendingChanges: pending,
                peopleCount: 10,
                packCount: 4,
                attentionCount: 1,
                flatTotal: currentTab == 0 ? 15 : 4,
                flatOffset: 0,
                selectableCount: currentTab == 0 ? 10 : 4,
                selectedItem: selectedItem,
                emptyTitle: "",
                emptySubtitle: "",
                backLabel: currentTab == 0 ? "People" : "Packs",
                detailTitle: "",
                detailSubtitle: "",
                detailSubtitleKind: 4,
                attentionBanner: "",
                feedbackBanner: "",
                feedbackError: false,
                choicesHeading: "",
                choiceTotal: 0,
                choices: [],
                showTechnical: showTech,
                hasTechnical: true,
                technicalRows: [],
                previewState: 3,
                previewHasNpc: true,
                previewNpcName: (currentMode == 1 && detailPerson == "sam") || (currentMode == 0 && currentTab == 0 && selectedItem == 0) ? "Sam Coe" : "Sarah Morgan",
                previewLookName: (currentMode == 1 && detailPerson == "sam") || (currentMode == 0 && currentTab == 0 && selectedItem == 0) ? "Needs attention" : sarahSubtitle,
                previewAvmPending: false,
                rows: []
            };

            if (currentMode == 0) {
                if (currentTab == 0) {
                    base.rows = [
                        { isHeader: true, title: "Needs attention" },
                        { isHeader: false, itemIndex: 0, title: "Sam Coe", subtitle: "Weathered Sam can't load", rightTag: "", subtitleKind: 2, rightTagKind: 5, selected: selectedItem == 0, active: false, needsAttention: true },
                        { isHeader: true, title: "Nearby" },
                        { isHeader: false, itemIndex: 1, title: "Sarah Morgan", subtitle: sarahSubtitle, rightTag: "2 packs", subtitleKind: 4, rightTagKind: 5, selected: selectedItem == 1, active: sarahLook != "vanilla", needsAttention: false },
                        { isHeader: false, itemIndex: 2, title: "Andreja", subtitle: "Lovely Andreja", rightTag: "", subtitleKind: 4, rightTagKind: 5, selected: selectedItem == 2, active: true, needsAttention: false },
                        { isHeader: false, itemIndex: 3, title: "Barrett", subtitle: "Frontier Barrett", rightTag: "", subtitleKind: 4, rightTagKind: 5, selected: selectedItem == 3, active: true, needsAttention: false },
                        { isHeader: true, title: "Elsewhere" },
                        { isHeader: false, itemIndex: 4, title: "Amelia Earhart", subtitle: "Lovely Amelia", rightTag: "", subtitleKind: 4, rightTagKind: 5, selected: selectedItem == 4, active: true, needsAttention: false },
                        { isHeader: false, itemIndex: 5, title: "Andromeda Kepler", subtitle: "Lovely Andromeda", rightTag: "", subtitleKind: 4, rightTagKind: 5, selected: selectedItem == 5, active: true, needsAttention: false },
                        { isHeader: false, itemIndex: 6, title: "Autumn MacMillan", subtitle: "Lovely Autumn", rightTag: "", subtitleKind: 4, rightTagKind: 5, selected: selectedItem == 6, active: true, needsAttention: false },
                        { isHeader: false, itemIndex: 7, title: "Betty Howser", subtitle: "Lovely Betty", rightTag: "", subtitleKind: 4, rightTagKind: 5, selected: selectedItem == 7, active: true, needsAttention: false },
                        { isHeader: false, itemIndex: 8, title: "Hadrian", subtitle: "Lovely Hadrian", rightTag: "", subtitleKind: 4, rightTagKind: 5, selected: selectedItem == 8, active: true, needsAttention: false }
                    ];
                } else {
                    base.rows = [
                        { isHeader: false, itemIndex: 0, title: "Frontier Sarah", subtitle: "2 people", rightTag: "#1", subtitleKind: 4, rightTagKind: 5, selected: selectedItem == 0, active: true, needsAttention: false },
                        { isHeader: false, itemIndex: 1, title: "Lovely Companions", subtitle: "6 active  \u00B7  1 overridden", rightTag: "#2", subtitleKind: 4, rightTagKind: 5, selected: selectedItem == 1, active: true, needsAttention: false },
                        { isHeader: false, itemIndex: 2, title: "Weathered Sam", subtitle: "0 people  \u00B7  1 needs attention", rightTag: "#3", subtitleKind: 2, rightTagKind: 2, selected: selectedItem == 2, active: true, needsAttention: true },
                        { isHeader: false, itemIndex: 3, title: "Classic Constellation", subtitle: "Turned off", rightTag: "Off", subtitleKind: 4, rightTagKind: 4, selected: selectedItem == 3, active: false, needsAttention: false }
                    ];
                }
            } else if (detailPerson == "sarah") {
                base.detailTitle = "Sarah Morgan";
                base.detailSubtitle = "Nearby";
                base.detailSubtitleKind = 1;
                base.choicesHeading = "CHOOSE A LOOK";
                base.choiceTotal = 4;
                base.choices = [
                    { index: 0, label: "Frontier Sarah", sublabel: "", rightTag: sarahLook == "frontier" ? "Active" : "", kind: sarahLook == "frontier" ? 1 : 4, active: sarahLook == "frontier", enabled: true, selected: choiceSelected == 0, isTechnical: false },
                    { index: 1, label: "Lovely Companions", sublabel: "Preset: Sarah Studio V2", rightTag: sarahLook == "lovely" ? "Active" : "", kind: sarahLook == "lovely" ? 1 : 4, active: sarahLook == "lovely", enabled: true, selected: choiceSelected == 1, isTechnical: false },
                    { index: 2, label: "Original look", sublabel: "Use the character's unmodified appearance", rightTag: sarahLook == "vanilla" ? "Active" : "", kind: sarahLook == "vanilla" ? 1 : 4, active: sarahLook == "vanilla", enabled: true, selected: choiceSelected == 2, isTechnical: false },
                    { index: 3, label: showTech ? "Hide technical details" : "Technical details", sublabel: showTech ? "Collapse IDs and diagnostics" : "Form ID, preset path, and diagnostics", rightTag: showTech ? "HIDE" : "SHOW", kind: 5, active: showTech, enabled: true, selected: choiceSelected == 3, isTechnical: true }
                ];
                if (showTech) {
                    base.technicalRows = [
                        { label: "Form ID", value: "Starfield.esm:00005983 (0x00005983)" },
                        { label: "Editor ID", value: "MQ101SarahMorgan" },
                        { label: "Traits", value: "Human / Female / Unique" },
                        { label: "Pack folder", value: "01_Frontier_Sarah" },
                        { label: "Preset file", value: "01_Frontier_Sarah/Starfield.esm/00005983.json" },
                        { label: "Layers / Parts", value: ".json  \u00B7  5 AVM  \u00B7  6 headparts" },
                        { label: "Runtime state", value: "Ready" }
                    ];
                }
            } else {
                base.detailTitle = "Sam Coe";
                base.detailSubtitle = "Needs attention";
                base.detailSubtitleKind = 2;
                base.attentionBanner = "Needs a face slider mod that isn't installed.";
                base.choicesHeading = "CHOOSE A LOOK";
                base.choiceTotal = 3;
                base.choices = [
                    { index: 0, label: "Weathered Sam", sublabel: "Needs a face slider mod that isn't installed.", rightTag: "Can't load", kind: 2, active: false, enabled: false, selected: choiceSelected == 0, isTechnical: false },
                    { index: 1, label: "Original look", sublabel: "Use the character's unmodified appearance", rightTag: "", kind: 4, active: false, enabled: true, selected: choiceSelected == 1, isTechnical: false },
                    { index: 2, label: showTech ? "Hide technical details" : "Technical details", sublabel: showTech ? "Collapse IDs and diagnostics" : "Form ID, preset path, and diagnostics", rightTag: showTech ? "HIDE" : "SHOW", kind: 5, active: showTech, enabled: true, selected: choiceSelected == 2, isTechnical: true }
                ];
                if (showTech) {
                    base.technicalRows = [
                        { label: "Form ID", value: "Starfield.esm:0029D488 (0x0029D488)" },
                        { label: "Editor ID", value: "MQ101SamCoe" },
                        { label: "Traits", value: "Human / Male / Unique" },
                        { label: "Error code", value: "bone_slider_not_found" },
                        { label: "Missing IDs", value: "92, 93, 94, 95, 97, 102 (+6 more)" },
                        { label: "Detail", value: "ID is absent from the race/sex chargen descriptor map" }
                    ];
                }
            }
            return base;
        }

        private function onFrame(e:Event):void
        {
            ++step;
            if (step == 4) {
                if (captureMode) capturePng("people-list");
                trace("[verify] OK people-list");
                handleCommand("openRow", "1"); // Sarah detail
            } else if (step == 8) {
                if (captureMode) capturePng("person-detail");
                trace("[verify] OK person-detail");
                handleCommand("back", "");
                handleCommand("openRow", "0"); // Sam detail
                handleCommand("move", "2");    // Navigate down onto Technical details via D-pad/arrows
                handleCommand("activate", ""); // Activate Technical details via A/Enter
            } else if (step == 12) {
                if (captureMode) capturePng("person-detail-tech");
                trace("[verify] OK person-detail-tech");
                handleCommand("tab", "1"); // Packs tab
            } else if (step == 16) {
                if (captureMode) capturePng("packs-list");
                trace("[verify] OK packs-list");
                trace("[verify] PASS");
                removeEventListener(Event.ENTER_FRAME, onFrame);
            }
        }

        private function capturePng(name:String):void
        {
            var w:int = 1280;
            var h:int = 720;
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


def main():
    capture = "--capture" in sys.argv
    large = "--large" in sys.argv
    tools_root = Path(os.environ.get("OSF_SCALEFORM_TOOLS", ROOT.parent / "OSF Settings" / "external"))
    flex = tools_root / "flex"
    jdk = tools_root / "temurin8"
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
            "-debug=true",
            f"-define=CONFIG::largeText,{'true' if large else 'false'}",
            "-define=CONFIG::previewMode,true",
            f"-output={host_swf}",
            str(host_as),
        ],
        env={**os.environ, "JAVA_HOME": str(jdk)},
        check=True,
    )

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
