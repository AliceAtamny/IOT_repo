#!/usr/bin/env python3
"""
Escape Box - setup check (Windows and macOS)
============================================
Finds why Firebase or the build works on one computer but not on another.
Run from anywhere:

    macOS:    python3 tools/check_setup.py            (add --online to test the network)
    Windows:  py tools\\check_setup.py                 (or: python tools\\check_setup.py)

It never prints secret VALUES (passwords, keys, PINs), only which setting is
missing or wrong, and how to fix it. Only the Python standard library is used.
Options: --online, --sketchbook PATH, --arduino15 PATH
"""
import argparse
import hashlib
import importlib.util
import json
import os
import pathlib
import platform
import re
import shutil
import subprocess
import sys
import urllib.error
import urllib.request

ROOT = pathlib.Path(__file__).resolve().parent.parent
ESP32 = ROOT / "ESP32"
WEBSITE = ROOT / "Website"
BACKEND = ROOT / "backend"
results = {"ok": 0, "warn": 0, "fail": 0}


def say(kind, text, fix=None):
    results[kind] += 1
    tag = {"ok": "[ OK ]", "warn": "[WARN]", "fail": "[FAIL]"}[kind]
    print(f"{tag} {text}")
    if fix:
        print(f"       -> {fix}")


def section(title):
    print(f"\n== {title} ==")


def version_tuple(v):
    return tuple(int(x) for x in re.findall(r"\d+", v or "")[:3]) or (0,)


# ---------------------------------------------------------------- computer
def check_computer():
    section("Computer")
    say("ok", f"{platform.system()} {platform.release()}, Python {platform.python_version()}")
    if sys.version_info < (3, 8):
        say("fail", "Python is older than 3.8", "Install Python 3.10+ (python.org). On Windows tick 'Add python.exe to PATH'.")
    path = str(ROOT)
    if not path.isascii():
        say("fail", "The project folder path contains non-English characters",
            "Move the folder to a path with English letters only (Arduino cannot build otherwise), e.g. C:\\IOT\\IOT_repo or ~/IOT/IOT_repo.")
    if "onedrive" in path.lower():
        say("warn", "The project is inside OneDrive",
            "OneDrive can hold files 'online-only' or lock them while syncing. Prefer a local folder such as C:\\IOT\\IOT_repo.")
    if " " in path and platform.system() == "Windows":
        say("warn", "The project path contains spaces", "Usually fine, but a path without spaces avoids tool problems on Windows.")


# ---------------------------------------------------------------- firmware secrets
def parse_secrets(text):
    """name -> value for #define NAME "value" and const char* NAME = "value"."""
    vals = {}
    for m in re.finditer(r'#define\s+(\w+)\s+(.+)', text):
        vals[m.group(1)] = m.group(2).strip()
    for m in re.finditer(r'const\s+char\s*\*\s*(\w+)\s*=\s*"([^"]*)"', text):
        vals[m.group(1)] = '"' + m.group(2) + '"'
    return vals


def is_placeholder(v):
    s = (v or "").strip().strip('"')
    return s == "" or s.upper().startswith("YOUR_") or "YOUR_" in s.upper()


