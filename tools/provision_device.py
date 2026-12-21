"""Provision an ESP32 console over a physically trusted USB connection (pyserial).

  python3 tools/provision_device.py PORT                 first setup of a blank board:
                                                          device Firebase account + recovery Wi-Fi
  python3 tools/provision_device.py PORT --update-wifi   already provisioned board: change ONLY the
                                                          recovery Wi-Fi (for example after moving the
                                                          box). Asks for the board's device password.

Passwords are typed hidden and go only to the board; nothing is saved here.
Close the Arduino Serial Monitor first.
"""
import getpass
import json
import sys
import time


def send(port, payload, ready_marker, done_markers, wait_for_ready):
    import serial
    data = json.dumps(payload, ensure_ascii=False).encode()
    if len(data) >= 1024:
        raise SystemExit("Request too large")
    with serial.Serial(port, 115200, timeout=1) as console:
        time.sleep(2)                          # opening the port may restart the board
        console.write(b"\n")
        if wait_for_ready:
            # Confirm the board is in first setup, not running another sketch.
            for _ in range(20):
                if ready_marker in console.readline():
                    break
            else:
                raise SystemExit("Provisioning not requested. No credentials sent.")
        else:
            time.sleep(6)                      # let the console finish starting up
            console.reset_input_buffer()
        console.write(data + b"\n")
        for _ in range(15):
            line = console.readline()
            for marker, message, ok in done_markers:
                if marker in line:
                    if ok:
                        print(message)
                        return
                    raise SystemExit(message)
        raise SystemExit("No confirmation from the board. Check the port and try again.")


def enroll(port):
    payload = dict(enrollDevice=True, email=input("Device Firebase email: ").strip(),
                   password=getpass.getpass("Device password (16–128 bytes): "),
                   ssid=input("Recovery Wi-Fi SSID: "),
                   psk=getpass.getpass("Recovery Wi-Fi password (8–63 bytes): "))
    send(port, payload, b"Waiting for USB provisioning",
         [(b"Device provisioned", "Device provisioned. The console will restart.", True),
          (b"Enrollment declined", "Enrollment declined. Check the input lengths, or the board is already provisioned "
                                   "(use --update-wifi to change only its Wi-Fi).", False)], True)


def update_wifi(port):
    payload = dict(updateWifi=True,
                   password=getpass.getpass("This board's device password (from its first setup): "),
                   ssid=input("New Wi-Fi SSID: "),
                   psk=getpass.getpass("New Wi-Fi password (8–63 bytes): "))
    send(port, payload, b"",
         [(b"Recovery Wi-Fi updated", "Wi-Fi updated. The console now tries the new network "
                                      "(it keeps the old one if the new one fails).", True),
          (b"Wi-Fi update declined", "Declined: wrong device password, a game is running, or invalid network details.", False),
          (b"Wi-Fi update locked", "Locked after 3 wrong passwords: wait one minute.", False)], False)


if __name__ == "__main__":
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    if len(args) != 1 or any(a not in ("--update-wifi",) for a in sys.argv[1:] if a.startswith("--")):
        raise SystemExit(__doc__)
    (update_wifi if "--update-wifi" in sys.argv else enroll)(args[0])
