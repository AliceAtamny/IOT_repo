#!/usr/bin/env python3
"""
Escape Box · build the ESP32 copy of the dashboard (Task 3.4)
==============================================================

Website/ stays the single source of truth. Run this script after every change
to the website (or to the module headers), from anywhere:

    python3 tools/build_website.py

It does two things:
  1. Compresses every file in Website/ with gzip and writes them as byte arrays
     into ESP32/website_data.h (stored in flash, served by web_server.h).
  2. Copies the module headers (web_server.h, website_data.h, wifi_manager.h,
     ws_link.h, firebase_link.h, game_results.h, console_pins.h, secrets_local.h,
     perf_metrics.h, espnow_perf.h and the Wi-Fi settings headers) from ESP32/
     into each sketch folder that needs them,
     because Arduino IDE only compiles headers that are inside the sketch folder.
     The copies are git-ignored. Always edit the originals in ESP32/.

Add more sketch folders with --sketch, for example Nour's console firmware:

    python3 tools/build_website.py --sketch ESP32/EscapeBoxConsole

Only the Python standard library is used. Credentials are copied, never printed.
"""
import argparse
import gzip
import hashlib
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
WEBSITE = ROOT / "Website"
ESP32 = ROOT / "ESP32"
OUTPUT = ESP32 / "website_data.h"
DEFAULT_SKETCHES = ["ESP32/WebServerTest", "ESP32/WebSocketTest", "ESP32/FirebaseTest", "ESP32/GameResultTest", "ESP32/ConsoleTest", "ESP32/EscapeBoxConsole", "ESP32/EspNowPerfTest"]
MODULE_FILES = ["web_server.h", "website_data.h", "wifi_manager.h", "ws_link.h", "firebase_link.h", "game_results.h", "console_pins.h", "secrets_local.h", "perf_metrics.h", "espnow_perf.h",
                "admin_auth.h", "touch_xpt2046.h", "ui_theme.h", "tft_keyboard.h", "wifi_settings_ui.h", "wifi_settings_web.h",
                "player_model.h", "player_store.h", "player_admin.h", "player_touch.inc.h",
                "admin_touch.inc.h", "account_touch.inc.h", "player_login.inc.h", "player_password.h", "secure_link.h", "gateway_commands.h", "device_setup.h",
                "offline_mode.h", "offline_screen.h", "session_id.h", "build_info.h", "cloud_commands.h", "maze.h",
                "cloud_panel.h", "hand_pause.h",
                "card_registration.h", "gateway_channel.h"]   # Nour's MANAGED_BOX build (Documentation/admin.md)
# Jawad's hand-unit receiver, only for the console sketch: (sketch, copy name, source).
EXTRA_FILES = [("ESP32/EscapeBoxConsole", n, "ESP32/HandReceiverTest/" + n)
               for n in ("HandReceiver.h", "HandReceiver.cpp", "HandLinkTracker.h", "HandLinkTracker.cpp", "common_types.h")]
EXTRA_FILES.append(("ESP32/EscapeBoxConsole", "hand_link_protocol.h", "ESP32/hand_link_protocol.h"))
# The hand unit firmware and Jawad's receiver test: the shared ESP-NOW message
# format (also tools/sync_hand_protocol.sh) and the developer-only timing header.
EXTRA_FILES += [("HandUnit/HandUnit", "hand_link_protocol.h", "ESP32/hand_link_protocol.h"),
                ("ESP32/HandReceiverTest", "hand_link_protocol.h", "ESP32/hand_link_protocol.h"),
                ("HandUnit/HandUnit", "perf_metrics.h", "ESP32/perf_metrics.h")]
# Every sketch the dependency check looks at (both firmwares and the test sketches).
CHECKED_SKETCHES = DEFAULT_SKETCHES + ["ESP32/HandReceiverTest", "HandUnit/HandUnit"]
# Quoted includes that come with the ESP32 Arduino core, not from this repository.
CORE_HEADERS = {"qrcode.h"}
# Local, git-ignored files: each developer creates them (never committed).
LOCAL_FILES = {"secrets_local.h": "copy ESP32/secrets_local.example.h to ESP32/secrets_local.h and fill it in",
               "build_info.h": "run python3 tools/build_website.py"}

