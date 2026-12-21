# Setting up a new computer (Windows and macOS)

Use this guide when the project works on one computer but not on another. Most
"Firebase fails on my partner's PC" problems are not in the code. They come
from files that git never copies (secrets, generated headers, `node_modules`,
`.env`) and from a console that was never provisioned or registered.

**Start every time with the checker.** It works on Windows and macOS and
prints *what* is wrong and how to fix it, never a password or key:

| | Command (run in the repository folder) |
|---|---|
| macOS (Terminal) | `python3 tools/check_setup.py --online` |
| Windows (PowerShell) | `py tools\check_setup.py --online` |

If Arduino keeps its sketchbook somewhere else, add `--sketchbook "<path>"`
(Arduino IDE > File > Preferences > Sketchbook location).

## 1. Why it worked on one computer only

| What is missing on the second computer | Why git does not bring it | Symptom |
|---|---|---|
| `ESP32/secrets_local.h` | git-ignored (it holds keys) | Compile error `secrets_local.h: No such file`, or an old copy without `ADMIN_HOST` / `ADMIN_CA_PEM` |
| Header copies in each sketch folder (`ESP32/EscapeBoxConsole/*.h`) | now committed (they were git-ignored before); made by `tools/build_website.py` | Old code runs if someone edits `ESP32/*.h` and forgets to re-run the script before committing |
| Seeed PN532 library (`PN532_I2C.h`) | not in the Arduino Library Manager | `PN532_I2C.h: No such file or directory` |
| A different ESP32 core / library major version | installed per computer | Many compile errors in Firebase or AsyncWebServer code |
| Console provisioning (device Firebase account and Wi-Fi, stored in the ESP32's NVS) | kept on the board, not in git | Screen shows **USB setup required**; Firebase never signs in |
| `devices/<uid>.active = true` in the database | database data, set by an admin | Sign-in works but every write is **Permission denied** |
| `backend/node_modules` | git-ignored | `Cannot find module 'firebase-admin'` |
| `backend/.env` and the service-account key | must never be in git | The gateway stops with "Gateway configuration is incomplete" |
| Wrong clock, or a network that blocks Google | computer/network setting | TLS errors, `invalid_grant`, token errors |

Hard-coded local paths: none in the firmware or the gateway. The only one
(`/tmp/...` in the website tests) is replaced by a project-local folder that
works on both systems.

## 2. Install the tools (once per computer)

| | Windows | macOS |
|---|---|---|
| Git | git-scm.com (default options) | `xcode-select --install` |
| Python 3.10+ | python.org: tick **Add python.exe to PATH**. Command: `py` | python.org or `brew install python`. Command: `python3` |
| Arduino IDE 2.3.x | arduino.cc | arduino.cc |
| USB driver | CP210x or CH340 driver, if the board does not appear as a `COM` port | usually not needed |
| Node.js 22 LTS (gateway only) | nodejs.org | nodejs.org or `brew install node@22` |
| pyserial (provisioning only) | `py -m pip install pyserial` | `python3 -m pip install pyserial` |

Clone into a folder **without non-English characters and outside OneDrive**,
for example `C:\IOT\IOT_repo` or `~/IOT/IOT_repo`.

## 3. Arduino IDE

1. File > Preferences > *Additional boards manager URLs*:
   `https://espressif.github.io/arduino-esp32/package_esp32_index.json`
2. Boards Manager: **esp32 by Espressif Systems 3.3.x** (tested: 3.3.12).
3. Library Manager (tested versions in brackets):
   - ArduinoJson by Benoit Blanchon (7.4.3)
   - FirebaseClient by Mobizt (2.2.13)
   - ESP Async WebServer by ESP32Async (3.12.1) and Async TCP by ESP32Async (3.6.1)
   - WebSockets by Markus Sattler (2.7.2)
   - Adafruit ILI9341 (1.7.1), Adafruit GFX Library (2.0.1), Adafruit BusIO (1.17.4)
4. Seeed PN532 (manual): download github.com/Seeed-Studio/PN532 (Code > Download
   ZIP). Copy the folders `PN532`, `PN532_I2C` and `NDEF` into the `libraries`
   folder of the sketchbook (Windows: `Documents\Arduino\libraries`, macOS:
   `~/Documents/Arduino/libraries`). Restart Arduino IDE.
5. Remove conflicting old libraries if the checker reports them (me-no-dev
   AsyncTCP/ESPAsyncWebServer, Firebase-ESP-Client, Firebase-ESP32).
6. Tools: Board **ESP32 Dev Module**, Partition Scheme **Minimal SPIFFS (1.9MB APP with OTA)**.
7. Optional check that both firmwares compile (console in the cloud, debug and
   gateway variants, hand unit normal and debug), with the arduino-cli inside
   Arduino IDE 2 and the libraries installed above: `bash tools/compile_firmware.sh`
   (log in `build/compile_log.txt`; uploads nothing). `python3 tools/build_website.py --check`
   also reports any header a sketch includes but does not have.

## 4. Project files that git does not copy

1. **Secrets.** Copy `ESP32/secrets_local.example.h` to `ESP32/secrets_local.h`
   (Windows: `copy ESP32\secrets_local.example.h ESP32\secrets_local.h`,
   macOS: `cp ESP32/secrets_local.example.h ESP32/secrets_local.h`) and fill in
   `FIREBASE_API_KEY`, `FIREBASE_DATABASE_URL`, `ADMIN_HOST`, `ADMIN_CA_PEM`
   (the *public* CA certificate, never a private key). These are the same for
   the whole team: copy the values from your partner in person or from the
   Firebase console, not over chat. A secrets file from before the gateway
   (with only Wi-Fi and an email/password) is **not enough**.
2. **Generated headers.** They are committed, so a fresh clone compiles. After editing anything in `ESP32/` (before committing), run:
   `python3 tools/build_website.py` (Windows: `py tools\build_website.py`).
   Arduino compiles the copies in the sketch folder, not `ESP32/*.h`.
3. Open `ESP32/EscapeBoxConsole/EscapeBoxConsole.ino`, Verify, Upload. The Serial
   Monitor's first line shows the commit it was built from.
4. Once per clone, turn on the pre-commit check (stale copies, secrets files):
   `git config core.hooksPath tools/git-hooks`

## 5. Console identity (each board, once)

The console does not use a password from `secrets_local.h`. Each board gets its
own Firebase account, written over USB into its flash:

1. Create the account: Firebase console > Authentication > Add user (a strong
   password of 16+ characters). Copy its **User UID**.
2. Close the Arduino Serial Monitor, then run, with the board's port:
   - Windows: `py tools\provision_device.py COM5` (Device Manager > Ports shows the number)
   - macOS: `python3 tools/provision_device.py /dev/cu.usbserial-0001` (`ls /dev/cu.*` lists ports)

   The script asks for the email, password and a recovery Wi-Fi. Passwords are
   typed hidden and stay on the board.
3. Register the board **without changing the rules**: an admin opens Firebase
   console > Realtime Database > Data and adds `devices/<User UID>` with child
   `active` = `true` (boolean). The rules only accept writes from registered,
   active devices, so a second team member's board needs this step too.
   `backend/bootstrap.js` registers only the *first* device and admin.

## 6. Gateway (only on the computer that runs it)

**Quick way (gateway on a laptop on the same Wi-Fi as the console):**

| | Command (repository folder) |
|---|---|
| macOS | `python3 tools/local_gateway.py` |
| Windows | `py tools\local_gateway.py` (uses the openssl that comes with Git for Windows) |

It finds the laptop's Wi-Fi address, makes a local certificate authority and an
HTTPS certificate in `~/escape-gateway-keys` (outside the repository), and fills
`ADMIN_HOST`, `ADMIN_PORT` (8443), `ADMIN_ORIGIN` and `ADMIN_CA_PEM` in
`ESP32/secrets_local.h` plus all of `backend/.env`. Put the service-account key
(Firebase console > Project settings > Service accounts > Generate new private
key) into `~/escape-gateway-keys`, run the script again, then `cd backend`,
`npm ci`, `npm start`, and upload EscapeBoxConsole. Run it again (and upload)
whenever the laptop's Wi-Fi address changes; the CA stays the same. Some
campus networks block device-to-device traffic: then use a phone hotspot.

**Manual way:**

1. `cd backend` then `npm ci`
2. Copy `backend/.env.example` to `backend/.env` (Windows: `copy .env.example .env`)
   and fill it in. `.env` is git-ignored. Relative paths are relative to
   `backend/`; on Windows write `C:/keys/escape.json` or `C:\\keys\\escape.json`.
3. Credentials, one of:
   - a service-account key (Project settings > Service accounts > Generate new
     private key). Keep it **outside** the repository, for example
     `C:\escape-keys\` or `~/escape-keys/`, and set `GOOGLE_APPLICATION_CREDENTIALS`;
   - or `gcloud auth application-default login` with an account that has access
     to the project.
4. `npm run check` lists what is missing without showing any value.
5. First setup only: `npm run bootstrap -- ADMIN_UID DEVICE_UID "Admin name"`.
6. `npm start`.

Real environment variables override `backend/.env`, so a CI system or a
`set`/`export` in the shell still works.

## 7. Tests

```
cd backend && npm test                 # gateway logic + configuration checks
npm install --prefix tools/.web-test --ignore-scripts --no-save jsdom@27
node --test tools/test_website.js      # dashboard tests (from the repository root)
```

## 8. Troubleshooting

| Message | Cause | Fix |
|---|---|---|
| `USB setup required` on the screen | board not provisioned | Section 5 |
| `Permission denied` in Serial / dashboard | `devices/<uid>` missing or `active` not `true`, or rules not published | Section 5 step 3; publish `Documentation/firebase_rules.json` |
| Results stay queued with `Permission denied` | the console has not connected to the gateway yet, so its session-ID prefix is not registered | Start the gateway; results upload after the console connects ([admin_management.md](admin_management.md) §6) |
| Console never connects; audit shows `device.install_conflict` | flash erased or board swapped, and its install ID is registered to another device | [admin_management.md](admin_management.md) §6 |
| Changes ask for your password again | step-up: sensitive admin changes need a password from the last 5 minutes | Enter it in the dialog |
| `INVALID_LOGIN_CREDENTIALS` / `auth/invalid-credential` | wrong device email/password, or account from another Firebase project | Provision again with the right account |
| `API key not valid` | `FIREBASE_API_KEY` from another project | Copy the Web API key of this project |
| `Could not load the default credentials` | no `GOOGLE_APPLICATION_CREDENTIALS` and no gcloud login | Section 6 step 3 |
| `invalid_grant` / `Invalid JWT` | computer clock wrong, or the key was deleted | Set time automatically; generate a new key |
| TLS / certificate errors on the ESP32 | `ADMIN_CA_PEM` empty or for another host | Paste the CA that signs the gateway certificate |
| `PN532_I2C.h: No such file` | Seeed library missing | Section 3 step 4 |
| Sketch too big | wrong partition scheme | Minimal SPIFFS |
| Old behaviour after `git pull` | stale header copies | `build_website.py` |
| Nothing reachable from campus Wi-Fi | network blocks Google or uses a login page | try a phone hotspot (`check_setup.py --online`) |

## Security notes

- Never commit or send `secrets_local.h`, `backend/.env`, service-account keys or
  `.pem` private keys. `.gitignore` lists them (every sketch-folder copy too), the
  pre-commit hook refuses them, and `check_setup.py` never prints them.
- `EscapeBoxConsole` must stay in gateway mode (`#define ESCAPE_GATEWAY 1`). The
  sketch stops with `#error` otherwise, and `check_setup.py` reports it.
- Do not loosen `firebase_rules.json` to make a new computer work: register the
  device instead. If a key was shared by mistake, delete it in the Firebase
  console and create a new one.
