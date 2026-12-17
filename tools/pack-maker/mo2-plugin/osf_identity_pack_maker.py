# OSF Identity Pack Maker — Native Mod Organizer 2 Tool Plugin
# Licensed under GPL-3.0 (see LICENSE.txt).
#
# Install: copy this file into <MO2>\plugins\osf_identity_pack_maker.py
# (optionally alongside OSF-Identity-Pack-Maker.html, or configure its path
# once in MO2 Settings -> Plugins -> OSF Identity Pack Maker).
#
# Opens OSF-Identity-Pack-Maker.html in your browser over a private 127.0.0.1
# ephemeral-port loopback bridge backed directly by MO2's IOrganizer API:
# - Does not lock Mod Organizer 2 while open.
# - Checks required plugins, loose face textures, and active pack conflicts
#   live against your active MO2 profile.
# - Browses exported CharGenMenu presets, active packs, and modded .esm/.esp/.esl
#   plugins directly from MO2's virtual filesystem.
# - Saves packs directly as clean, standalone enabled MO2 mods (preserving
#   meta.ini on updates) and loads OSF Identity.log automatically.

from __future__ import annotations

import base64
import datetime
import hmac
import json
import os
import re
import secrets
import shutil
import threading
import urllib.parse
import webbrowser
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from typing import Any, Callable

try:
    import mobase  # type: ignore
except ImportError:  # pragma: no cover - imported outside MO2 during unit tests
    mobase = None  # type: ignore

_QT_AVAILABLE = False
QCoreApplication = None
QObject = object
QThread = None
Qt = None
pyqtSignal = None
QIcon = None
QFileDialog = None
QMessageBox = None

try:
    from PyQt6.QtCore import QCoreApplication, QObject, QThread, Qt, pyqtSignal  # type: ignore
    from PyQt6.QtGui import QIcon  # type: ignore
    from PyQt6.QtWidgets import QFileDialog, QMessageBox  # type: ignore

    _QT_AVAILABLE = True
    _QUEUED_CONNECTION = Qt.ConnectionType.QueuedConnection
except ImportError:
    try:
        from PyQt5.QtCore import QCoreApplication, QObject, QThread, Qt, pyqtSignal  # type: ignore
        from PyQt5.QtGui import QIcon  # type: ignore
        from PyQt5.QtWidgets import QFileDialog, QMessageBox  # type: ignore

        _QT_AVAILABLE = True
        _QUEUED_CONNECTION = Qt.QueuedConnection
    except ImportError:  # pragma: no cover - pure-Python test environment
        _QUEUED_CONNECTION = None


PLUGIN_NAME = "OSF Identity Pack Maker"
PLUGIN_AUTHOR = "ozooma10"
PLUGIN_VERSION = (1, 0, 0)

MAX_REQUEST_BODY_BYTES = 64 * 1024 * 1024
MAX_PRESET_FILE_BYTES = 32 * 1024 * 1024
MAX_PLUGIN_FILE_BYTES = 64 * 1024 * 1024

WINDOWS_RESERVED_NAMES = frozenset(
    {
        "CON", "PRN", "AUX", "NUL",
        "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7", "COM8", "COM9",
        "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9",
    }
)

OFFICIAL_IMPLICIT_MASTERS = (
    "Starfield.esm",
    "Constellation.esm",
    "OldMars.esm",
    "BlueprintShips-Starfield.esm",
    "SFBGS003.esm",
    "SFBGS004.esm",
    "SFBGS006.esm",
    "SFBGS007.esm",
    "SFBGS008.esm",
    "SFBGS00D.esm",
    "SFBGS050.esm",
    "ShatteredSpace.esm",
)
OFFICIAL_IMPLICIT_FOLDED = frozenset(name.lower() for name in OFFICIAL_IMPLICIT_MASTERS)

_INVALID_NAME_RE = re.compile(r'[<>:"/\\|?*\x00-\x1f\x7f]')
_PLUGIN_EXT_RE = re.compile(r"^[^\\/:|]+\.(esm|esp|esl)$", re.IGNORECASE)
_HEX_FORM_ID_RE = re.compile(r"^[0-9A-Fa-f]{1,8}$")
_PACK_PRESET_REL_RE = re.compile(
    r"^([^/]+\.(?:esm|esp|esl))/([0-9A-Fa-f]{1,8})\.(json|npc|ref)$",
    re.IGNORECASE,
)


# ---------------------------------------------------------------------------
# Pure validation & comparison helpers (parity with C++ & osf-pack-maker.ps1)
# ---------------------------------------------------------------------------

def fold_ascii(text: str) -> str:
    out = []
    for ch in str(text or ""):
        code = ord(ch)
        out.append(chr(code + 32) if 65 <= code <= 90 else ch)
    return "".join(out)


def compare_pack_id_ordinal(left: str, right: str) -> int:
    fl = fold_ascii(left)
    fr = fold_ascii(right)
    if fl != fr:
        return -1 if fl < fr else 1
    if left == right:
        return 0
    return -1 if left < right else 1


def is_safe_pack_name(name: str) -> bool:
    if not isinstance(name, str) or not name or not name.strip():
        return False
    if len(name) > 120:
        return False
    if name in (".", "..") or name.startswith("."):
        return False
    if name.endswith((" ", ".")):
        return False
    if _INVALID_NAME_RE.search(name):
        return False
    stem = name.split(".", 1)[0].upper()
    if stem in WINDOWS_RESERVED_NAMES:
        return False
    return True


def is_plugin_name(name: str) -> bool:
    if not isinstance(name, str) or not name or name.startswith("."):
        return False
    if _INVALID_NAME_RE.search(name):
        return False
    if not _PLUGIN_EXT_RE.match(name):
        return False
    return len(name) > 4


def parse_local_form_id(raw: str) -> int | None:
    s = str(raw or "").strip()
    if not _HEX_FORM_ID_RE.match(s):
        return None
    val = int(s, 16)
    if val <= 0 or val > 0x00FFFFFF:
        return None
    return val


def is_safe_rel_path(rel_path: str) -> bool:
    if not isinstance(rel_path, str) or not rel_path:
        return False
    norm = rel_path.replace("\\", "/")
    if norm.startswith("/") or re.match(r"^[A-Za-z]:", norm):
        return False
    parts = norm.split("/")
    for seg in parts:
        if not seg or seg in (".", ".."):
            return False
        if _INVALID_NAME_RE.search(seg):
            return False
        if seg.split(".", 1)[0].upper() in WINDOWS_RESERVED_NAMES:
            return False
    return True


def assert_under_path(path: Path, allowed_root: Path, label: str = "allowed root") -> Path:
    resolved = path.resolve(strict=False)
    root_resolved = allowed_root.resolve(strict=False)
    try:
        common = os.path.commonpath([str(resolved), str(root_resolved)])
    except ValueError as exc:
        raise ValueError(f"Path is on a different drive than {label}: {resolved}") from exc
    if os.path.normcase(common) != os.path.normcase(str(root_resolved)) or os.path.normcase(
        str(resolved)
    ) == os.path.normcase(str(root_resolved)):
        raise ValueError(f"Refusing path outside {label}: {resolved}")
    return resolved


