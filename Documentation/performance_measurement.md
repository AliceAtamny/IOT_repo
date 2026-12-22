# Performance measurements (developers only)

**Group 6 · IoT Escape Box · added after mentor feedback**

This is a measurement mode for testing and for the POC presentation. It changes nothing that a player or facilitator sees. The display and the website look the same, and the WebSocket protocol (v1.1) and the Firebase records don't change. Results are printed only to:

- the **Arduino Serial Monitor** (console and hand-module boards), and
- the **browser's Developer Console** (F12 → Console) on the dashboard.

---

## 1. Turning it on and off

| Where | How to turn it on | Default |
|---|---|---|
| Console firmware | In `ESP32/EscapeBoxConsole/EscapeBoxConsole.ino`, set `DEBUG_MODE` to `1` (or build with `-DDEBUG_MODE=1`, as `tools/compile_firmware.sh` does), then upload | `0` (off) |
| Hand unit firmware | `HandUnit/HandUnit/hand_config.h`: `DEBUG_MODE 1` (or `-DDEBUG_MODE=1`). Serial commands `perf`, `perfreset` | `0` (off) |
| Website | Add `?debug` to the address: `https://escaperoomgroup6.web.app/index.html?debug` (Firebase Hosting), `http://192.168.4.1/?debug` (offline mode) or the gateway page. No rebuild needed | off |
| ESP-NOW test board | `ESP32/EspNowPerfTest/EspNowPerfTest.ino` (always measures) | – |

When `DEBUG_MODE` is `0`, every measurement macro compiles to nothing, so there's no extra code, RAM or timing calls. In the simulation (index.html opened as a file, or `?sim`) the website **never** measures, because the simulator's delays are invented.

**Flash size:** with `DEBUG_MODE 1` the console sketch is a little larger than the default 1.2 MB app partition. The normal build is already about 99 % full. In Arduino IDE choose **Tools → Partition Scheme → "Minimal SPIFFS (1.9MB APP with OTA/190KB SPIFFS)"**. Saved data (NVS: the session counter) isn't affected.

After changing any file in `ESP32/` or `Website/`, run `python3 tools/build_website.py` from the repo root, as usual.

---

## 2. How the times are taken (and why they can be trusted)

- **One clock per measurement.** Every interval starts and stops on the same device: `esp_timer_get_time()` (µs) on an ESP32, `performance.now()` (ms, sub-ms resolution) in the browser. The console, the hand module and the browser are never subtracted from each other.
- **Across two devices, only round trips are measured.**
  - ESP-NOW: the sender stamps a ping with its own clock, the console echoes the stamp back, and the sender computes the RTT.
  - Website: command sent → its ack arrives, timed in the browser.
  - One-way latency is **not** reported. RTT/2 is only an estimate.
- **Configured intervals are never reported as response times.** The 300 ms NFC poll, the 500 ms / 2 s periodic `state`, the 3 s WebSocket retry, the 5 s Firebase retry and the ESP-NOW ping rate are settings. Where a measured interval necessarily contains one, the metric's description says so (see the tables).
- **Printing never sits inside a measurement.** Samples are recorded at once and printed at the end of `loop()`. The Serial TX buffer is enlarged in DEBUG_MODE so printing doesn't block.
- **"Queued" means handed to the WebSocket library.** On the console, "`state` queued" is when AsyncWebSocket accepted the message, not when it reached the browser. The browser metrics cover the rest.

**Statistics** (both sides, in ms):
- `n`: all samples since boot or reset
- `avg`, `min`, `max`: over all samples
- `p95`: nearest-rank 95th percentile over the last 100 samples (console) or 500 (browser)

Marked **(few)** when based on fewer than 20 samples. Use at least 20, preferably 50+, before presenting a P95.

---

## 3. What is measured

### Console (Serial Monitor; keys: `p` = report, `x` = reset)

