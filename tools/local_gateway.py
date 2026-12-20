#!/usr/bin/env python3
"""
Run the Escape Box gateway on THIS laptop (Windows or macOS) and fill in every
setting the console and the gateway need. Run it on the laptop that will run
the gateway, connected to the same Wi-Fi as the ESP32 console:

    macOS:    python3 tools/local_gateway.py
    Windows:  py tools\\local_gateway.py

What it does (safe to run again; the certificate authority is kept):
  1. finds this laptop's Wi-Fi address (or use --host 192.168.1.20)
  2. makes a private local certificate authority and an HTTPS certificate for
     that address, in a folder OUTSIDE the repository (~/escape-gateway-keys)
  3. writes ADMIN_HOST / ADMIN_PORT / ADMIN_ORIGIN / ADMIN_CA_PEM into
     ESP32/secrets_local.h and refreshes the sketch copies
  4. writes backend/.env (database, API key, certificate paths, service key)
Then:  cd backend  ->  npm ci  ->  npm start   and upload EscapeBoxConsole.
The private keys never go into the repository.
"""
import argparse
import os
import pathlib
import platform
import re
import shutil
import socket
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
SECRETS = ROOT / "ESP32" / "secrets_local.h"
ENV = ROOT / "backend" / ".env"


def find_openssl():
    exe = shutil.which("openssl")
    if exe:
        return exe
    for p in [r"C:\Program Files\Git\usr\bin\openssl.exe", r"C:\Program Files\Git\mingw64\bin\openssl.exe",
              r"C:\Program Files (x86)\Git\usr\bin\openssl.exe"]:
        if os.path.exists(p):
            return p
    sys.exit("openssl not found. Windows: install Git for Windows (it includes openssl). macOS: it is built in.")


def lan_ip():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.connect(("8.8.8.8", 80))          # no packet is sent; picks the Wi-Fi interface
        return s.getsockname()[0]
    except OSError:
        return None
    finally:
        s.close()


def run(openssl, *args, cwd):
    r = subprocess.run([openssl, *args], cwd=cwd, capture_output=True, text=True)
    if r.returncode:
        sys.exit("openssl failed: " + (r.stderr or r.stdout).strip().splitlines()[-1])


def make_certs(openssl, keys, host):
    keys.mkdir(parents=True, exist_ok=True)
    ca_key, ca_crt = keys / "ca.key", keys / "ca.pem"
    if not (ca_key.exists() and ca_crt.exists()):     # keep the CA: boards already trust it
        run(openssl, "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-sha256", "-days", "3650",
            "-keyout", ca_key.name, "-out", ca_crt.name, "-subj", "/CN=Escape Box local CA",
            "-addext", "basicConstraints=critical,CA:TRUE", "-addext", "keyUsage=critical,keyCertSign,cRLSign", cwd=keys)
    is_ip = re.fullmatch(r"\d+\.\d+\.\d+\.\d+", host) is not None
    san = (f"IP:{host}" if is_ip else f"DNS:{host}") + ",DNS:localhost,IP:127.0.0.1"
    ext = keys / "server.ext"
    ext.write_text("basicConstraints=CA:FALSE\nkeyUsage=critical,digitalSignature,keyEncipherment\n"
                   f"extendedKeyUsage=serverAuth\nsubjectAltName={san}\n")
    run(openssl, "req", "-newkey", "rsa:2048", "-nodes", "-sha256", "-keyout", "privkey.pem",
        "-out", "server.csr", "-subj", f"/CN={host}", cwd=keys)
    run(openssl, "x509", "-req", "-in", "server.csr", "-CA", ca_crt.name, "-CAkey", ca_key.name,
        "-CAcreateserial", "-days", "825", "-sha256", "-extfile", ext.name, "-out", "fullchain.pem", cwd=keys)
    for f in ("server.csr", "server.ext"):
        (keys / f).unlink(missing_ok=True)
    if platform.system() != "Windows":
        for f in ("ca.key", "privkey.pem"):
            os.chmod(keys / f, 0o600)
    return ca_crt.read_text()


def set_define(text, name, value):
    line = f"#define {name} {value}"
    pat = re.compile(rf"^#define\s+{name}\b.*$", re.M)
    if pat.search(text):
        return pat.sub(lambda _: line, text, count=1)
    guard = re.search(r"^#ifndef ESCAPE_GATEWAY", text, re.M)       # keep gateway values above the test block
    if not guard and re.match(r"\s*#ifndef\s+\w+\s*\n\s*#define", text):   # include guard: stay inside it
        guard = list(re.finditer(r"^#endif", text, re.M))[-1]
    if not guard and not text.endswith("\n"):
        text += "\n"
    pos = guard.start() if guard else len(text)
    return text[:pos] + line + "\n" + text[pos:]