# ---------------------------------------------------------------------------
# Qt Main-Thread Dispatcher (keeps IOrganizer calls strictly on MO2's UI thread)
# ---------------------------------------------------------------------------

if _QT_AVAILABLE:
    class _QtMainThreadDispatcher(QObject):  # type: ignore[misc]
        _invoke = pyqtSignal(object)

        def __init__(self) -> None:
            super().__init__()
            self._invoke.connect(self._execute, _QUEUED_CONNECTION)

        def _execute(self, payload: tuple[Callable[[], Any], threading.Event, dict[str, Any]]) -> None:
            fn, done_evt, box = payload
            try:
                box["result"] = fn()
            except Exception as exc:  # noqa: BLE001
                box["error"] = exc
            finally:
                done_evt.set()

        def call(self, fn: Callable[[], Any], timeout: float = 15.0) -> Any:
            if QThread.currentThread() == self.thread():
                return fn()
            done = threading.Event()
            box: dict[str, Any] = {}
            self._invoke.emit((fn, done, box))
            if not done.wait(timeout):
                raise TimeoutError("Timed out waiting for Mod Organizer 2 main thread.")
            if "error" in box:
                raise box["error"]
            return box.get("result")
else:  # pragma: no cover - pure-Python fallback
    class _QtMainThreadDispatcher:  # type: ignore[no-redef]
        def call(self, fn: Callable[[], Any], timeout: float = 15.0) -> Any:
            return fn()


# ---------------------------------------------------------------------------
# MO2 IOrganizer Backend Adapter (exact API parity with osf-pack-maker.ps1)
# ---------------------------------------------------------------------------

def _get_plugin_state_values(mobase_mod: Any) -> tuple[int, int]:
    ps = getattr(mobase_mod, "PluginState", None) if mobase_mod is not None else None
    active = getattr(ps, "ACTIVE", getattr(ps, "active", 2))
    inactive = getattr(ps, "INACTIVE", getattr(ps, "inactive", 1))
    return int(active), int(inactive)


def _get_mod_state_active_bit(mobase_mod: Any) -> int:
    ms = getattr(mobase_mod, "ModState", None) if mobase_mod is not None else None
    return int(getattr(ms, "ACTIVE", getattr(ms, "active", 0x2)))


def _default_starfield_docs_dir() -> Path:
    return Path.home() / "Documents" / "My Games" / "Starfield"


def _dir_to_path(value: Any) -> Path | None:
    if value is None:
        return None
    if isinstance(value, (str, Path)):
        s = str(value).strip()
        return Path(s) if s else None
    abs_fn = getattr(value, "absolutePath", None)
    if callable(abs_fn):
        s = str(abs_fn()).strip()
        return Path(s) if s else None
    return None