| Metric | Starts | Stops | Needs |
|---|---|---|---|
| `input.serial->state_queued` | tilt/button key read in `loop()` | game updated and `state` queued | console only (Serial `w a s d b` during a game) |
| `input.espnow_rx->state_queued` | ESP-NOW tilt packet received | game updated and `state` queued | **hand module firmware + ESP-NOW receiver (not written yet; see §6)** |
| `ws.cmd_rx->ack_queued` | command frame arrives (AsyncTCP task) | `ack` queued | console + browser |
| `ws.cmd_rx->state_queued` | command frame arrives | new `state` queued | console + browser |
| `nfc.read_call(card)` | `readPassiveTargetID()` called | returned with a card | **PN532 reader + card** |
| `nfc.read_call(no card)` | same call | returned, no card | **PN532** (shows how long each poll blocks `loop()`; not printed per sample) |
| `nfc.uid->player_identified` | UID returned by the PN532 | player set, event + `state` queued | **PN532 + registered card** (Serial `c`/`v` aren't counted) |
| `fb.request_ok` / `fb.request_failed` | one Firebase SET or GET starts | confirmed answer / error, refusal or 20 s timeout | WiFi with internet |
| `fb.game_end->write_confirmed` | game ends, result queued | Firebase confirms the write | internet. **Includes** any offline wait and 5 s retries |
| `fb.game_end->saved_verified` | game ends | write confirmed **and** read-back matched (`RESULT_SAVED`) | same |
| `fb.clock_sync` | WiFi up, clock not set | valid clock (NTP or HTTP fallback) | internet. On ICST it includes the 8 s NTP wait before the HTTP fallback |
| `fb.sign_in` | sign-in (or token refresh) starts | signed in | internet |
| `fb.reconnect_outage` | `firebaseConnected` goes false | true again | internet (pull the router's uplink, or a failed request) |
| `wifi.first_connect` | `WiFi.begin()` at boot | IP address received | WiFi |
| `wifi.reconnect_outage` | WiFi disconnected event | IP address received again | WiFi (switch the AP off/on or walk out of range) |
| `loop.iteration` | start of `loop()` | end of `loop()` | console only. The longest delay any input can wait (NFC poll, screen redraw); not printed per sample |
| `input.espnow_rx->state_queued` | the radio callback delivered a hand-unit step/press (`HandReceiver::lastRxUs()`) | game updated, `state` queued | **real hand unit** |
| `input.espnow_rx->tft_drawn` | same | the robot's two cells redrawn on the TFT | **real hand unit + TFT** |
| `tft.full_redraw` / `tft.move_redraw` | `drawScreen()` / the two-cell redraw of a move starts | finished (SPI done) | TFT |
| `hand.link_lost->back` | link declared lost (no message for 1 s) | first message back. Add the 1 s detection timeout for the full outage | real hand unit (switch it off and on) |
| `cloud.cmd_rx->ack_saved` | a website command read from `/console/inbox` | its ack confirmed written to RTDB (one sample per update) | cloud build, internet |
| `cloud.input->state_saved` | a hand/Serial input changed the game | the next `/console/state` write confirmed by RTDB (includes the 700 ms state rate limit) | cloud build, internet |

Loss lines (`PERFLOSS,name,received,lost,loss_pct`) with the `p` report: `hand.packets(link_up)` and `hand.packets(all)`, counted from the sequence numbers in every real hand message (gaps = lost; duplicates are dropped and counted separately).

**Fixed (Dec 2026):** with `DEBUG_MODE 1` the ping responder used to register its own ESP-NOW receive callback after `hand.begin()`, which replaced the hand receiver's callback, so every hand move was lost in a debug build. A board has one receive callback: now `HandReceiver` owns it and passes each packet to `espNowPerfHandleRx()` first (`HandReceiver::setRawFilter`). Perf pings are answered there and never reach the game.

The ESP-NOW counters are also printed with the `p` report (pings answered by the console).

### ESP-NOW (Serial Monitor of the **second ESP32** running `EspNowPerfTest`)

| Metric / count | Meaning |
|---|---|
| `espnow.rtt` | ping sent → pong received, on the second board's clock |
| `espnow.send->mac_report` | `esp_now_send()` → send callback (MAC-layer delivery report) |
| MAC acked / MAC failed (%) | unicast frames the console's radio acknowledged / did not (after radio retries) |
| pongs / lost (%) | pings with a pong / with no pong after 500 ms (application-level loss) |
| late, dup | pongs that came after the timeout / unexpected repeats |

### Hand unit (Serial Monitor of the hand unit, `DEBUG_MODE 1`; commands `perf`, `perfreset`)

| Metric / count | Starts | Stops |
|---|---|---|
| `hand.detect->send` | tilt step or button press decided | first `esp_now_send()` of that message |
| `hand.tx->acked` | one radio attempt (`esp_now_send()`) | send callback with success = the console's radio acknowledged it |
| `hand.event->acked` | step/press decided | acknowledged by the console, **including** resends |
| `hand.events_not_delivered` (loss line) | steps/presses delivered vs. given up after retries or dropped as too old (250 ms) | |
| `hand.radio_attempts_unacked` (loss line) | radio attempts acknowledged vs. not | |

All on the hand unit's own clock. Fake steps typed on its Serial (`u d l r p`) go through the same path: `perfreset` before a real test.

### Website (browser Developer Console; `escapePerf.report()`, `.csv()`, `.download()`, `.reset()`)

On Firebase Hosting (the default cloud build) the command metrics are named `cloud.*` instead of `ws.*`: `cloud.cmd->ack` is a full round trip through Firebase (write to `/console/inbox`, the console's next poll, its ack written and read back). Extra metrics there: `cloud.console_online` (page asked for the console → first fresh state), `rtdb.connect` (page start → Realtime Database connected), `rtdb.reconnect_outage`, `rtdb.cmd_write_confirmed` (command handed to the SDK → server confirmed the write), `hosting.ttfb`, `hosting.page_load` and `hosting.asset` (Navigation and Resource Timing of the page from Firebase Hosting; `page.*` when served by the console or gateway) and `game.end->result_saved_seen` (`GOAL_REACHED`/`TIME_UP` → `RESULT_SAVED`, both seen by this browser). `escapePerf.download()` saves the table as a CSV file; nothing is uploaded and nothing appears on the page.

| Metric | Starts | Stops |
|---|---|---|
| `ws.cmd->ack` | command handed to `WebSocket.send` | its `ack` arrives (**round trip** incl. console processing) |
| `ws.cmd->state_rendered` | command sent | the `state` after its ok ack is rendered (DOM updated) |
| `ws.cmd->next_frame` | command sent | next animation frame after that render (painted right after) |
| `ui.state_rx->rendered` | any `state` arrives (before `JSON.parse`) | `render()` finished |
| `ui.state_rx->next_frame` | any `state` arrives | next animation frame (skipped while the tab is hidden) |
| `ws.handshake` | `new WebSocket()` | connection open |
| `ws.reconnect_outage` | link seen as lost | open again. After a socket close this **includes the configured 3000 ms retry wait**. After the 6 s "no message" watchdog the page reconnects at once, but the 6 s of silence before it are **not** included |

**Game state update → website rendering, end to end:** the console's own part is `input.*->state_queued`, measured on the console. The browser's part is `ui.state_rx->rendered` / `next_frame`, measured in the browser. The network part in between can't be measured one way without synchronized clocks. `ws.cmd->ack` gives the round trip, so use RTT/2 only as an estimate, and label it that way.

---

## 4. Testing step by step

### A. Without extra hardware (console + laptop only)

1. Set `DEBUG_MODE 1`, select the Minimal SPIFFS partition scheme, then run `python3 tools/build_website.py` and upload.
2. In the Serial Monitor (115200), check for `[PERF] DEBUG_MODE on` and `[PERF] wifi.first_connect = …`, then `fb.clock_sync`, `fb.sign_in`.
3. Open `http://<console-ip>/?debug` in Chrome, press F12 → Console. Check for `[PERF] ws.handshake = …`.
4. Play a game. Send `c` in the Serial Monitor, then press **Start** on the website. Make moves with `w a s d` in the Serial Monitor, use **Pause / Resume** with `b`, and finally **Reset**. Repeat several games (aim for **≥ 30 moves** and **≥ 20 commands**).
5. Collect the results:
   - Serial Monitor: send `p`. Copy the table and the `PERFCSV,…` lines into a spreadsheet.
   - Browser console: run `escapePerf.report()` for a table, or `copy(escapePerf.csv())` (Chrome) to put CSV on the clipboard.
6. Reconnection tests:
   - **WebSocket:** reload the page or briefly disconnect the laptop's WiFi → `ws.reconnect_outage`, `ws.handshake`.
   - **WiFi:** switch off the hotspot/AP for ~10 s and back on → `wifi.reconnect_outage`, then `fb.reconnect_outage`.
   - **Firebase only:** keep WiFi but cut the internet uplink → `fb.request_failed`, `fb.reconnect_outage`.
7. Press `x` (Serial) and run `escapePerf.reset()` (browser) between test scenarios so each table holds one scenario.

### B. Needs the PN532 card reader

Wire the PN532 (the console currently reports "NFC missing"). Tap a registered card 20+ times, pressing **Reset** between taps (cards are read only in IDLE) → `nfc.read_call(card)`, `nfc.uid->player_identified`, and `nfc.read_call(no card)` for the blocking cost of each poll.

### C. Needs a second ESP32 (ESP-NOW latency and loss)

1. Console with `DEBUG_MODE 1` prints `[PERF] ESP-NOW ping responder ready. Console MAC …, WiFi channel N`.
2. Put that MAC in `CONSOLE_MAC` in `ESP32/EspNowPerfTest/EspNowPerfTest.ino` (and `CONSOLE_WIFI_SSID` if not `ICST`). Run `build_website.py` and upload to the second board.
3. Its Serial Monitor prints the RTT and loss counts every 10 s. Test at several distances, through the box wall, and with a hand/body in the way. Press `x` between scenarios and `p` for the table.
4. Note: the console's WiFi uses modem power-save by default, which can delay or drop ESP-NOW frames. If loss or RTT is high, that is a real finding for Jawad's integration (`esp_wifi_set_ps(WIFI_PS_NONE)` on the console is the usual fix). Measure before and after.

### D. Needs the real hand module

1. Build both boards with `DEBUG_MODE 1` (`tools/compile_firmware.sh debug` checks they compile) and upload.
2. Play a game with the real hand unit: about 50 tilts and 10 button presses. Console `p` gives `input.espnow_rx->state_queued`, `input.espnow_rx->tft_drawn` and the `hand.packets` loss lines; hand unit `perf` gives `hand.detect->send`, `hand.tx->acked`, `hand.event->acked` and its delivery loss.
3. Reconnection: switch the hand unit off for ~5 s during a game and on again, 10 times: `hand.link_lost->back` (+1 s detection), and check the game paused and needed a button press each time.
4. Copy the `PERFCSV,` and `PERFLOSS,` lines from both Serial Monitors into the results sheet. Until these runs are done, **no numbers for these metrics exist**: do not present any.

---

## 5. Presenting the results (POC)

For each metric give: **n, average, min, max, P95**, the test conditions (network, distance, number of games, date), and which device's clock measured it. Suggested slide table:

| Path | Measured on | n | avg | P95 | max |
|---|---|---|---|---|---|
| Website command → ack (round trip) | browser | | | | |
| Website command → screen updated | browser | | | | |
| Tilt input → game state ready (console processing) | console | | | | |
| ESP-NOW round trip / loss % | 2nd ESP32 | | | | |
| NFC card read → player identified | console | | | | |
| Game end → Firebase confirmed | console | | | | |
| WiFi / WebSocket / Firebase reconnect | console / browser | | | | |

Keep the notes: "one-way = RTT/2 estimate", "reconnect outage includes the 3 s configured retry", "game end → saved includes retries if offline".

### First test run (20 Dec 2026, ICST WiFi, console + Chrome, Serial keys instead of the hand module)

These are real samples, but **too few for a P95**. They show what the tool finds, not final POC numbers.

| Metric | n | avg | min | max |
|---|---|---|---|---|
| `input.serial->state_queued` (console) | 14 | 1.94 | 1.65 | 3.26 |
| `ws.cmd_rx->ack_queued` (console) | 7 | 3.20 | 1.72 | 6.18 |
| `ws.cmd->ack` round trip (browser) | 7 | 586.6 | 68.9 | 1737.9 |
| `ui.state_rx->rendered` (browser) | 113 | 0.63 | 0.0 | 10.5 |
| `ui.state_rx->next_frame` (browser) | 113 | 17.8 | 0.3 | 154.9 |
| `fb.request_ok` (console) | 2 | 4122 | 1023 | 7221 |
| `fb.game_end->saved_verified` (console) | 1 | 8407 | – | – |
| `fb.clock_sync` / `fb.sign_in` (console) | 1 / 1 | 8466 / 1546 | – | – |
| `wifi.first_connect` (console) | 1 | 19883 | – | – |
| `loop.iteration` (console) | 957 850 | 0.15 | 0.04 | **7127.7** |

What it shows:
- **The console's own work is fast:** a few ms per input or command.
- **The browser↔console round trip is 70–1740 ms**, so the delay is in the WiFi/TCP path, not in the game code. Next step: repeat with more samples, and with the console's WiFi power-save off, to see whether that is the cause.
- **One `loop()` pass took 7.1 s,** the same time as the first Firebase write (7.2 s): the TLS connection to Firebase blocks the main loop. During that time inputs and WebSocket updates wait, and the browser's 6 s watchdog reconnected once (`ws.reconnect_outage` 49 ms, excluding the silence). This is the most important thing to fix before the hand module is connected.
- **`wifi.first_connect` was 19.9 s:** the first 15 s attempt failed and the board connected on the retry.
- **`fb.clock_sync` is 8.5 s** because NTP is blocked on ICST and the HTTP fallback starts after 8 s.

---

## 6. Hand-module integration (done)

The console's receive callback is `HandReceiver.cpp` (copied from `ESP32/HandReceiverTest/`). It stamps each message with `esp_timer_get_time()` in the callback (`lastRxUs()`), calls the raw filter first (perf pings), and the sketch records `input.espnow_rx->*` after `tilt()` / `pressButton()`. Game-packet loss comes from the sequence numbers in `HandLinkTracker`. On the hand unit, `HandLinkSender.cpp` records `hand.detect->send`, `hand.tx->acked` and `hand.event->acked` (callback time, not loop time). `perf_metrics.h` is copied into `HandUnit/HandUnit/` by `tools/build_website.py`.