# Used only when the site runs on Firebase Hosting (cloud.js, site_config.js).
CLOUD_ONLY = {"cloud.js", "site_config.js", "site_config.example.js"}

MIME = {
    ".html": "text/html; charset=utf-8", ".css": "text/css; charset=utf-8",
    ".js": "text/javascript; charset=utf-8", ".json": "application/json",
    ".svg": "image/svg+xml", ".png": "image/png", ".jpg": "image/jpeg", ".jpeg": "image/jpeg",
    ".webp": "image/webp", ".ico": "image/x-icon", ".woff2": "font/woff2",
    ".txt": "text/plain; charset=utf-8",
}
# Links that would need the internet (the dashboard must work offline).
EXTERNAL = re.compile(
    r"""(?:\b(?:src|href)\s*=\s*["']\s*(?:https?:)?//)|(?:url\(\s*["']?\s*(?:https?:)?//)|(?:@import\s+["']?(?:https?:)?//)""",
    re.IGNORECASE,
)


def write_if_changed(path: pathlib.Path, data: bytes) -> bool:
    """Write only when the content changed, so Arduino IDE does not rebuild for nothing."""
    if path.exists() and path.read_bytes() == data:
        return False
    path.write_bytes(data)
    return True


def c_array(data: bytes) -> str:
    lines = []
    for i in range(0, len(data), 16):
        lines.append("  " + ", ".join(f"0x{b:02x}" for b in data[i:i + 16]) + ",")
    return "\n".join(lines)


def build_header() -> dict:
    # Files used only on Firebase Hosting are not stored on the console.
    files = sorted(p for p in WEBSITE.rglob("*") if p.is_file() and not p.name.startswith(".")
                   and p.name not in CLOUD_ONLY)
    if not (WEBSITE / "index.html") in files:
        sys.exit("ERROR: Website/index.html not found.")
    # index.html first, so WEB_INDEX is 0
    files.remove(WEBSITE / "index.html")
    files.insert(0, WEBSITE / "index.html")

    assets, arrays, warnings = [], [], []
    total_raw = total_gz = 0
    build_hash = hashlib.sha1()
    for n, path in enumerate(files):
        rel = path.relative_to(WEBSITE).as_posix()
        mime = MIME.get(path.suffix.lower())
        if mime is None:
            warnings.append(f"{rel}: unknown file type, served as application/octet-stream")
            mime = "application/octet-stream"
        raw = path.read_bytes()
        if mime.startswith("text/") and EXTERNAL.search(raw.decode("utf-8", "replace")):
            warnings.append(f"{rel}: links to an external URL; the dashboard must work without internet")
        gz = gzip.compress(raw, compresslevel=9, mtime=0)   # mtime=0: same input → same bytes
        etag = '"' + hashlib.sha1(raw).hexdigest()[:16] + '"'
        build_hash.update(rel.encode() + b"\0" + raw)
        total_raw += len(raw)
        total_gz += len(gz)
        arrays.append(f"// /{rel}: {len(raw)} bytes -> {len(gz)} bytes gzip\n"
                      f"static const uint8_t WEB_DATA_{n}[] PROGMEM = {{\n{c_array(gz)}\n}};\n")
        etag_c = etag.replace('"', '\\"')
        assets.append(f'  {{"/{rel}", "{mime}", WEB_DATA_{n}, sizeof(WEB_DATA_{n}), "{etag_c}"}},')

    build_id = build_hash.hexdigest()[:8]
    header = f"""// =====================================================================
// website_data.h · AUTO-GENERATED by tools/build_website.py · DO NOT EDIT
// Source: Website/ ({len(files)} files). Change the website there, then run:
//     python3 tools/build_website.py
// Build {build_id}: {total_raw} bytes -> {total_gz} bytes gzip (stored in flash)
// =====================================================================
#ifndef WEBSITE_DATA_H
#define WEBSITE_DATA_H

#include <Arduino.h>

#define WEB_BUILD_ID "{build_id}"
#define WEB_TOTAL_BYTES {total_raw}
#define WEB_TOTAL_GZIP_BYTES {total_gz}

struct WebAsset {{
  const char *path;      // URL path, e.g. "/style.css"
  const char *mime;      // Content-Type
  const uint8_t *data;   // gzip bytes in flash
  size_t length;         // gzip length
  const char *etag;      // quoted content hash, for browser caching
}};

{chr(10).join(arrays)}
static const WebAsset WEB_ASSETS[] = {{
{chr(10).join(assets)}
}};
static const size_t WEB_ASSET_COUNT = sizeof(WEB_ASSETS) / sizeof(WEB_ASSETS[0]);
static const size_t WEB_INDEX = 0;   // "/" serves WEB_ASSETS[0] (index.html)

#endif  // WEBSITE_DATA_H
"""
    changed = write_if_changed(OUTPUT, header.encode())
    return {"files": files, "raw": total_raw, "gz": total_gz, "id": build_id,
            "changed": changed, "warnings": warnings}