class MO2BridgeBackend:
    """Bridges OSF Identity Pack Maker HTTP endpoints to MO2's IOrganizer."""

    def __init__(
        self,
        organizer: Any,
        html_path: Path,
        *,
        mobase_module: Any = None,
        run_on_main: Callable[[Callable[[], Any]], Any] | None = None,
        get_setting: Callable[[str, Any], Any] | None = None,
    ) -> None:
        self._organizer = organizer
        self._html_path = Path(html_path)
        self._mobase = mobase_module if mobase_module is not None else mobase
        self._run_on_main = run_on_main or (lambda fn: fn())
        self._get_setting = get_setting or (lambda _key, default: default)

    @property
    def html_path(self) -> Path:
        return self._html_path

    def _setting_bool(self, key: str, default: bool) -> bool:
        val = self._get_setting(key, default)
        if isinstance(val, bool):
            return val
        if isinstance(val, str):
            return val.strip().lower() in ("1", "true", "yes", "on")
        return bool(val) if val is not None else default

    def _game_data_dir(self) -> Path | None:
        game = self._organizer.managedGame() if hasattr(self._organizer, "managedGame") else None
        if game is None or not hasattr(game, "dataDirectory"):
            return None
        return _dir_to_path(game.dataDirectory())

    def _game_docs_dir(self) -> Path:
        game = self._organizer.managedGame() if hasattr(self._organizer, "managedGame") else None
        if game is not None and hasattr(game, "documentsDirectory"):
            p = _dir_to_path(game.documentsDirectory())
            if p is not None:
                return p
        return _default_starfield_docs_dir()

    def _mods_dir(self) -> Path | None:
        if hasattr(self._organizer, "modsPath"):
            return _dir_to_path(self._organizer.modsPath())
        return None

    def _overwrite_dir(self) -> Path | None:
        if hasattr(self._organizer, "overwritePath"):
            return _dir_to_path(self._organizer.overwritePath())
        return None

    def _profile_dir(self) -> Path | None:
        if hasattr(self._organizer, "profilePath"):
            return _dir_to_path(self._organizer.profilePath())
        return None

    def _resolve_virtual_file(self, rel_path: str, data_dir: Path | None) -> Path | None:
        norm = rel_path.replace("\\", "/").lstrip("/")
        if hasattr(self._organizer, "resolvePath"):
            try:
                resolved = str(self._organizer.resolvePath(norm) or "").strip()
                if resolved:
                    p = Path(resolved)
                    if p.is_file():
                        return p
            except Exception:  # noqa: BLE001
                pass
        if data_dir is not None:
            candidate = data_dir / Path(*norm.split("/"))
            try:
                assert_under_path(candidate, data_dir, "Starfield Data")
                if candidate.is_file():
                    return candidate
            except ValueError:
                pass
        return None

    def _active_vfs_roots(self, data_dir: Path | None) -> list[Path]:
        """Returns physical directories representing MO2's VFS in highest-to-lowest priority."""
        roots: list[Path] = []
        overwrite = self._overwrite_dir()
        if overwrite is not None and overwrite.is_dir():
            roots.append(overwrite)

        if hasattr(self._organizer, "modList"):
            mod_list = self._organizer.modList()
            active_bit = _get_mod_state_active_bit(self._mobase)
            ordered: list[str] = []
            if hasattr(mod_list, "allModsByProfilePriority"):
                ordered = list(mod_list.allModsByProfilePriority())
            elif hasattr(mod_list, "allMods"):
                ordered = list(mod_list.allMods())
            # Higher profile priority overrides lower priority, so iterate reversed.
            for mod_name in reversed(ordered):
                try:
                    st = int(mod_list.state(mod_name))
                except Exception:  # noqa: BLE001
                    continue
                if (st & active_bit) == 0:
                    continue
                mod_obj = None
                if hasattr(mod_list, "getMod"):
                    mod_obj = mod_list.getMod(mod_name)
                elif hasattr(self._organizer, "getMod"):
                    mod_obj = self._organizer.getMod(mod_name)
                mod_path = _dir_to_path(mod_obj.absolutePath()) if mod_obj is not None else None
                if mod_path is not None and mod_path.is_dir():
                    roots.append(mod_path)

        if data_dir is not None and data_dir.is_dir():
            roots.append(data_dir)
        return roots

    def _list_virtual_subdir_files(
        self,
        rel_dir: str,
        data_dir: Path | None,
        *,
        recursive: bool,
    ) -> dict[str, tuple[tuple[str, ...], Path]]:
        """Maps folded relative path under rel_dir -> (original path segments, physical Path)."""
        norm_dir = rel_dir.replace("\\", "/").strip("/")
        found: dict[str, tuple[tuple[str, ...], Path]] = {}

        # Primary: MO2 2.4+/2.5 virtualFileTree() when available
        vtree_fn = getattr(self._organizer, "virtualFileTree", None)
        if callable(vtree_fn):
            try:
                vtree = vtree_fn()
                sub = vtree.find(norm_dir) if vtree is not None else None
                if sub is not None and getattr(sub, "isDir", lambda: False)():
                    def _walk(tree_node: Any, prefix_parts: tuple[str, ...]) -> None:
                        for entry in tree_node:
                            ename = str(entry.name())
                            if entry.isDir():
                                if recursive:
                                    _walk(entry, prefix_parts + (ename,))
                            elif entry.isFile():
                                parts = prefix_parts + (ename,)
                                rel_full = f"{norm_dir}/{'/'.join(parts)}"
                                phys = self._resolve_virtual_file(rel_full, data_dir)
                                if phys is not None:
                                    key = fold_ascii("/".join(parts))
                                    if key not in found:
                                        found[key] = (parts, phys)

                    _walk(sub, ())
                    return found
            except Exception:  # noqa: BLE001
                pass

        # Fallback: scan Overwrite -> active mods (highest priority first) -> game Data
        rel_segments = norm_dir.split("/") if norm_dir else []
        for root in self._active_vfs_roots(data_dir):
            base = root.joinpath(*rel_segments)
            if not base.is_dir():
                continue
            if recursive:
                for dirpath, _dirnames, filenames in os.walk(base):
                    dp = Path(dirpath)
                    rel_parent = dp.relative_to(base)
                    parent_parts = () if str(rel_parent) == "." else rel_parent.parts
                    for fname in filenames:
                        parts = parent_parts + (fname,)
                        key = fold_ascii("/".join(parts))
                        if key not in found:
                            found[key] = (parts, dp / fname)
            else:
                try:
                    for child in base.iterdir():
                        if not child.is_file():
                            continue
                        parts = (child.name,)
                        key = fold_ascii(child.name)
                        if key not in found:
                            found[key] = (parts, child)
                except OSError:
                    continue
        return found

    def _build_snapshot_on_main(self) -> dict[str, Any]:
        data_dir = self._game_data_dir()
        docs_dir = self._game_docs_dir()
        profile_dir = self._profile_dir()
        plugins_txt_path = (profile_dir / "plugins.txt") if profile_dir is not None else None
        plugins_txt_found = bool(plugins_txt_path is not None and plugins_txt_path.is_file())

        # 1. Active & inactive plugins from MO2 IPluginList
        active_val, inactive_val = _get_plugin_state_values(self._mobase)
        plugin_status_by_key: dict[str, str] = {}
        plugin_canonical_name: dict[str, str] = {}
        plugin_file_paths: dict[str, Path] = {}
        modded_plugins: list[dict[str, Any]] = []
        enabled_count = 0
        disabled_count = 0

        plugin_list = self._organizer.pluginList() if hasattr(self._organizer, "pluginList") else None
        listed_names = list(plugin_list.pluginNames()) if plugin_list is not None else []
        seen_folded: set[str] = set()

        for p_name in sorted(listed_names, key=lambda s: s.lower()):
            if not is_plugin_name(p_name):
                continue
            key = fold_ascii(p_name)
            if key in seen_folded:
                continue
            try:
                st = int(plugin_list.state(p_name))
            except Exception:  # noqa: BLE001
                continue
            if st == active_val:
                status = "enabled"
            elif st == inactive_val:
                status = "disabled"
            else:
                continue
            seen_folded.add(key)
            plugin_status_by_key[key] = status
            plugin_canonical_name[key] = p_name
            if status == "enabled":
                enabled_count += 1
            else:
                disabled_count += 1

            phys = self._resolve_virtual_file(p_name, data_dir)
            if phys is not None:
                plugin_file_paths[key] = phys

            if key not in OFFICIAL_IMPLICIT_FOLDED:
                stem = Path(p_name).stem
                has_strings = self._resolve_virtual_file(f"Strings/{stem}_en.strings", data_dir) is not None
                size_bytes = phys.stat().st_size if phys is not None else 0
                modded_plugins.append(
                    {
                        "name": p_name,
                        "status": status,
                        "sizeBytes": int(size_bytes),
                        "hasStrings": bool(has_strings),
                    }
                )

        # Ensure implicit official masters present in Data\ are recognized as enabled
        for official in OFFICIAL_IMPLICIT_MASTERS:
            key = fold_ascii(official)
            if key in seen_folded:
                continue
            phys = self._resolve_virtual_file(official, data_dir)
            if phys is not None:
                seen_folded.add(key)
                plugin_status_by_key[key] = "enabled"
                plugin_canonical_name[key] = official
                plugin_file_paths[key] = phys
                enabled_count += 1

        # 2. SFSE plugin presence
        osf_installed = self._resolve_virtual_file("SFSE/Plugins/OSF Identity.dll", data_dir) is not None
        chargen_installed = (
            self._resolve_virtual_file("SFSE/Plugins/sfee.dll", data_dir) is not None
            or self._resolve_virtual_file("SFSE/Plugins/CharGenMenu.dll", data_dir) is not None
        )

        # 3. Active packs in virtual SFSE/Plugins/OSF/Identity/Packs/<Pack>/<Plugin>/<Hex>.<json|npc|ref>
        pack_files_map = self._list_virtual_subdir_files(
            "SFSE/Plugins/OSF/Identity/Packs",
            data_dir,
            recursive=True,
        )
        packs_by_name: dict[str, list[dict[str, str]]] = {}
        pack_file_lookup: dict[tuple[str, str, str], Path] = {}
        active_targets_map: dict[str, list[str]] = {}

        for parts, phys in sorted(pack_files_map.values(), key=lambda item: "/".join(item[0]).lower()):
            if len(parts) != 3:
                continue
            pack_id, plugin_dir_name, fname = parts
            if not is_safe_pack_name(pack_id) or not is_plugin_name(plugin_dir_name):
                continue
            ext = Path(fname).suffix.lower()
            if ext not in (".json", ".npc", ".ref"):
                continue
            fid = parse_local_form_id(Path(fname).stem)
            if fid is None:
                continue
            hex_id = f"{fid:08X}"
            t_key = f"{fold_ascii(plugin_dir_name)}:{hex_id}"
            packs_for_target = active_targets_map.setdefault(t_key, [])
            if pack_id not in packs_for_target:
                packs_for_target.append(pack_id)
            packs_by_name.setdefault(pack_id, []).append(
                {
                    "plugin": plugin_dir_name,
                    "localFormId": hex_id,
                    "fileName": fname,
                }
            )
            pack_file_lookup[(pack_id, fold_ascii(plugin_dir_name), fold_ascii(fname))] = phys

        active_packs = [
            {
                "packName": pack_name,
                "presetCount": len(files),
                "files": files,
            }
            for pack_name, files in sorted(packs_by_name.items(), key=lambda kv: (fold_ascii(kv[0]), kv[0]))
        ]

        # 4. CharGenMenu Presets (MO2 VFS + Documents\My Games\Starfield\Data\...)
        preset_entries: list[tuple[float, dict[str, Any]]] = []
        preset_file_lookup: dict[tuple[str, str], Path] = {}

        vfs_presets = self._list_virtual_subdir_files(
            "SFSE/Plugins/Chargen/Presets",
            data_dir,
            recursive=True,
        )
        seen_preset_realpaths: set[str] = set()
        for parts, phys in vfs_presets.values():
            rel_name = "/".join(parts)
            if Path(rel_name).suffix.lower() not in (".json", ".npc"):
                continue
            try:
                st_info = phys.stat()
            except OSError:
                continue
            seen_preset_realpaths.add(os.path.normcase(str(phys.resolve(strict=False))))
            preset_file_lookup[("data", fold_ascii(rel_name))] = phys
            preset_entries.append(
                (
                    st_info.st_mtime,
                    {
                        "name": rel_name,
                        "relPath": rel_name,
                        "source": "data",
                        "sourceLabel": "Active MO2 VFS",
                        "sizeBytes": int(st_info.st_size),
                        "modified": datetime.datetime.fromtimestamp(st_info.st_mtime).strftime("%Y-%m-%d %H:%M"),
                    },
                )
            )

        docs_presets_dir = docs_dir / "Data" / "SFSE" / "Plugins" / "Chargen" / "Presets"
        if docs_presets_dir.is_dir():
            for child in docs_presets_dir.rglob("*"):
                if not child.is_file() or child.suffix.lower() not in (".json", ".npc"):
                    continue
                norm_real = os.path.normcase(str(child.resolve(strict=False)))
                if norm_real in seen_preset_realpaths:
                    continue
                try:
                    st_info = child.stat()
                except OSError:
                    continue
                rel_name = child.relative_to(docs_presets_dir).as_posix()
                preset_file_lookup[("docs", fold_ascii(rel_name))] = child
                preset_entries.append(
                    (
                        st_info.st_mtime,
                        {
                            "name": rel_name,
                            "relPath": rel_name,
                            "source": "docs",
                            "sourceLabel": "Documents (My Games)",
                            "sizeBytes": int(st_info.st_size),
                            "modified": datetime.datetime.fromtimestamp(st_info.st_mtime).strftime("%Y-%m-%d %H:%M"),
                        },
                    )
                )

        preset_entries.sort(key=lambda item: (-item[0], item[1]["name"].lower()))
        presets = [item[1] for item in preset_entries]

        # 5. OSF Identity.log location
        log_candidates = [
            docs_dir / "SFSE" / "Logs" / "OSF Identity.log",
            _default_starfield_docs_dir() / "SFSE" / "Logs" / "OSF Identity.log",
        ]
        vfs_log = self._resolve_virtual_file("SFSE/Logs/OSF Identity.log", data_dir)
        if vfs_log is not None:
            log_candidates.append(vfs_log)
        log_path = log_candidates[0]
        for cand in log_candidates:
            if cand.is_file():
                log_path = cand
                break

        return {
            "dataDir": str(data_dir) if data_dir is not None else "",
            "pluginsTxtPath": str(plugins_txt_path) if plugins_txt_path is not None else "",
            "pluginsTxtFound": plugins_txt_found or len(listed_names) > 0,
            "logPath": str(log_path),
            "logAvailable": log_path.is_file(),
            "osfIdentityInstalled": osf_installed,
            "charGenMenuInstalled": chargen_installed,
            "enabledPluginCount": enabled_count,
            "disabledPluginCount": disabled_count,
            "pluginStatusByKey": plugin_status_by_key,
            "pluginFilePaths": plugin_file_lookup_copy(plugin_file_paths),
            "moddedPlugins": modded_plugins,
            "activePacks": active_packs,
            "activeTargetsMap": active_targets_map,
            "packFileLookup": pack_file_lookup,
            "presets": presets,
            "presetFileLookup": preset_file_lookup,
            "saveAsMo2Mod": self._setting_bool("save-as-mo2-mod", True),
        }

    def get_snapshot(self) -> dict[str, Any]:
        return self._run_on_main(self._build_snapshot_on_main)

    def get_status(self) -> dict[str, Any]:
        snap = self.get_snapshot()
        return {
            "ok": True,
            "usvfsDetected": False,
            "nativeMo2Plugin": True,
            "saveAsMo2Mod": snap["saveAsMo2Mod"],
            "modeLabel": "MO2 Native Plugin Connected",
            "gameDataPath": snap["dataDir"],
            "pluginsTxtPath": snap["pluginsTxtPath"],
            "pluginsTxtFound": snap["pluginsTxtFound"],
            "osfIdentityInstalled": snap["osfIdentityInstalled"],
            "charGenMenuInstalled": snap["charGenMenuInstalled"],
            "enabledPluginCount": snap["enabledPluginCount"],
            "disabledPluginCount": snap["disabledPluginCount"],
            "moddedPlugins": snap["moddedPlugins"],
            "activePacks": snap["activePacks"],
            "charGenPresetCount": len(snap["presets"]),
            "logAvailable": snap["logAvailable"],
        }

    def check_assets(self, payload: dict[str, Any]) -> dict[str, Any]:
        def _run() -> dict[str, Any]:
            snap = self._build_snapshot_on_main()
            data_dir = Path(snap["dataDir"]) if snap["dataDir"] else None

            plugin_results = []
            for p in payload.get("plugins") or []:
                p_str = str(p)
                if not is_plugin_name(p_str):
                    continue
                status = snap["pluginStatusByKey"].get(fold_ascii(p_str), "missing")
                plugin_results.append({"plugin": p_str, "status": status})

            texture_results = []
            for tex in payload.get("textures") or []:
                raw_tex = str(tex)
                norm_tex = raw_tex.replace("\\", "/").lstrip("/")
                folded = fold_ascii(norm_tex)
                found = False
                if (
                    is_safe_rel_path(norm_tex)
                    and folded.startswith("textures/")
                    and folded.endswith(".dds")
                ):
                    found = self._resolve_virtual_file(norm_tex, data_dir) is not None
                texture_results.append(
                    {
                        "texture": raw_tex,
                        "status": "found_loose" if found else "not_found_loose",
                    }
                )

            pack_name = str(payload.get("packName") or "")
            target_results = []
            for t in payload.get("targets") or []:
                if not isinstance(t, dict):
                    continue
                tp = str(t.get("plugin") or "")
                tid = parse_local_form_id(str(t.get("localFormId") or ""))
                if not is_plugin_name(tp) or tid is None:
                    continue
                hex_id = f"{tid:08X}"
                t_key = f"{fold_ascii(tp)}:{hex_id}"
                other_packs = [
                    ap
                    for ap in snap["activeTargetsMap"].get(t_key, [])
                    if not pack_name or ap != pack_name
                ]
                shadowed_by = ""
                beats: list[str] = []
                if other_packs:
                    other_packs.sort(key=lambda s: (fold_ascii(s), s))
                    if pack_name:
                        for op in other_packs:
                            if compare_pack_id_ordinal(op, pack_name) < 0:
                                if not shadowed_by:
                                    shadowed_by = op
                            else:
                                beats.append(op)
                    else:
                        shadowed_by = other_packs[0]
                target_results.append(
                    {
                        "targetKey": t_key,
                        "plugin": tp,
                        "localFormId": hex_id,
                        "conflictPacks": other_packs,
                        "shadowedBy": shadowed_by,
                        "beatsPacks": beats,
                    }
                )

            return {
                "ok": True,
                "plugins": plugin_results,
                "textures": texture_results,
                "targets": target_results,
            }

        return self._run_on_main(_run)

    def list_presets(self) -> dict[str, Any]:
        snap = self.get_snapshot()
        return {"ok": True, "presets": snap["presets"]}

    def read_preset_file(self, source: str, name: str) -> tuple[int, bytes | dict[str, Any]]:
        norm_name = str(name or "").replace("\\", "/")
        if not is_safe_rel_path(norm_name):
            return 400, {"ok": False, "error": "Invalid preset filename."}
        if Path(norm_name).suffix.lower() not in (".json", ".npc"):
            return 400, {"ok": False, "error": "Only .json and .npc presets may be read."}
        src_key = "docs" if source == "docs" else "data"
        snap = self.get_snapshot()
        phys = snap["presetFileLookup"].get((src_key, fold_ascii(norm_name)))
        if phys is None or not phys.is_file():
            return 404, {"ok": False, "error": "Preset file not found."}
        if phys.stat().st_size > MAX_PRESET_FILE_BYTES:
            return 413, {"ok": False, "error": "Preset file exceeds 32 MiB limit."}
        return 200, phys.read_bytes()

    def read_pack_file(self, pack: str, plugin: str, file_name: str) -> tuple[int, bytes | dict[str, Any]]:
        if (
            not is_safe_pack_name(pack)
            or not is_plugin_name(plugin)
            or not re.match(r"^[0-9A-Fa-f]{1,8}\.(json|npc|ref)$", file_name or "", re.IGNORECASE)
        ):
            return 400, {"ok": False, "error": "Invalid pack preset path."}
        snap = self.get_snapshot()
        phys = snap["packFileLookup"].get((pack, fold_ascii(plugin), fold_ascii(file_name)))
        if phys is None or not phys.is_file():
            return 404, {"ok": False, "error": "Pack preset file not found."}
        if phys.stat().st_size > MAX_PRESET_FILE_BYTES:
            return 413, {"ok": False, "error": "Preset file exceeds 32 MiB limit."}
        return 200, phys.read_bytes()

    def read_plugin_file(self, name: str, *, strings: bool = False) -> tuple[int, bytes | dict[str, Any]]:
        if not is_plugin_name(name):
            return 400, {"ok": False, "error": "Invalid plugin filename."}

        def _resolve() -> Path | None:
            data_dir = self._game_data_dir()
            if strings:
                stem = Path(name).stem
                return self._resolve_virtual_file(f"Strings/{stem}_en.strings", data_dir)
            return self._resolve_virtual_file(name, data_dir)

        phys = self._run_on_main(_resolve)
        if phys is None or not phys.is_file():
            return 404, {"ok": False, "error": "Strings file not found." if strings else "Plugin file not found in MO2."}
        if phys.stat().st_size > MAX_PLUGIN_FILE_BYTES:
            return 413, {"ok": False, "error": "Plugin exceeds 64 MiB browser scan limit."}
        return 200, phys.read_bytes()

    def read_log(self) -> tuple[int, dict[str, Any]]:
        snap = self.get_snapshot()
        log_path = Path(snap["logPath"])
        if not log_path.is_file():
            return 404, {"ok": False, "error": f"OSF Identity.log not found at {log_path}."}
        text = log_path.read_text(encoding="utf-8", errors="replace")
        return 200, {"ok": True, "path": str(log_path), "name": log_path.name, "text": text}

    def save_pack(self, payload: dict[str, Any]) -> tuple[int, dict[str, Any]]:
        pack_name = str(payload.get("packName") or "")
        overwrite = bool(payload.get("overwrite"))
        raw_files = payload.get("files")
        if not is_safe_pack_name(pack_name):
            return 400, {"ok": False, "error": f"Invalid pack folder name: {pack_name}"}
        if not isinstance(raw_files, list) or len(raw_files) == 0:
            return 400, {"ok": False, "error": "Pack has no files to save."}

        # Validate every entry BEFORE touching disk or MO2
        validated_entries: list[tuple[str, bytes]] = []
        for item in raw_files:
            if not isinstance(item, dict):
                return 400, {"ok": False, "error": "Malformed file entry."}
            rel_path = str(item.get("relPath") or "").replace("\\", "/").lstrip("/")
            if not is_safe_rel_path(rel_path):
                return 400, {"ok": False, "error": f"Unsafe file path: {rel_path}"}
            is_readme = rel_path == "README.txt"
            m = _PACK_PRESET_REL_RE.match(rel_path)
            is_preset = bool(
                m is not None
                and is_plugin_name(m.group(1))
                and parse_local_form_id(m.group(2)) is not None
            )
            if not is_readme and not is_preset:
                return 400, {"ok": False, "error": f"Disallowed pack entry: {rel_path}"}
            try:
                raw_bytes = base64.b64decode(str(item.get("base64") or ""), validate=True)
            except Exception:  # noqa: BLE001
                return 400, {"ok": False, "error": f"Invalid base64 payload for: {rel_path}"}
            if len(raw_bytes) == 0 or len(raw_bytes) > MAX_PRESET_FILE_BYTES:
                return 400, {"ok": False, "error": f"Invalid file size for: {rel_path}"}
            validated_entries.append((rel_path, raw_bytes))

        def _commit_on_main() -> tuple[int, dict[str, Any]]:
            save_as_mod = self._setting_bool("save-as-mo2-mod", True)
            auto_enable = self._setting_bool("auto-enable-saved-mod", True)
            mods_root = self._mods_dir()
            overwrite_root = self._overwrite_dir()

            if save_as_mod and mods_root is not None:
                mods_root.mkdir(parents=True, exist_ok=True)
                mod_list = self._organizer.modList() if hasattr(self._organizer, "modList") else None
                existing_mod = mod_list.getMod(pack_name) if (mod_list is not None and hasattr(mod_list, "getMod")) else None
                mod_dir = (
                    _dir_to_path(existing_mod.absolutePath())
                    if existing_mod is not None
                    else (mods_root / pack_name)
                )
                assert mod_dir is not None
                assert_under_path(mod_dir, mods_root, "MO2 mods directory")
                pack_dest_dir = mod_dir / "SFSE" / "Plugins" / "OSF" / "Identity" / "Packs" / pack_name
                assert_under_path(pack_dest_dir, mod_dir, "target MO2 mod directory")

                if (existing_mod is not None or mod_dir.exists()) and not overwrite:
                    return 409, {
                        "ok": False,
                        "alreadyExists": True,
                        "error": f"MO2 mod '{pack_name}' already exists. Confirm overwrite to replace its pack files.",
                    }

                mod_dir.mkdir(parents=True, exist_ok=True)
                meta_ini = mod_dir / "meta.ini"
                if not meta_ini.exists():
                    meta_ini.write_text(
                        "[General]\nmodid=0\nversion=\nnewestVersion=\ncategory=0\ninstallationFile=\n",
                        encoding="utf-8",
                    )

                if pack_dest_dir.exists():
                    shutil.rmtree(pack_dest_dir)
                pack_dest_dir.mkdir(parents=True, exist_ok=True)

                for rel_path, raw_bytes in validated_entries:
                    dest_file = pack_dest_dir.joinpath(*rel_path.split("/"))
                    assert_under_path(dest_file, pack_dest_dir, "target pack directory")
                    dest_file.parent.mkdir(parents=True, exist_ok=True)
                    dest_file.write_bytes(raw_bytes)

                # Refresh MO2 so the new/updated mod appears cleanly without locking or modal prompts
                if existing_mod is not None and hasattr(self._organizer, "modDataChanged"):
                    try:
                        self._organizer.modDataChanged(existing_mod)
                    except Exception:  # noqa: BLE001
                        pass
                if hasattr(self._organizer, "refresh"):
                    try:
                        self._organizer.refresh()
                    except Exception:  # noqa: BLE001
                        pass
                elif hasattr(self._organizer, "refreshModList"):
                    try:
                        self._organizer.refreshModList()
                    except Exception:  # noqa: BLE001
                        pass

                enabled_now = False
                if auto_enable and mod_list is not None and hasattr(mod_list, "setActive"):
                    try:
                        mod_list.setActive(pack_name, True)
                        enabled_now = True
                        if hasattr(self._organizer, "refresh"):
                            self._organizer.refresh()
                    except Exception:  # noqa: BLE001
                        pass

                return 200, {
                    "ok": True,
                    "packName": pack_name,
                    "destDir": str(pack_dest_dir),
                    "fileCount": len(validated_entries),
                    "mo2ModCreated": True,
                    "mo2ModName": pack_name,
                    "mo2ModEnabled": enabled_now,
                }

            # Overwrite fallback when save-as-mo2-mod is disabled
            if overwrite_root is None:
                return 400, {"ok": False, "error": "MO2 Overwrite directory is not available."}
            packs_root = overwrite_root / "SFSE" / "Plugins" / "OSF" / "Identity" / "Packs"
            packs_root.mkdir(parents=True, exist_ok=True)
            pack_dest_dir = packs_root / pack_name
            assert_under_path(pack_dest_dir, packs_root, "MO2 Overwrite packs")
            if pack_dest_dir.exists() and not overwrite:
                return 409, {
                    "ok": False,
                    "alreadyExists": True,
                    "error": f"Pack folder '{pack_name}' already exists in MO2 Overwrite. Confirm overwrite to replace it.",
                }
            if pack_dest_dir.exists():
                shutil.rmtree(pack_dest_dir)
            pack_dest_dir.mkdir(parents=True, exist_ok=True)
            for rel_path, raw_bytes in validated_entries:
                dest_file = pack_dest_dir.joinpath(*rel_path.split("/"))
                assert_under_path(dest_file, pack_dest_dir, "target pack directory")
                dest_file.parent.mkdir(parents=True, exist_ok=True)
                dest_file.write_bytes(raw_bytes)
            if hasattr(self._organizer, "refresh"):
                try:
                    self._organizer.refresh()
                except Exception:  # noqa: BLE001
                    pass
            return 200, {
                "ok": True,
                "packName": pack_name,
                "destDir": str(pack_dest_dir),
                "fileCount": len(validated_entries),
                "mo2ModCreated": False,
            }

        return self._run_on_main(_commit_on_main)


