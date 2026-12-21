# Dynamic Wi-Fi configuration

**Group 6 · IoT Escape Box · console ESP32 + 2.8" ILI9341 touch screen**

> **Default cloud build (ESCAPE_CLOUD, website on Firebase Hosting):** the touchscreen manages Wi-Fi without any gateway. **Online:** hold the screen 3 s (or BOOT 3 s) on the idle screen → sign in with an **admin** email and password; the console checks them with Firebase itself (`cloud_panel.h`) and opens the Wi-Fi screen. Facilitators and players are refused; 5 wrong passwords lock the sign-in for 60 s; each sign-in and change is written to `/audit` (source `touch`, target = the admin's uid). **Offline:** hold **BOOT** 3 s → offline access screen → **Wi-Fi setup** (physical access inside the box, the same rule as the offline access code; recorded in the offline audit log and uploaded later). Both: only Wi-Fi, never during a game (also not while paused), same screens, keyboard, calibration and colours as before. The website's *Account & settings → Wi-Fi* works too (admins). See section 5 G.
>
> **Access control changed.** The admin PIN described in earlier versions is gone. Wi-Fi settings are for **signed-in admins** only, through the HTTPS gateway (website *Account & settings → Wi-Fi*, or the touchscreen after signing in). See [admin_management.md](admin_management.md). Without the gateway: USB (`tools/provision_device.py PORT --update-wifi`) or the offline dashboard ([offline_mode.md](offline_mode.md)).

After the one-time installation below, the console can move to any 2.4 GHz network from its own touch screen or from the website. Nothing has to be edited, rebuilt or reflashed on **either** ESP32: the hand unit finds the console's new channel by itself.

---

## 1. What changed

| Area | Behaviour |
|---|---|
| **Shared Wi-Fi manager** (`wifi_manager.h`) | One owner of the radio. Non-blocking state machine: connect, reconnect with back-off (5 s → 2 min), scan, try a new network, forget, setup hotspot. The touch screen and the website only send requests and read status snapshots. |
| **Credentials** | Stored in NVS (`Preferences`, namespace `wifi`). `secrets_local.h` WIFI_SSID/PASSWORD are only the **first-install default**; after the first successful connection NVS is the only source. Reconnects automatically after a restart. |
| **Safe change** | A new network is **tried first** and saved only after it really connected (IP received). On failure the previous network is restored and the reason is shown: *Wrong password*, *Network not found*, *No answer (timeout)*. |
| **Touch screen settings** (`wifi_settings_ui.h`) | Landscape 320×240 screens in the website's colours: status (network, IP, signal bars, channel, last error, retry countdown), network list (lock + signal bars, scrolling), hidden network, connecting → result, forget (with confirmation), setup hotspot, QR code to the dashboard, touch calibration. |
| **Keyboard** (`tft_keyboard.h`) | Reusable: modes **abc / ABC / 123·#@** (typed text kept between modes), all 95 printable ASCII characters, 28×34 px keys with gaps, high contrast, cyan press feedback, backspace (repeats when held), space, clear, cancel, OK, eye button to show/hide a password, counter, long text scrolls with a "<" marker. |
| **Website Settings** (`/settings.html` on the gateway, `wifi_settings_web.h` on the console) | Same functions from a phone or laptop: status, scan, choose, hidden network, connect, cancel, forget, hotspot on/off. The gateway forwards each request over the console's authenticated link; the console has no HTTP API of its own. Connect, forget and hotspot need a confirmation and the admin's password from the last 5 minutes, and are refused during a game. |
| **Setup hotspot** | `EscapeBox-Setup`, WPA2, **random 8-digit password shown only on the console screen**, at most 2 devices. Closes after 10 min with no device, or 1 min after a new network was saved. To change networks without the gateway, use offline mode or USB instead. |
| **Access control** | Signed-in **admins** only, checked by the gateway and again on the console (`admin_auth.h`, `gateway_commands.h`). Hold the screen 3 s → sign in with email and password. Holding **BOOT** 3 s opens the same sign-in (online) or the offline access code (offline); it never bypasses sign-in. Every change is in the audit log. Never while a game is running. |
| **Passwords** | Never printed, logged, returned by the API, or shown (masked unless the admin presses the eye). Buffers are wiped after use. Note: NVS is not encrypted (flash encryption is off), so someone who can read the flash chip could read them. That is normal for this kind of device. |
| **ESP-NOW hand module** | Jawad's hand unit already **hunts channels 1..13** when the console stops answering and saves the channel it found. When offline, the console parks its radio on the last router channel (saved in NVS), so the hand finds it at once. `wifiOnChannelChange()` lets the receiver react (log, reset counters). |
| **Offline gameplay** | Games run with or without Wi-Fi. Automatic reconnects **pause while a game is running**, because each attempt scans all channels and would interrupt the hand module mid-game. |
| **ESP-NOW test sketch** | `EspNowPerfTest` no longer needs the network name: it hunts channels like the hand unit. |

**LVGL:** considered as the lecture suggests, but not used. It isn't installed, would add ~200–300 KB of flash (the sketch is already 1.35 MB) and a 10–20 KB draw buffer, and would have to take over the screen from the existing Adafruit_GFX game screen. The settings use a small widget layer (`ui_theme.h`, `tft_keyboard.h`) on the existing Adafruit_GFX/ILI9341 code instead. Moving to LVGL later only replaces those two files and `wifi_settings_ui.h`.

---

## 2. Files

| File | Status |
|---|---|
| `ESP32/wifi_manager.h` | **Rewritten** (old `connectToWiFi()`, `isWiFiConnected()`, `printVisibleNetworks()` kept for the test sketches) |
| `ESP32/wifi_settings_ui.h` | New: touch screen settings |
| `ESP32/tft_keyboard.h` | New: on-screen keyboard |
| `ESP32/touch_xpt2046.h` | New: XPT2046 touch driver + calibration in NVS (no library) |
| `ESP32/ui_theme.h` | New: colours (website palette) and button/icon helpers |
| `ESP32/admin_auth.h` | Grant checks for commands from the gateway (role, scope, sequence) |
| `ESP32/wifi_settings_web.h` | Wi-Fi requests from the gateway (after its admin check) |
| `Website/settings.html`, `Website/settings.js` | New: Settings page |
| `Website/index.html`, `Website/style.css` | "Settings" link in the header |
| `ESP32/EscapeBoxConsole/EscapeBoxConsole.ino` | Uses the manager (non-blocking start), quiet mode during games, settings on long press / BOOT button |
| `ESP32/espnow_perf.h`, `ESP32/EspNowPerfTest/EspNowPerfTest.ino` | Channel hunt instead of a fixed network name |
| `ESP32/secrets_local.example.h` | Public project settings; WIFI_* only for the standalone test sketches |
| `tools/build_website.py` | Copies the new headers |
| `ESP32/website_data.h` | Regenerated |

**Dependencies:** none new. Uses the ESP32 Arduino core 3.3.x (WiFi, Preferences, esp_wifi, and Espressif's `qrcode` component, which ships with the core), Adafruit ILI9341 + GFX, ESP Async WebServer + Async TCP, ArduinoJson 7. The touch driver is built in.

**API:** `POST https://<gateway>/api/action` with `op` = `wifiStatus`, `wifiNetworks`, `wifiScan`, `wifiConnect` (`ssid`, `password`, `confirm`), `wifiCancel`, `wifiForget` (`confirm`), `wifiHotspot` (`on`, `confirm`). Admin session cookie required.

---

## 3. One-time installation (per console)

1. Arduino IDE → **Tools → Partition Scheme → "Minimal SPIFFS (1.9MB APP with OTA/190KB SPIFFS)"**. The sketch is 1.35 MB, more than the default 1.2 MB app partition. NVS (session counter, Wi-Fi, device identity) is kept.
2. Provision the board over USB (`tools/provision_device.py`): its first network is the recovery Wi-Fi entered there. See [admin_management.md](admin_management.md).
3. `python3 tools/build_website.py`, then compile and upload `EscapeBoxConsole`.
4. The hand unit needs nothing new: it keeps hunting channels as before.

From then on: **no code changes, rebuilds or reflashing to change networks.**

---

## 4. Team responsibilities

| Member | Task |
|---|---|
| **Alice** (Wi-Fi, web, cloud) | Owns `wifi_manager.h`, `wifi_settings_web.h`, the Settings page and `admin_auth.h`. Runs the website and gateway tests below. |
| **Nour** (display, touch, console hardware) | Owns `touch_xpt2046.h`, `tft_keyboard.h`, `wifi_settings_ui.h`, `ui_theme.h`. Checks that touch works on the carrier PCB (T_CS = GPIO21, shared VSPI; `TOUCH_Z_THRESHOLD` if touches are missed or ghost touches appear) and that the keyboard is easy to use (user test). **Merges `ESP32/HandReceiverTest/HandReceiver.*` into EscapeBoxConsole.** When doing so: call `HandReceiver::begin()` after `wifiManagerBegin()`; register `wifiOnChannelChange()` to log the new channel; keep only ONE ESP-NOW receive callback (set `ESPNOW_PERF_OWN_CALLBACK 0` and call `espNowPerfHandleRx()` first inside the receiver's callback, see `espnow_perf.h`). |
| **Jawad** (hand unit, ESP-NOW) | Nothing to change for network switching: the channel hunt in `HandLinkSender` already re-finds the console. Verify it with the test in §5 D and measure how long the re-sync takes (`hops` in the hand unit's stats). Keep **unicast** mode: broadcast mode has no channel hunt. |
| **Everyone** | Never commit `secrets_local.h`. Don't hard-code networks or channels anywhere: use the Settings. |

---

## 5. Hardware testing

**A. First start and restart**
1. Upload, open the Serial Monitor: `[WIFI] connecting to "…"`, then `[WIFI] connected to "…", IP …, channel N`.
2. Press EN (reset): it reconnects by itself to the saved network.

**B. Touch screen** (console in IDLE)
1. Hold the screen 3 s → (first time) calibration: tap the three crosses → sign-in keyboard (email, then masked password).
2. Wrong password → "Request declined". A facilitator or player account → no Wi-Fi tile. An admin → home with the Wi-Fi tile.
3. **Networks** → list with signal bars and locks → choose one → keyboard: type in abc, ABC and 123/#@ (the text stays), hold backspace, try the eye, CLR, X, OK.
4. Wrong password → "Wrong password · Previous network kept" and the console is back on the old network.
5. Right password → "Connected · IP …". Restart → it comes back on the **new** network.
6. **Hidden**, **Forget** (console goes offline, games still work), **QR code** (scan with a phone → dashboard opens), **Touch** (recalibrate).
7. Leave the settings untouched for 2 minutes → they close. Start a game from the website while they're open → they close.

**C. Changing networks without the gateway**
1. USB: `python3 tools/provision_device.py PORT --update-wifi`. Wrong device password ×3 → locked 1 min. Right password → "Wi-Fi updated"; the console tries the new network and keeps the old one on failure.
2. Offline mode: wait for "OFFLINE" on the bottom line, hold **BOOT** 3 s, join `EscapeBox-Offline`, open `http://192.168.4.1/`, enter the code, *Console Wi-Fi*. During a game → "Finish or reset the game first".
3. After reconnecting, the audit log shows `offline.wifi` (source offline).

**G. Touchscreen in the default cloud build (no gateway)**
1. Online, IDLE: hold the screen 3 s → sign in with a **facilitator** account → "Admin account required for Wi-Fi settings". With a wrong password 5 times → "Too many wrong passwords. Wait 60 s."
2. Sign in as an **admin** → the Wi-Fi screen opens directly (no Home button: other administration is on the website). Networks → choose → password → "Change network?" → Yes. Wrong password → previous network kept. Right one → connected, used again after a restart. The website's audit log shows `touch.login` and `touch.wifiConnect` with the admin's uid.
3. Start a game from the website while the settings are open → they close. Pause the game, hold the screen or BOOT 3 s → nothing opens.
4. Offline (router off, bottom line "OFFLINE"): hold the screen 3 s → "Offline · Hold the BOOT button 3 s, then tap Wi-Fi setup". Hold BOOT 3 s → offline access screen → **Wi-Fi setup** → the same Wi-Fi screen without sign-in (Hotspot disabled: offline mode runs its own). Choose the working network → connected → when online, the audit log shows `offline.wifi`.
5. The Serial Monitor never shows a password; after closing the settings, sign in again is required.

**D. ESP-NOW re-sync (needs the hand unit)**
1. Hand unit linked (`[link]` acks in its Serial Monitor). Move the console to a network on a **different channel**.
2. The hand unit prints `console not answering: searching channels` and then `console found on channel N`. Note how long it took. Tilt input works again with no reflash.
3. Forget the network (console offline): the hand stays or gets re-linked on the parked channel.

**E. Website Settings**
1. `https://<gateway>/settings.html` → sign in as admin → **Wi-Fi** → status refreshes every 2 s.
2. Scan, connect (asks for your password if you signed in more than 5 minutes ago; wrong network password → clear error, old network kept), cancel, hotspot on/off.
3. As a facilitator or player, `wifiStatus` and `wifiConnect` answer 403. Without a session, 401.

**F. Robustness**
- Switch the router off for 30 s during **IDLE** → the status shows "Offline · retry in …" → it reconnects by itself.
- Switch it off **during a game** → the game continues and no reconnect attempt is made until the game ends (no hand module dropouts).
- Network out of range → "Network not found". Router with MAC filtering / no DHCP → "No answer (timeout)".

---

## 6. Verification checklist

- [ ] Partition scheme set to Minimal SPIFFS; board provisioned over USB
- [ ] Boots and reconnects to the saved network after a restart
- [ ] Touch calibration done and saved (survives restart)
- [ ] Settings need an admin sign-in (screen and website); online, BOOT never bypasses it; changes appear in the audit log
- [ ] Cloud build: touchscreen admin sign-in checked with Firebase; facilitator refused; offline BOOT → Wi-Fi setup works without internet
- [ ] Settings can't be opened while a game is running, and close if a game starts
- [ ] Scan shows networks with signal and lock; hidden network works
- [ ] Keyboard: three modes, all characters reachable, text kept between modes, backspace/space/clear/cancel/OK/eye work
- [ ] Wrong password → clear message, previous network kept
- [ ] New network saved only after success, used after restart
- [ ] Forget works; games still run offline
- [ ] Hotspot: password only on the screen, join QR works, closes by itself
- [ ] Dashboard QR code opens the website
- [ ] Hand unit re-links after a channel change with no reflash
- [ ] No password appears in the Serial Monitor, the API answers or the page source
- [ ] Dashboard, WebSocket protocol, Firebase upload and the game work as before
