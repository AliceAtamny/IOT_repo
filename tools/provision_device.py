"""Provision one blank ESP32 over a physically trusted USB connection (pyserial)."""
import getpass
import json
import sys
import time


def main(port):
    import serial

    enrollment = dict(enrollDevice=True, email=input("Device Firebase email: ").strip(),
                      password=getpass.getpass("Device password (16–128 bytes): "),
                      ssid=input("Recovery Wi-Fi SSID: "),
                      psk=getpass.getpass("Recovery Wi-Fi password (8–63 bytes): "))
    payload = json.dumps(enrollment, ensure_ascii=False).encode()
    if len(payload) >= 1024:
        raise SystemExit("Enrollment too large")
    with serial.Serial(port, 115200, timeout=1) as console:
        # Confirm the board is in first setup, not running another sketch.
        time.sleep(2)
        console.write(b"\n")
        for _ in range(20):
            if b"Waiting for USB provisioning" in console.readline():
                break
        else:
            raise SystemExit("Provisioning not requested. No credentials sent.")
        console.write(payload + b"\n")
        for _ in range(10):
            if b"Device provisioned" in console.readline():
                print("Device provisioned. The console will restart.")
                return
        raise SystemExit("Enrollment not confirmed. Check the board and input lengths.")


if __name__ == "__main__":
    if len(sys.argv) != 2:
        raise SystemExit("Usage: python3 tools/provision_device.py SERIAL_PORT")
    main(sys.argv[1])