def plugin_file_lookup_copy(mapping: dict[str, Path]) -> dict[str, Path]:
    return dict(mapping)


# ---------------------------------------------------------------------------
# Authenticated Loopback HTTP/1.1 Server
# ---------------------------------------------------------------------------

class MO2BridgeServer:
    """Private 127.0.0.1 ephemeral-port HTTP server serving Pack Maker + /api/*."""

    def __init__(self, backend: MO2BridgeBackend, port: int = 0) -> None:
        self._backend = backend
        self._token = secrets.token_hex(16)
        self._port_requested = int(port)
        self._httpd: ThreadingHTTPServer | None = None
        self._thread: threading.Thread | None = None
        self._stopped_event = threading.Event()

    @property
    def token(self) -> str:
        return self._token

    @property
    def port(self) -> int:
        if self._httpd is None:
            return 0
        return int(self._httpd.server_address[1])

    @property
    def url(self) -> str:
        return f"http://127.0.0.1:{self.port}/?token={self._token}"

    @property
    def is_running(self) -> bool:
        return self._httpd is not None and not self._stopped_event.is_set()

    def start(self) -> str:
        if self.is_running:
            return self.url

        backend = self._backend
        session_token = self._token
        bridge_ref = self

        class _Handler(BaseHTTPRequestHandler):
            protocol_version = "HTTP/1.1"

            def log_message(self, format: str, *args: Any) -> None:  # noqa: A002
                return

            def _allowed_origins(self) -> tuple[str, str]:
                p = bridge_ref.port
                return (f"http://127.0.0.1:{p}", f"http://localhost:{p}")

            def _check_origin(self) -> bool:
                origin = self.headers.get("Origin")
                if not origin:
                    return True
                return origin.lower() in self._allowed_origins()

            def _send_bytes(self, status: int, content_type: str, body: bytes) -> None:
                self.send_response(status)
                self.send_header("Content-Type", content_type)
                self.send_header("Content-Length", str(len(body)))
                self.send_header("Cache-Control", "no-store")
                self.send_header("X-Content-Type-Options", "nosniff")
                self.send_header("Connection", "close")
                self.end_headers()
                if body:
                    self.wfile.write(body)

            def _send_json(self, status: int, payload: dict[str, Any]) -> None:
                raw = json.dumps(payload, separators=(",", ":"), ensure_ascii=False).encode("utf-8")
                self._send_bytes(status, "application/json; charset=utf-8", raw)

            def _check_token(self) -> bool:
                hdr = self.headers.get("X-OSF-Token", "")
                return hmac.compare_digest(hdr, session_token)

            def _read_json_body(self) -> tuple[int, dict[str, Any] | None]:
                raw_len = self.headers.get("Content-Length", "0")
                try:
                    length = int(raw_len)
                except ValueError:
                    return 400, None
                if length < 0 or length > MAX_REQUEST_BODY_BYTES:
                    return 413, None
                raw = self.rfile.read(length) if length > 0 else b""
                if not raw:
                    return 200, {}
                try:
                    parsed = json.loads(raw.decode("utf-8"))
                except Exception:  # noqa: BLE001
                    return 400, None
                if not isinstance(parsed, dict):
                    return 400, None
                return 200, parsed

            def do_GET(self) -> None:  # noqa: N802
                if not self._check_origin():
                    self._send_json(403, {"ok": False, "error": "Cross-origin request rejected."})
                    return

                parsed = urllib.parse.urlsplit(self.path)
                req_path = parsed.path
                query = dict(urllib.parse.parse_qsl(parsed.query, keep_blank_values=True))

                if req_path in ("/", "/index.html", "/OSF-Identity-Pack-Maker.html"):
                    try:
                        html_bytes = backend.html_path.read_bytes()
                    except OSError as exc:
                        self._send_json(500, {"ok": False, "error": f"Could not read Pack Maker HTML: {exc}"})
                        return
                    self._send_bytes(200, "text/html; charset=utf-8", html_bytes)
                    return

                if req_path == "/favicon.ico":
                    self._send_bytes(204, "image/x-icon", b"")
                    return

                if not req_path.startswith("/api/"):
                    self._send_json(404, {"ok": False, "error": "Unknown route."})
                    return

                if not self._check_token():
                    self._send_json(403, {"ok": False, "error": "Invalid or missing session token."})
                    return

                try:
                    if req_path == "/api/status":
                        self._send_json(200, backend.get_status())
                    elif req_path == "/api/presets":
                        self._send_json(200, backend.list_presets())
                    elif req_path == "/api/preset-file":
                        code, data = backend.read_preset_file(query.get("source", "data"), query.get("name", ""))
                        if isinstance(data, bytes):
                            self._send_bytes(code, "application/octet-stream", data)
                        else:
                            self._send_json(code, data)
                    elif req_path == "/api/pack-file":
                        code, data = backend.read_pack_file(
                            query.get("pack", ""),
                            query.get("plugin", ""),
                            query.get("file", ""),
                        )
                        if isinstance(data, bytes):
                            self._send_bytes(code, "application/octet-stream", data)
                        else:
                            self._send_json(code, data)
                    elif req_path == "/api/plugin-file":
                        code, data = backend.read_plugin_file(query.get("name", ""), strings=False)
                        if isinstance(data, bytes):
                            self._send_bytes(code, "application/octet-stream", data)
                        else:
                            self._send_json(code, data)
                    elif req_path == "/api/plugin-strings":
                        code, data = backend.read_plugin_file(query.get("name", ""), strings=True)
                        if isinstance(data, bytes):
                            self._send_bytes(code, "application/octet-stream", data)
                        else:
                            self._send_json(code, data)
                    elif req_path == "/api/log":
                        code, data = backend.read_log()
                        self._send_json(code, data)
                    else:
                        self._send_json(404, {"ok": False, "error": f"Unknown API endpoint: GET {req_path}"})
                except Exception as exc:  # noqa: BLE001
                    self._send_json(500, {"ok": False, "error": str(exc)})

            def do_POST(self) -> None:  # noqa: N802
                if not self._check_origin():
                    self._send_json(403, {"ok": False, "error": "Cross-origin request rejected."})
                    return

                parsed = urllib.parse.urlsplit(self.path)
                req_path = parsed.path

                if not req_path.startswith("/api/"):
                    self._send_json(404, {"ok": False, "error": "Unknown route."})
                    return

                if not self._check_token():
                    self._send_json(403, {"ok": False, "error": "Invalid or missing session token."})
                    return

                if req_path == "/api/shutdown":
                    self._send_json(200, {"ok": True, "message": "Bridge shutting down."})
                    threading.Thread(target=bridge_ref.stop, daemon=True).start()
                    return

                status, payload = self._read_json_body()
                if payload is None:
                    self._send_json(status, {"ok": False, "error": "Invalid JSON request body."})
                    return

                try:
                    if req_path == "/api/check-assets":
                        self._send_json(200, backend.check_assets(payload))
                    elif req_path == "/api/save-pack":
                        code, data = backend.save_pack(payload)
                        self._send_json(code, data)
                    else:
                        self._send_json(404, {"ok": False, "error": f"Unknown API endpoint: POST {req_path}"})
                except Exception as exc:  # noqa: BLE001
                    self._send_json(500, {"ok": False, "error": str(exc)})

        self._stopped_event.clear()
        self._httpd = ThreadingHTTPServer(("127.0.0.1", self._port_requested), _Handler)
        self._httpd.daemon_threads = True
        self._thread = threading.Thread(target=self._serve_loop, name="OSFIdentityPackMakerBridge", daemon=True)
        self._thread.start()
        return self.url

    def _serve_loop(self) -> None:
        try:
            if self._httpd is not None:
                self._httpd.serve_forever(poll_interval=0.2)
        finally:
            self._stopped_event.set()

    def stop(self) -> None:
        httpd = self._httpd
        self._httpd = None
        if httpd is not None:
            try:
                httpd.shutdown()
            except Exception:  # noqa: BLE001
                pass
            try:
                httpd.server_close()
            except Exception:  # noqa: BLE001
                pass
        self._stopped_event.set()