def check_secrets():
    section("Firmware secrets (ESP32/secrets_local.h)")
    f = ESP32 / "secrets_local.h"
    if not f.exists():
        say("fail", "ESP32/secrets_local.h does not exist (it is git-ignored, so a fresh clone never has it)",
            "Copy ESP32/secrets_local.example.h to ESP32/secrets_local.h and fill it in (ask your partner for the values in person, never by chat).")
        return
    vals = parse_secrets(f.read_text(encoding="utf-8", errors="replace"))
    ino = (ESP32 / "EscapeBoxConsole" / "EscapeBoxConsole.ino").read_text(encoding="utf-8", errors="replace")
    cloud = re.search(r"^\s*#define\s+ESCAPE_CLOUD\s+1", ino, re.M) is not None
    gateway = cloud or re.search(r"^\s*#define\s+ESCAPE_GATEWAY\s+1", ino, re.M) is not None   # provisioned console
    mode = "CLOUD (website on Firebase Hosting)" if cloud else "GATEWAY" if gateway else "standalone"
    say("ok", f"secrets_local.h found; EscapeBoxConsole is built in {mode} mode")
    if not gateway:
        say("fail", "EscapeBoxConsole.ino is in no authenticated mode: the console would run an open dashboard with no sign-in",
            "Keep '#define ESCAPE_CLOUD 1' at the top of ESP32/EscapeBoxConsole/EscapeBoxConsole.ino.")
    need_console = ["FIREBASE_API_KEY", "FIREBASE_DATABASE_URL"] + (["ADMIN_HOST", "ADMIN_CA_PEM"] if gateway and not cloud else [])
    need_tests = ["WIFI_SSID", "WIFI_PASSWORD", "FIREBASE_USER_EMAIL", "FIREBASE_USER_PASSWORD"]
    for name in need_console:
        if name not in vals:
            say("fail", f"{name} is not defined (needed by EscapeBoxConsole)",
                "Add it as in ESP32/secrets_local.example.h. Your secrets file may be from an older version of the project.")
        elif is_placeholder(vals[name]):
            say("fail", f"{name} is still the placeholder / empty", "Fill in the real value.")
    if "FIREBASE_DATABASE_URL" in vals and not is_placeholder(vals["FIREBASE_DATABASE_URL"]):
        url = vals["FIREBASE_DATABASE_URL"].strip('"')
        if not re.match(r"^https://[a-z0-9-]+(\.[a-z0-9-]+)*\.(firebaseio\.com|firebasedatabase\.app)/?$", url):
            say("fail", "FIREBASE_DATABASE_URL is not a Realtime Database address",
                "Copy it from Firebase console > Realtime Database (https://<project>-default-rtdb.<region>.firebasedatabase.app).")
    if gateway and "ADMIN_CA_PEM" in vals and not is_placeholder(vals["ADMIN_CA_PEM"]) and "BEGIN CERTIFICATE" not in vals["ADMIN_CA_PEM"]:
        say("fail", "ADMIN_CA_PEM has no certificate", "Paste the gateway's public CA certificate (PEM, escaped newlines).")
    if gateway:
        missing = [n for n in need_tests if n not in vals or is_placeholder(vals[n])]
        if missing:
            say("warn", "Standalone test sketches (FirebaseTest, GameResultTest, ...) also need: " + ", ".join(missing),
                "Only if you use those sketches: fill them in inside the #ifndef ESCAPE_GATEWAY block.")
        print("       note: the gateway console takes its Firebase login and Wi-Fi from USB provisioning "
              "(tools/provision_device.py), not from this file.")
    else:
        for n in need_tests:
            if n not in vals or is_placeholder(vals[n]):
                say("fail", f"{n} is missing or a placeholder", "Fill it in (a test account in a test Firebase project).")
    if re.search(r"PRIVATE KEY", f.read_text(encoding="utf-8", errors="replace")):
        say("fail", "secrets_local.h contains a PRIVATE KEY", "Remove it: only the public CA certificate belongs there.")