def write_build_info() -> None:
    """ESP32/build_info.h: the commit this firmware is built from (git-ignored).
    The console prints it at start-up, so the board shows which code it runs."""
    import subprocess
    try:
        commit = subprocess.run(["git", "describe", "--always", "--dirty"], cwd=ROOT, capture_output=True,
                                text=True, timeout=10).stdout.strip() or "unknown"
    except (OSError, subprocess.SubprocessError):
        commit = "unknown"
    commit = "".join(ch for ch in commit if ch.isalnum() or ch in "-._")[:40] or "unknown"
    text = ("// AUTO-GENERATED by tools/build_website.py (git-ignored). Do not edit.\n"
            "#pragma once\n"
            f'#define BUILD_COMMIT "{commit}"\n')
    write_if_changed(ESP32 / "build_info.h", text.encode())


def stale_copies() -> list:
    """Sketch-folder copies that are missing or differ from their source."""
    stale = []
    for folder in DEFAULT_SKETCHES:
        sketch = ROOT / folder
        if not sketch.is_dir():
            continue
        for name in MODULE_FILES:
            if name in ("secrets_local.h", "build_info.h"):
                continue                       # local, git-ignored files
            src, dst = ESP32 / name, sketch / name
            if src.exists() and (not dst.exists() or dst.read_bytes() != src.read_bytes()):
                stale.append(f"{folder}/{name}")
    for folder, name, source in EXTRA_FILES:
        src, dst = ROOT / source, ROOT / folder / name
        if src.exists() and (not dst.exists() or dst.read_bytes() != src.read_bytes()):
            stale.append(f"{folder}/{name}")
    return stale


INCLUDE = re.compile(r'^\s*#\s*include\s+"([^"]+)"', re.M)


def missing_dependencies() -> list:
    """Quoted #include files that are not in the sketch folder, so the sketch
    cannot compile. Includes behind __has_include(...) are optional, and the
    ESP32 core's own headers (CORE_HEADERS) are not ours to copy."""
    problems = []
    for folder in CHECKED_SKETCHES:
        sketch = ROOT / folder
        if not sketch.is_dir():
            continue
        missing = {}
        for src in sorted(sketch.glob("*.ino")) + sorted(sketch.glob("*.h")) + sorted(sketch.glob("*.cpp")):
            text = src.read_text(errors="ignore")
            for m in INCLUDE.finditer(text):
                name = m.group(1)
                before = text[:m.start()].rstrip().splitlines()[-1:] or [""]
                if name in CORE_HEADERS or "__has_include" in before[0] or (sketch / name).exists():
                    continue
                missing.setdefault(name, src.name)
        for name, user in sorted(missing.items()):
            hint = LOCAL_FILES.get(name, "add it to MODULE_FILES or EXTRA_FILES in tools/build_website.py")
            problems.append(f"{folder}: {user} includes \"{name}\", which is missing ({hint})")
    return problems