# ---------------------------------------------------------------------------
# Auto-locate OSF-Identity-Pack-Maker.html
# ---------------------------------------------------------------------------

def locate_pack_maker_html(
    organizer: Any,
    configured_path: str = "",
    plugin_file: Path | None = None,
) -> Path | None:
    """Finds OSF-Identity-Pack-Maker.html via setting, nearby folders, or MO2 VFS/mods."""
    candidates: list[Path] = []
    if configured_path and str(configured_path).strip():
        candidates.append(Path(str(configured_path).strip()))

    here = (plugin_file or Path(__file__)).resolve(strict=False).parent
    candidates.extend(
        [
            here / "OSF-Identity-Pack-Maker.html",
            here / "osf_identity_pack_maker" / "OSF-Identity-Pack-Maker.html",
            here.parent / "OSF-Identity-Pack-Maker.html",
        ]
    )

    for cand in candidates:
        if cand.is_file():
            return cand

    if organizer is not None and hasattr(organizer, "resolvePath"):
        for vpath in (
            "OSF-Identity-Pack-Maker.html",
            "Docs/OSF Identity/OSF-Identity-Pack-Maker.html",
            "SFSE/Plugins/OSF/Identity/OSF-Identity-Pack-Maker.html",
        ):
            try:
                resolved = str(organizer.resolvePath(vpath) or "").strip()
                if resolved and Path(resolved).is_file():
                    return Path(resolved)
            except Exception:  # noqa: BLE001
                pass

    if organizer is not None and hasattr(organizer, "modsPath"):
        mods_root = _dir_to_path(organizer.modsPath())
        if mods_root is not None and mods_root.is_dir():
            try:
                for child in mods_root.iterdir():
                    if not child.is_dir():
                        continue
                    direct = child / "OSF-Identity-Pack-Maker.html"
                    if direct.is_file():
                        return direct
            except OSError:
                pass

    return None


