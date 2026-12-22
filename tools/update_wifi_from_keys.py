#!/usr/bin/env python3
"""Change an already provisioned console's Wi-Fi over USB, taking the board's
device password from ~/escape-gateway-keys/device_account.json (made by
`npm run cloud-setup -- --create`). Only the Wi-Fi name and password are typed.
    python3 tools/update_wifi_from_keys.py /dev/cu.usbserial-0001
Close the Arduino Serial Monitor first. Nothing is saved on the computer."""
import getpass
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import provision_device as p  # noqa: E402

if len(sys.argv) != 2:
    raise SystemExit(__doc__)
with open(os.path.expanduser("~/escape-gateway-keys/device_account.json"), encoding="utf-8") as f:
    device_password = json.load(f)["password"]
ssid = input("New Wi-Fi SSID (e.g. Nour): ").strip()
psk = getpass.getpass("Wi-Fi password (hidden, 8-63 characters): ")
p.send(sys.argv[1], dict(updateWifi=True, password=device_password, ssid=ssid, psk=psk), b"",
       [(b"Recovery Wi-Fi updated", "Wi-Fi updated: the console now tries the new network.", True),
        (b"Wi-Fi update declined", "Declined: a game is running, or the network name/password is invalid.", False),
        (b"Wi-Fi update locked", "Locked after 3 wrong attempts: wait one minute.", False)], False)