def sync_sketch(folder: str, modules: bool = True) -> None:
    sketch = (ROOT / folder).resolve()
    if not sketch.is_dir():
        print(f"  ! {folder}: folder not found, skipped")
        return
    for name in (MODULE_FILES if modules else []):
        src = ESP32 / name
        if not src.exists():
            hint = " (copy ESP32/secrets_local.example.h and fill it in)" if name == "secrets_local.h" else ""
            print(f"  ! {folder}: ESP32/{name} is missing{hint}")
            continue
        status = "updated" if write_if_changed(sketch / name, src.read_bytes()) else "up to date"
        print(f"  {folder}/{name}: {status}")
    for target, name, source in EXTRA_FILES:
        if (ROOT / target).resolve() != sketch:
            continue
        src = ROOT / source
        if not src.exists():
            print(f"  ! {folder}: {source} is missing")
            continue
        status = "updated" if write_if_changed(sketch / name, src.read_bytes()) else "up to date"
        print(f"  {folder}/{name}: {status}")


def main() -> None:
    parser = argparse.ArgumentParser(description="Pack Website/ into ESP32/website_data.h and sync sketch folders.")
    parser.add_argument("--sketch", action="append", default=[], help="extra sketch folder to sync (relative to the repo root)")
    parser.add_argument("--check", action="store_true",
                        help="change nothing; exit 1 if website_data.h or any sketch-folder copy is out of date "
                             "(used by tools/git-hooks/pre-commit)")
    args = parser.parse_args()
    if args.check:
        global write_if_changed
        changed = []
        def would_change(path, data):          # dry run: report instead of writing
            if not (path.exists() and path.read_bytes() == data):
                changed.append(path)
            return False
        write_if_changed = would_change
        build_header()
        problems = [p.relative_to(ROOT).as_posix() for p in changed] + stale_copies()
        if problems:
            print("Out of date (run python3 tools/build_website.py, then add the files):")
            for p in problems:
                print("  " + p)
        missing = missing_dependencies()
        if missing:
            print("Missing dependencies (the sketch would not compile):")
            for p in missing:
                print("  " + p)
        if problems or missing:
            sys.exit(1)
        print("All generated files and sketch-folder copies are up to date; no missing dependencies.")
        return
    write_build_info()

    result = build_header()
    print(f"Website/ -> ESP32/website_data.h ({'updated' if result['changed'] else 'up to date'})")
    for path in result["files"]:
        print(f"  /{path.relative_to(WEBSITE).as_posix()}")
    print(f"  build {result['id']}: {result['raw']} bytes -> {result['gz']} bytes gzip "
          f"({100 * result['gz'] / max(result['raw'], 1):.0f}%)")
    for w in result["warnings"]:
        print("  WARNING:", w)

    print("Sketch folders:")
    local_wifi = ESP32 / "wifi_local.h"
    if local_wifi.is_file():
        for folder in DEFAULT_SKETCHES + ["ESP32/HandReceiverTest", "Unit Tests"]:
            if (ROOT / folder).is_dir():
                write_if_changed(ROOT / folder / local_wifi.name, local_wifi.read_bytes())
    for folder in DEFAULT_SKETCHES + args.sketch:
        sync_sketch(folder)
    for folder in sorted({t for t, _, _ in EXTRA_FILES} - set(DEFAULT_SKETCHES + args.sketch)):
        sync_sketch(folder, modules=False)             # e.g. the hand unit: only its EXTRA_FILES
    for problem in missing_dependencies():
        print("  WARNING:", problem)
    print("Done. Compile and upload the sketch in Arduino IDE.")


if __name__ == "__main__":
    main()