# ---------------------------------------------------------------- generated copies
def load_build_module():
    spec = importlib.util.spec_from_file_location("build_website", ROOT / "tools" / "build_website.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def website_build_id():
    files = sorted(p for p in WEBSITE.rglob("*") if p.is_file() and not p.name.startswith("."))
    files.remove(WEBSITE / "index.html")
    files.insert(0, WEBSITE / "index.html")
    h = hashlib.sha1()
    for p in files:
        h.update(p.relative_to(WEBSITE).as_posix().encode() + b"\0" + p.read_bytes())
    return h.hexdigest()[:8]


def check_generated():
    section("Generated files (tools/build_website.py)")
    try:
        bw = load_build_module()
    except Exception as e:  # noqa: BLE001
        say("fail", f"tools/build_website.py cannot be loaded ({type(e).__name__})")
        return
    data = (ESP32 / "website_data.h")
    m = re.search(r'#define WEB_BUILD_ID "([0-9a-f]+)"', data.read_text(errors="replace")) if data.exists() else None
    if not m or m.group(1) != website_build_id():
        say("fail", "ESP32/website_data.h does not match Website/ (the console would serve an old dashboard)",
            "Run: python3 tools/build_website.py   (Windows: py tools\\build_website.py)")
    else:
        say("ok", "website_data.h matches Website/")
    stale = bw.stale_copies()
    if stale:
        say("fail", f"{len(stale)} header copies in sketch folders are missing or OLD, e.g. {stale[0]}",
            "Arduino compiles the copies, not ESP32/*.h. Run: python3 tools/build_website.py  (after every git pull).")
    else:
        say("ok", "all sketch-folder header copies are up to date")


# ---------------------------------------------------------------- Arduino
REQUIRED_LIBS = [  # (library.properties name, minimum, maximum-exclusive or None, how to get it)
    ("ArduinoJson", "7.0.0", "8.0.0", "Library Manager: 'ArduinoJson' by Benoit Blanchon (7.x)"),
    ("FirebaseClient", "2.0.0", "3.0.0", "Library Manager: 'FirebaseClient' by Mobizt (2.x)"),
    ("ESP Async WebServer", "3.0.0", None, "Library Manager: 'ESP Async WebServer' by ESP32Async (3.x)"),
    ("Async TCP", "3.0.0", None, "Library Manager: 'Async TCP' by ESP32Async (3.x)"),
    ("WebSockets", "2.4.0", None, "Library Manager: 'WebSockets' by Markus Sattler (links2004)"),
    ("Adafruit ILI9341", "1.6.0", None, "Library Manager: 'Adafruit ILI9341'"),
    ("Adafruit GFX Library", "1.11.0", None, "Library Manager: 'Adafruit GFX Library'"),
    ("Adafruit BusIO", "1.14.0", None, "Library Manager: 'Adafruit BusIO'"),
]
CONFLICTS = {  # name in library.properties -> why it breaks the build
    "AsyncTCP": "the old me-no-dev AsyncTCP (use 'Async TCP' by ESP32Async)",
    "ESPAsyncWebServer": "the old me-no-dev ESPAsyncWebServer (use 'ESP Async WebServer' by ESP32Async)",
    "Firebase Arduino Client Library for ESP8266 and ESP32": "the old Firebase-ESP-Client (the project uses FirebaseClient 2.x)",
    "Firebase ESP32 Client": "the old Firebase-ESP32 library (the project uses FirebaseClient 2.x)",
}


def default_sketchbook():
    home = pathlib.Path.home()
    cands = [home / "Documents" / "Arduino", home / "OneDrive" / "Documents" / "Arduino", home / "Arduino"]
    for c in cands:
        if (c / "libraries").is_dir():
            return c
    return cands[0]


def default_arduino15():
    sysname = platform.system()
    if sysname == "Windows":
        return pathlib.Path(os.environ.get("LOCALAPPDATA", pathlib.Path.home() / "AppData" / "Local")) / "Arduino15"
    if sysname == "Darwin":
        return pathlib.Path.home() / "Library" / "Arduino15"
    return pathlib.Path.home() / ".arduino15"


def check_arduino(sketchbook, arduino15):
    section("Arduino IDE: libraries and ESP32 core")
    libdir = sketchbook / "libraries"
    if not libdir.is_dir():
        say("fail", f"No Arduino libraries folder at {libdir}",
            "Open Arduino IDE once (File > Preferences shows the sketchbook location), or pass --sketchbook PATH.")
        return
    libs = {}
    for prop in libdir.glob("*/library.properties"):
        text = prop.read_text(encoding="utf-8", errors="replace")
        name = re.search(r"^name=(.*)$", text, re.M)
        ver = re.search(r"^version=(.*)$", text, re.M)
        if name:
            libs.setdefault(name.group(1).strip(), []).append((ver.group(1).strip() if ver else "?", prop.parent.name))
    for name, lo, hi, how in REQUIRED_LIBS:
        if name not in libs:
            say("fail", f"Library missing: {name}", how)
            continue
        v = libs[name][0][0]
        if version_tuple(v) < version_tuple(lo) or (hi and version_tuple(v) >= version_tuple(hi)):
            say("fail", f"{name} {v} is the wrong version (needs {lo}{' to <' + hi if hi else '+'})", how)
        else:
            say("ok", f"{name} {v}")
        if len(libs[name]) > 1:
            say("warn", f"{name} is installed {len(libs[name])} times ({', '.join(d for _, d in libs[name])})",
                "Delete the extra folders in the libraries folder: Arduino may pick the wrong one.")
    if any((d / "PN532_I2C.h").exists() or (d / "src" / "PN532_I2C.h").exists() for d in libdir.iterdir() if d.is_dir()):
        say("ok", "Seeed PN532 library (PN532_I2C.h) found")
    else:
        say("fail", "Seeed PN532 library missing (PN532_I2C.h)",
            "Not in the Library Manager: from github.com/Seeed-Studio/PN532 copy the folders PN532, PN532_I2C and NDEF "
            "into the libraries folder, then restart Arduino IDE.")
    for name, why in CONFLICTS.items():
        if name in libs:
            say("fail", f"Conflicting library installed: {why}", f"Remove the folder {libs[name][0][1]} from {libdir}.")
    core = arduino15 / "packages" / "esp32" / "hardware" / "esp32"
    versions = sorted((p.name for p in core.iterdir() if p.is_dir()), key=version_tuple) if core.is_dir() else []
    if not versions:
        say("fail", f"ESP32 board package not found in {arduino15}",
            "Arduino IDE > Boards Manager > 'esp32 by Espressif Systems' 3.3.x (needs the URL "
            "https://espressif.github.io/arduino-esp32/package_esp32_index.json in Preferences).")
    elif version_tuple(versions[-1]) < (3, 0, 0):
        say("fail", f"ESP32 core {versions[-1]} is too old (2.x)", "Boards Manager: update 'esp32 by Espressif Systems' to 3.3.x.")
    else:
        say("ok", f"ESP32 core {versions[-1]}" + (f" (also installed: {', '.join(versions[:-1])})" if len(versions) > 1 else ""))
    print("       reminder: Tools > Board 'ESP32 Dev Module', Partition Scheme 'Minimal SPIFFS (1.9MB APP with OTA)'.")


# ---------------------------------------------------------------- backend & tools
def check_backend():
    section("Gateway backend (backend/) and tools")
    node = shutil.which("node")
    if not node:
        say("fail", "Node.js is not installed (or not on PATH)", "Install Node.js 22 LTS from nodejs.org, then open a NEW terminal.")
    else:
        v = subprocess.run([node, "--version"], capture_output=True, text=True).stdout.strip()
        if version_tuple(v) < (22,):
            say("fail", f"Node.js {v} is too old", "Install Node.js 22 LTS or newer.")
        else:
            say("ok", f"Node.js {v}")
    mods = BACKEND / "node_modules"
    if not (mods / "firebase-admin").is_dir() or not (mods / "ws").is_dir():
        say("fail", "backend packages are not installed (node_modules is git-ignored)", "cd backend  then  npm ci")
    else:
        say("ok", "backend packages installed")
    env = BACKEND / ".env"
    if not env.exists():
        say("warn", "backend/.env does not exist", "Only needed to RUN the gateway: copy backend/.env.example to backend/.env and fill it in.")
    elif node and (mods / "firebase-admin").is_dir():
        r = subprocess.run([node, "config.js"], cwd=BACKEND, capture_output=True, text=True)
        out = (r.stdout + r.stderr).strip().splitlines()
        if r.returncode == 0:
            say("ok", "backend/.env is complete (checked by `npm run check`)")
        else:
            say("fail", "backend/.env has problems:")
            for line in out:
                if line.strip().startswith("- "):
                    print("         " + line.strip())
    if importlib.util.find_spec("serial") is None:
        say("warn", "pyserial is not installed (needed only for tools/provision_device.py)",
            "python3 -m pip install pyserial   (Windows: py -m pip install pyserial)")
    else:
        say("ok", "pyserial installed")


# ---------------------------------------------------------------- network
def database_url():
    f = ESP32 / "secrets_local.h"
    if f.exists():
        v = parse_secrets(f.read_text(errors="replace")).get("FIREBASE_DATABASE_URL", "").strip('"')
        if v and not is_placeholder(v):
            return v
    env = BACKEND / ".env"
    if env.exists():
        m = re.search(r"^FIREBASE_DATABASE_URL=(.+)$", env.read_text(errors="replace"), re.M)
        if m and not is_placeholder(m.group(1)):
            return m.group(1).strip()
    return None


def check_online():
    section("Network (--online)")
    url = database_url()
    targets = [("Google sign-in (identitytoolkit)", "https://identitytoolkit.googleapis.com/")]
    if url:
        targets.insert(0, ("Realtime Database", url.rstrip("/") + "/.json?shallow=true"))
    else:
        say("warn", "No database address configured yet: skipping the database check")
    for label, u in targets:
        try:
            with urllib.request.urlopen(u, timeout=8) as r:
                code, date = r.status, r.headers.get("Date")
        except urllib.error.HTTPError as e:   # 401/404 = reachable (no credentials were sent)
            code, date = e.code, e.headers.get("Date")
        except Exception as e:  # noqa: BLE001
            say("fail", f"{label}: not reachable ({type(e).__name__})",
                "Firewall, proxy, captive portal or an exam/campus network that blocks it. Try a phone hotspot.")
            continue
        say("ok", f"{label}: reachable (HTTP {code}, no credentials sent)")
        if date:
            from email.utils import parsedate_to_datetime
            import datetime
            skew = abs((datetime.datetime.now(datetime.timezone.utc) - parsedate_to_datetime(date)).total_seconds())
            if skew > 300:
                say("fail", f"This computer's clock is off by {int(skew)} s", "Set the date/time to automatic: HTTPS and Firebase sign-in fail otherwise.")


def main():
    ap = argparse.ArgumentParser(description="Check this computer's Escape Box setup (no secret values are printed).")
    ap.add_argument("--online", action="store_true", help="also test that Firebase can be reached from this network")
    ap.add_argument("--sketchbook", type=pathlib.Path, help="Arduino sketchbook folder (default: Documents/Arduino)")
    ap.add_argument("--arduino15", type=pathlib.Path, help="Arduino15 folder (default: per operating system)")
    a = ap.parse_args()
    print(f"Escape Box setup check · project at {ROOT}")
    check_computer()
    check_secrets()
    check_generated()
    check_arduino(a.sketchbook or default_sketchbook(), a.arduino15 or default_arduino15())
    check_backend()
    if a.online:
        check_online()
    print(f"\nSummary: {results['ok']} ok, {results['warn']} warnings, {results['fail']} problems")
    print("Documentation/setup.md explains each step for Windows and macOS.")
    sys.exit(1 if results["fail"] else 0)


if __name__ == "__main__":
    main()
