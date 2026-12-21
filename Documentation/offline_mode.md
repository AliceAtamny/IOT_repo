# Offline mode (no internet)

**Group 6 · IoT Escape Box console**

In normal operation nothing changes: the console has no listener, and browsers reach it only through the gateway. When the gateway has been unreachable for **30 s** (Wi-Fi lost, or Wi-Fi without internet), the console switches to offline mode by itself.

| | Normal (online) | Offline mode |
|---|---|---|
| Dashboard | `https://<gateway>/` (accounts) | `http://192.168.4.1/` on Wi-Fi **EscapeBox-Offline** |
| Who can control | signed-in admins / facilitators | anyone with the **access code** from the console screen |
| Players, cards | managed through the gateway | identification works from the console's local copy; management needs the gateway (unchanged) |
| Console Wi-Fi | admins, through the gateway | *Console Wi-Fi* on the offline page, between games only |
| Audit | every action in `/audit` | kept in the console's flash (32 events), uploaded when the gateway is back |
| Results | uploaded right after each game | kept in NVS (up to 5, survive power loss), uploaded when Firebase is reachable |
| ESP-NOW hand unit | works | works (the access point stays on the radio's channel) |

## How a facilitator uses it

1. The console's bottom line shows **OFFLINE - local access: hold BOOT**.
2. Hold the console's **BOOT** button for 3 s (not during a game). The screen shows the Wi-Fi name, its password with a QR code to join, the address and a **6-digit access code**. Touch to close (or it closes after 60 s).
3. Join **EscapeBox-Offline**, open `http://192.168.4.1/` and enter the access code once. The usual dashboard works: watch the game, Start / Pause / Resume / Reset.
4. When the internet is back, the console reconnects to the gateway and uploads the pending results. Offline mode ends 10 s later, but **never during a game**: a game being run locally finishes locally. The local page then says the console is online again.

## Security

- The local dashboard and WebSocket exist **only in offline mode** and answer **only devices on EscapeBox-Offline**. Requests from the router side are refused.
- Physical presence is required: the Wi-Fi password (WPA2) and the access code are shown only on the console screen after BOOT is held, and both are **new each time** offline mode starts.
- The browser must send the code before it receives anything; it is checked in constant time. 5 wrong codes lock local access for 60 s, doubling up to 15 min. At most 3 devices on the access point and 2 signed-in dashboards. Accounts, player management and settings are not available offline; only the console's Wi-Fi network can be changed (between games).
- The code is a single shared credential with no roles: whoever reads it from the screen can Start, Pause, Resume and Reset any player's game. Reset needs `confirm:true`, as online.
- Every accepted or wrong code, lock-out, command and Wi-Fi change is stored in flash and sent to the gateway's audit log (source `offline`) once it is reachable.
- Plain HTTP on a WPA2 network that exists only while offline is the accepted trade-off. The code is never stored by the console after offline mode ends.

## Files

| File | Change |
|---|---|
| `ESP32/offline_mode.h` | New: offline detection, access point, local web server + WebSocket, code sign-in |
| `ESP32/offline_screen.h` | New: the BOOT access screen |
| `ESP32/gateway_commands.h` | Acks, events and state also go to local dashboards; local commands enter the game |
| `ESP32/wifi_manager.h` | Offline access point (no idle timeout); reconnect attempts every minute even while devices are on it |
| `ESP32/game_results.h` | Persistent results queue (earlier commit 5119dbd) |
| `ESP32/EscapeBoxConsole/EscapeBoxConsole.ino` | Offline loop, BOOT shows the access screen while offline, bottom line |
| `Website/script.js` | Local mode: `ws://` + access code, offline notices |
| `tools/build_website.py` | Copies the new headers |

## Hardware tests (to run)

Before testing: install Nour's Seeed PN532 library, plug the console in, provision it over USB (`tools/provision_device.py`), set the Minimal SPIFFS partition scheme. Without `ADMIN_HOST`/CA configured the gateway never connects, so the console enters offline mode 30 s after boot: that is enough for tests 1–5.

| # | Scenario | Expected | Result |
|---|---|---|---|
| 1 | Boot with no gateway | "OFFLINE" on the bottom line after ~30 s; Serial `[OFFLINE] ... offline mode on` | |
| 2 | BOOT 3 s | access screen with SSID, password, QR, code | |
| 3 | Phone joins, opens 192.168.4.1, wrong code ×5 | refused, then locked 60 s | |
| 4 | Right code; play a full game locally | state live, commands acked, hand unit works | |
| 5 | Game ends offline | result queued; `[RESULTS] 1 result(s)` after a reset | |
| 6 | Power off with 2 results queued, power on | both still queued, uploaded when online | |
| 7 | 5 results queued, press Start | refused with RESULTS_QUEUE_FULL | |
| 8 | Internet back (gateway configured) | gateway reconnects, results uploaded (RESULT_SAVED), offline mode ends 10 s later | |
| 9 | Internet back during a local game | offline mode stays until the game ends | |
| 10 | Router side tries http://<console-ip>/ while offline | refused (403 / connection closed) | |
| 11 | Send `{"type":"command","cmd":"RESET","id":9}` without `confirm` | ack `CONFIRM_REQUIRED`, state unchanged | |
| 12 | *Console Wi-Fi* during a game, then between games | refused (`GAME_RUNNING`), then the console tries the network | |
| 13 | Back online | audit log shows the offline code attempts, commands and Wi-Fi change with source `offline` | |