def read_define(text, name):
    m = re.search(rf'^#define\s+{name}\s+"([^"]*)"', text, re.M)
    return m.group(1) if m else ""


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--host", help="address the ESP32 and browsers use for this laptop (default: its Wi-Fi IP)")
    ap.add_argument("--port", type=int, default=8443, help="HTTPS port (default 8443)")
    ap.add_argument("--keys", type=pathlib.Path, default=pathlib.Path.home() / "escape-gateway-keys",
                    help="folder for certificates and the service-account key (outside the repository)")
    a = ap.parse_args()

    if not SECRETS.exists():
        sys.exit("ESP32/secrets_local.h is missing: copy ESP32/secrets_local.example.h first.")
    host = a.host or lan_ip()
    if not host:
        sys.exit("Could not find this laptop's Wi-Fi address. Connect to Wi-Fi or pass --host <address>.")
    if host.startswith("127.") or host == "localhost":
        sys.exit("The ESP32 cannot reach 'localhost': use this laptop's Wi-Fi address (--host 192.168.x.y).")
    keys = a.keys.expanduser().resolve()
    if ROOT in keys.parents or keys == ROOT:
        sys.exit("--keys must be outside the repository.")

    ca = make_certs(find_openssl(), keys, host)
    origin = f"https://{host}" + ("" if a.port == 443 else f":{a.port}")

    s = SECRETS.read_text(encoding="utf-8")
    s = re.sub(r'^#define\s+ADMIN_CA_PEM\s+(?:"(?:[^"\\]|\\.)*"\s*)+$', "", s, flags=re.M)   # old value, if any
    s = set_define(s, "ADMIN_HOST", f'"{host}"')
    s = set_define(s, "ADMIN_PORT", str(a.port))
    s = set_define(s, "ADMIN_ORIGIN", f'"{origin}"')
    pem = "\\n".join(ca.strip().splitlines()) + "\\n"
    s = set_define(s, "ADMIN_CA_PEM", f'"{pem}"')
    SECRETS.write_text(re.sub(r"\n{3,}", "\n\n", s), encoding="utf-8")

    api_key, db_url = read_define(s, "FIREBASE_API_KEY"), read_define(s, "FIREBASE_DATABASE_URL")
    sa = next(iter(sorted(keys.glob("*firebase-adminsdk*.json"))), keys / "service-account.json")
    env = {"FIREBASE_DATABASE_URL": db_url, "FIREBASE_API_KEY": api_key, "ADMIN_ORIGIN": origin,
           "GOOGLE_APPLICATION_CREDENTIALS": sa.as_posix(), "TLS_CERT": (keys / "fullchain.pem").as_posix(),
           "TLS_KEY": (keys / "privkey.pem").as_posix(), "PORT": str(a.port)}
    old = ENV.read_text(encoding="utf-8") if ENV.exists() else ""
    keep = [l for l in old.splitlines() if l.strip() and not l.startswith("#") and l.split("=", 1)[0] not in env]
    ENV.write_text("# Written by tools/local_gateway.py\n" + "".join(f"{k}={v}\n" for k, v in env.items())
                   + "".join(l + "\n" for l in keep), encoding="utf-8")

    subprocess.run([sys.executable, str(ROOT / "tools" / "build_website.py")], cwd=ROOT, capture_output=True)

    py = "py" if platform.system() == "Windows" else "python3"
    print(f"Gateway address: {origin}")
    print(f"Certificates:    {keys}  (outside the repository)")
    print("Updated:         ESP32/secrets_local.h (ADMIN_*), backend/.env, sketch copies\n")
    if not sa.exists():
        print("STILL NEEDED - the service-account key (only you can download it):")
        print("  Firebase console > Project settings > Service accounts > Generate new private key")
        print(f"  Save the file into {keys}  then run this script again.\n")
    print("Next:")
    print("  1. cd backend   then   npm ci   then   npm run check   then   npm start   (keep it running)")
    print("  2. Arduino IDE: upload ESP32/EscapeBoxConsole to the board")
    print(f"  3. Browser: open {origin}  (trust {keys / 'ca.pem'} once, or accept the warning)")
    print(f"  If the Wi-Fi address of this laptop changes, run: {py} tools/local_gateway.py  and upload again.")


if __name__ == "__main__":
    main()