# ---------------------------------------------------------------------------
# Native Mod Organizer 2 IPluginTool Wrapper
# ---------------------------------------------------------------------------

_PluginBase = mobase.IPluginTool if mobase is not None else object


class OSFIdentityPackMakerPlugin(_PluginBase):  # type: ignore[misc]
    def __init__(self) -> None:
        if mobase is not None:
            super().__init__()
        self._organizer: Any = None
        self._parent_widget: Any = None
        self._dispatcher: _QtMainThreadDispatcher | None = None
        self._server: MO2BridgeServer | None = None

    def init(self, organizer: Any) -> bool:
        self._organizer = organizer
        if _QT_AVAILABLE:
            self._dispatcher = _QtMainThreadDispatcher()
            app = QCoreApplication.instance()
            if app is not None:
                app.aboutToQuit.connect(self._shutdown_server)
        return True

    def name(self) -> str:
        return PLUGIN_NAME

    def localizedName(self) -> str:
        return self._tr(PLUGIN_NAME)

    def author(self) -> str:
        return PLUGIN_AUTHOR

    def description(self) -> str:
        return self._tr(
            "Launch OSF Identity Pack Maker connected directly to your active MO2 load order "
            "(live plugin, loose texture, and active pack conflict checks, plus direct MO2 mod creation)."
        )

    def version(self) -> Any:
        if mobase is None:
            return PLUGIN_VERSION
        rel = getattr(mobase.ReleaseType, "FINAL", getattr(mobase.ReleaseType, "final", 0))
        return mobase.VersionInfo(PLUGIN_VERSION[0], PLUGIN_VERSION[1], PLUGIN_VERSION[2], rel)

    def requirements(self) -> list[Any]:
        if mobase is None:
            return []
        return [mobase.PluginRequirementFactory.gameDependency("Starfield")]

    def settings(self) -> list[Any]:
        if mobase is None:
            return []
        return [
            mobase.PluginSetting(
                "pack-maker-html",
                self._tr("Path to OSF-Identity-Pack-Maker.html (leave blank to auto-detect)."),
                "",
            ),
            mobase.PluginSetting(
                "save-as-mo2-mod",
                self._tr("Save packs as a dedicated MO2 mod folder instead of Overwrite."),
                True,
            ),
            mobase.PluginSetting(
                "auto-enable-saved-mod",
                self._tr("Automatically enable newly saved appearance pack mods in MO2."),
                True,
            ),
        ]

    def displayName(self) -> str:
        return self._tr(PLUGIN_NAME)

    def tooltip(self) -> str:
        return self._tr(
            "Open OSF Identity Pack Maker connected to your active Starfield MO2 profile."
        )

    def icon(self) -> Any:
        if not _QT_AVAILABLE or QIcon is None:
            return None
        here = Path(__file__).resolve(strict=False).parent
        for icon_name in ("osf-identity-emblem.png", "osf-identity-emblem.svg"):
            p = here / icon_name
            if p.is_file():
                return QIcon(str(p))
        return QIcon()

    def setParentWidget(self, widget: Any) -> None:
        self._parent_widget = widget

    def _tr(self, text: str) -> str:
        if _QT_AVAILABLE and QCoreApplication is not None:
            return QCoreApplication.translate("OSFIdentityPackMakerPlugin", text)
        return text

    def _read_setting(self, key: str, default: Any) -> Any:
        if self._organizer is None or not hasattr(self._organizer, "pluginSetting"):
            return default
        try:
            val = self._organizer.pluginSetting(self.name(), key)
            return default if val is None else val
        except Exception:  # noqa: BLE001
            return default

    def _shutdown_server(self) -> None:
        if self._server is not None:
            self._server.stop()
            self._server = None

    def _resolve_or_prompt_html(self) -> Path | None:
        configured = str(self._read_setting("pack-maker-html", "") or "")
        found = locate_pack_maker_html(self._organizer, configured, Path(__file__))
        if found is not None:
            return found

        if not _QT_AVAILABLE or QFileDialog is None:
            return None

        start_dir = str(Path(__file__).resolve(strict=False).parent)
        picked, _ = QFileDialog.getOpenFileName(
            self._parent_widget,
            self._tr("Locate OSF-Identity-Pack-Maker.html"),
            start_dir,
            "OSF Identity Pack Maker (OSF-Identity-Pack-Maker.html);;HTML Files (*.html)",
        )
        if not picked:
            return None
        picked_path = Path(picked)
        if not picked_path.is_file():
            return None
        if hasattr(self._organizer, "setPluginSetting"):
            try:
                self._organizer.setPluginSetting(self.name(), "pack-maker-html", str(picked_path))
            except Exception:  # noqa: BLE001
                pass
        return picked_path

    def display(self) -> None:
        if self._organizer is None:
            return

        html_path = self._resolve_or_prompt_html()
        if html_path is None:
            if _QT_AVAILABLE and QMessageBox is not None:
                QMessageBox.information(
                    self._parent_widget,
                    self._tr(PLUGIN_NAME),
                    self._tr(
                        "OSF-Identity-Pack-Maker.html was not found. Place it beside "
                        "osf_identity_pack_maker.py in MO2\\plugins\\ or select it in Settings -> Plugins."
                    ),
                )
            return

        if self._server is not None and self._server.is_running:
            webbrowser.open(self._server.url)
            return

        run_on_main = self._dispatcher.call if self._dispatcher is not None else (lambda fn: fn())
        backend = MO2BridgeBackend(
            self._organizer,
            html_path,
            mobase_module=mobase,
            run_on_main=run_on_main,
            get_setting=self._read_setting,
        )
        self._server = MO2BridgeServer(backend, port=0)
        url = self._server.start()
        webbrowser.open(url)


def createPlugin() -> Any:
    return OSFIdentityPackMakerPlugin()
