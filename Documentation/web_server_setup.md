# ESP32 web server, WebSocket, Firebase and results (Tasks 3–6) · setup and integration

Owner: Alice · Group 6 · Implements protocol v1.1 §1: the console serves the dashboard at `http://<console-ip>/` on port 80.

## Files

| File | What it is | Edit it? |
|---|---|---|
| `Website/` | The dashboard: the single source of truth | Yes |
| `tools/build_website.py` | Packs `Website/` into `ESP32/website_data.h` and copies the module headers into sketch folders | Rarely |
| `ESP32/web_server.h` | HTTP server module (ESPAsyncWebServer, port 80, ready for `/ws`) | Yes (Alice) |
| `ESP32/website_data.h` | Generated gzip copy of the website, stored in flash | **No** (generated) |
| `ESP32/wifi_manager.h`, `ESP32/secrets_local.h` | WiFi module and credentials (credentials are git-ignored) | Alice |
| `ESP32/WebServerTest/WebServerTest.ino` | Test sketch for WiFi + HTTP server | Yes |
| `ESP32/WebServerTest/*.h` | Copies made by the script (git-ignored) | **No** |
| `ESP32/ws_link.h` | WebSocket module (Task 4): `ws://<console-ip>/ws`, `ConsoleState`, commands queue, ack/state/event | Yes (Alice) |
| `ESP32/WebSocketTest/WebSocketTest.ino` | Test sketch for Task 4: a stand-in game driven from the Serial Monitor | Yes |
| `ESP32/WebSocketTest/*.h` | Copies made by the script (git-ignored) | **No** |
| `ESP32/firebase_link.h` | Firebase module (Task 5): sign-in from the unit test, `/sessions/<sessionId>`, async set/get/remove | Yes (Alice) |
| `ESP32/secrets_local.example.h` | Template for `secrets_local.h` (WiFi + Firebase), placeholders only | Yes |
| `ESP32/FirebaseTest/FirebaseTest.ino` | Test sketch for Task 5: sign in, write/read/delete a test record under `/sessions` | Yes |
| `ESP32/FirebaseTest/*.h` | Copies made by the script (git-ignored) | **No** |
| `ESP32/game_results.h` | Task 6: game record (§8), upload queue, write + read-back check | Yes (Alice) |
| `ESP32/GameResultTest/GameResultTest.ino` | Test sketch for Task 6: simulated game ends saved to `/sessions` | Yes |
| `ESP32/GameResultTest/*.h` | Copies made by the script (git-ignored) | **No** |

## One-time setup (Arduino IDE)

1. Boards Manager: **esp32 by Espressif Systems** (3.x). Board: **ESP32 Dev Module**.
2. Library Manager: install **ESP Async WebServer** by ESP32Async, **Async TCP** by ESP32Async and **ArduinoJson** by Benoit Blanchon (7.x) and **FirebaseClient** by Mobizt (2.x).
   Remove any old copy of `ESPAsyncWebServer` or `AsyncTCP` by me-no-dev from `~/Documents/Arduino/libraries`.
3. `ESP32/secrets_local.h` must exist with `WIFI_SSID`, `WIFI_PASSWORD` and the four `FIREBASE_*` values. Copy `ESP32/secrets_local.example.h` to start. Never commit it.

## Every time the website changes

```
python3 tools/build_website.py
```

Then compile and upload. The Serial Monitor prints the build ID so you can confirm the new version is on the board.

## Integrating into the console firmware (Nour)

1. Generate the copies into the firmware's sketch folder:
   `python3 tools/build_website.py --sketch ESP32/<ConsoleSketchFolder>`
2. In the main `.ino`:
   ```cpp
   #include "wifi_manager.h"
   #include "web_server.h"

   void setup() {
     Serial.begin(115200);
     // ... display, RFID, ESP-NOW ...
     connectToWiFi();
     startWebServer();
   }

   void loop() {
     webServerLoop();   // non-blocking, a few microseconds
     // ... game loop ...
   }
   ```
3. Rules:
   - Include `wifi_manager.h` in **one** file only, because `secrets_local.h` defines global variables.
   - Do not include the core `WebServer.h` in the same sketch.
   - The server runs on its own task, so slow code in `loop()` does not stop the website loading.
4. Task 4 (WebSocket): see the next section.

## Task 4 · WebSocket (dashboard ↔ console)

### How the page picks its mode

| Page opened as | Mode |
|---|---|
| `http://<console-ip>/` or `http://escapebox.local/` | Real console, WebSocket `ws://<same host>/ws` |
| `index.html` double-clicked, or a localhost dev server | Simulation (no ESP32 needed) |
| any address + `?sim` | Simulation, forced |
| local copy + `?console=192.168.1.50` | Real console at that IP, without reflashing the website |

On the real link the page reconnects every 3 s, drops an attempt that hangs for 5 s, and shows
"Disconnected" when nothing arrives for 6 s (the console sends `state` at least every 2 s).

### Test on a board (Alice, before Nour's console code exists)

1. `python3 tools/build_website.py`, then open `ESP32/WebSocketTest/WebSocketTest.ino`, compile and upload.
2. Open the address printed in the Serial Monitor. The console row shows **Connected** and the page shows
   *Waiting for a player*.
3. In the Serial Monitor type `c` (Dana's card): the player appears on the page without a refresh.
4. **Start** on the page → Serial prints `[WS] command START` and `[GAME] START accepted -> RUNNING`; the timer runs.
5. Type `s`, `d`, `w`, `a` to move; `w` at the top row counts a wall hit. **Pause** → **Resume** → type `b`.
6. Walk to the reactor (`s d d w d d s a s d s s`) → end dialog; Reset keeps the result; `n` turns
   "internet" off to see *Waiting for internet*.
7. Unplug or reset the board: the page shows Disconnected and reconnects by itself when it is back.

Task 4 passes when every command reaches the console and the page follows the state without a refresh.

### Integrating into the console firmware (Nour)

```cpp
#include "wifi_manager.h"
#include "web_server.h"
#include "ws_link.h"

ConsoleState game;            // the game keeps ALL protocol fields here

void setup() {
  // ... display, RFID, ESP-NOW ...
  connectToWiFi();
  startWebServer();
  startWebSocket();           // after startWebServer()
}

void handleCommand(const WsCommand &c) {
  if (c.cmd == WsCmd::PAUSE) {
    if (game.state != GameState::RUNNING) { wsSendAck(c, WS_INVALID_STATE); return; }
    game.state = GameState::PAUSED;
  }
  // ... START (WS_NO_PLAYER), RESUME → WAIT_READY, RESET ...
  wsSendAck(c);               // ack first,
  wsSendState(game);          // then state (protocol §2)
}

void loop() {
  webServerLoop();
  WsCommand c;
  while (wsNextCommand(c, game)) handleCommand(c);
  // ... game: on a change call wsSendEvent("WALL_HIT") (if any), then wsSendState(game) ...
  webSocketLoop(game);        // periodic state: 500 ms RUNNING, 2 s otherwise
}
```

Rules:
- Commands arrive on the AsyncTCP task; `ws_link.h` queues them. Change the game **only** in `loop()`.
- New browsers get a `state` at once, and BAD_JSON / UNKNOWN_COMMAND are answered by the module.
- The ack goes to the browser that sent the command; `state` and `event` go to all browsers.
- `WebSocketTest.ino` is a full reference for the state machine (§4), RESET keeping the last result, and the upload queue.
- The maze in the firmware must match `CONFIG.MAZE` in `Website/script.js` (gap G1). The test sketch uses the same drawing.

## Task 5 · Firebase (results in the cloud)

`firebase_link.h` takes the sign-in of `Unit Tests/firebase_test.ino` (FirebaseClient, email/password test user,
Google root certificates, NTP clock) and makes it fit the console:

- **Credentials** come from `secrets_local.h`, never from the code.
- **Nothing blocks `loop()`.** WiFi, clock, sign-in and each request move forward inside `firebaseLoop()`.
  Requests are async and one at a time; the callback gets `ok = true` only when Firebase confirmed it:
  an error fails the request, a payload from Firebase confirms it (SET returns the data, DELETE returns `null`),
  and FirebaseClient's debug/event messages are ignored. Each request has its own uid (`fb_req_1`, `fb_req_2`, …),
  so a late answer to a request that already timed out (20 s) can never finish a newer one.
- **One place for results** (protocol §8): `firebaseSessionPath("S-000124")` → `/sessions/S-000124`.
  An id that is not `S-` + 6 digits gives `""`, and nothing is written. Writing the same id again replaces the record.
- `firebaseConnected()` is the protocol's `firebaseConnected` field: WiFi up, signed in, last request succeeded.
- `firebaseEpochMs()` gives the NTP time for `endedAt` (0 when the clock is not set).

### Test on a board

1. `python3 tools/build_website.py`, then compile and upload `ESP32/FirebaseTest/FirebaseTest.ino`
   (needs FirebaseClient 2.x and ArduinoJson 7.x).
2. The Serial Monitor shows: clock synchronized → signed in → `SET /sessions/S-000000` → WRITE OK → READ OK →
   CHECK OK → REMOVE OK → **TEST PASS**. `S-000000` is reserved for tests; real games start at `S-000001`.
   - The read-back is parsed with ArduinoJson and every field must match exactly: `sessionId`, `test = true`,
     `value = 123` (an integer, so `1234` or `"123"` fail) and `writtenAt` (absent when the clock was not set,
     because Firebase does not store `null`).
   - TEST PASS is printed only when the check **and** the delete both succeeded. If the delete fails, the test
     fails and says to remove `/sessions/S-000000` by hand in the Firebase console.
3. Turn the hotspot off and on: `firebaseConnected` goes false, then true again, without a reset. Send `r` to rerun.

If the write says *Permission denied*, the database rules only allow the unit-test path. The rules must let the
signed-in user write `/sessions`, and the website must be able to read it (Task 6/7).

### Using it in the console (Nour, Task 6)

```cpp
#include "firebase_link.h"
// setup():  startFirebase();      after connectToWiFi()
// loop():   firebaseLoop();
//           game.firebaseConnected = firebaseConnected();   // send a state when it changes
// at ENDED: firebaseSetJson(firebaseSessionPath(game.sessionId), recordJson, onSaved);
```

## Task 6 · Saving the game result (instead of the test value)

`game_results.h` saves one record per finished game at `/sessions/<sessionId>`, in the protocol §8 format:

```json
{ "sessionId": "S-000124", "playerId": "04A1B2C3", "playerName": "Dana",
  "puzzle": "maze", "mode": "movement", "level": 1, "mazeSize": 5,
  "result": "SUCCESS", "durationSec": 142, "moves": 21, "wallHits": 4, "pauses": 1,
  "endedAt": 1765645200000 }
```

- **Player** = `playerId` + `playerName`, **duration** = `durationSec` (active play only), **steps** = `moves`,
  **success** = `result` (`SUCCESS` or `TIMEOUT`).
- A record counts as saved only when Firebase **confirmed the write** and the **read-back matched every field**.
  Then `onSaved(sessionId)` runs: the game sets `resultSaved = true` and sends `RESULT_SAVED`.
- Upload queue in RAM, 5 records, oldest first. Offline, refused, timed out or different read-back → the record
  stays and is retried every 5 s. The same `sessionId` again replaces the queued copy; writing the same path again
  replaces the record in Firebase, so there are never copies.
- `RESET` and a new `START` do not touch the queue (protocol §8). A full queue refuses the new record and says so.
- `endedAt` is `null` when the clock was never set. Firebase does not store `null`, so the key is then absent.

### Test on a board

`ESP32/GameResultTest/GameResultTest.ino` simulates the end of a game from the Serial Monitor:
`g` SUCCESS, `t` TIMEOUT, `b` three games at once, `d` the same game twice, `i` status, `x` delete this boot's
test records. Test IDs start at `S-900001` (NVS counter), far from real games.

Pass: for each game `[RESULTS] S-9xxxxx SAVED: write confirmed and read-back matched`, then `[TEST] RESULT_SAVED`,
and the same values under `/sessions` in the Firebase console. With the hotspot off, `g` keeps the result queued;
it is saved by itself once the network is back.

### In the console firmware (Nour)

```cpp
#include "firebase_link.h"
#include "game_results.h"

void onResultSaved(const char *id) {
  if (!strcmp(id, game.sessionId)) game.resultSaved = SaveStatus::SAVED;
  wsSendEvent("RESULT_SAVED", "sessionId", id);
  wsSendState(game);
}
// setup(): startFirebase(); resultsOnSaved(onResultSaved);
// loop():  firebaseLoop(); resultsLoop();
// at ENDED:
GameRecord r;
strlcpy(r.sessionId, game.sessionId, sizeof(r.sessionId));
strlcpy(r.playerId, game.playerId, sizeof(r.playerId));
strlcpy(r.playerName, game.playerName, sizeof(r.playerName));
r.success = (game.result == GameResult::SUCCESS);
r.durationSec = activeSeconds;   r.moves = game.moves;
r.wallHits = game.wallHits;      r.pauses = pauses;
r.endedAt = firebaseEpochMs();
resultsEnqueue(r);
game.resultSaved = SaveStatus::PENDING;
```

### Database rules

`Documentation/firebase_rules.json`: only the console's test user may read and write `/sessions/<id>`; the id must
be `S-` + 6 digits and a record must have the §8 fields with `result` SUCCESS or TIMEOUT (`S-000000` stays free for
the Task 5 test). The website's read access is added in Task 7.

## Task 7 · Page and cloud together on the console

`ESP32/ConsoleTest/ConsoleTest.ino` is the Task 4 console stand-in with **real** Firebase: the dashboard over
WebSocket and the results saved with `game_results.h`, on one board. `firebaseConnected`, `resultSaved` and
`RESULT_SAVED` now come from Firebase, not from a pretend upload. Test session IDs start at `S-800001`.

The board and the browser must be on the same network (for example `TP-Link_Extender`, the 2.4 GHz network of
the extender whose 5 GHz network the Mac uses).

### Test run (2026-12-17, passed)

1. Open `http://<console-ip>/` in Chrome → console row **Connected**.
2. Serial `c` → the page shows Dana without a refresh; Start becomes enabled.
3. **Start** on the page → RUNNING, timer counts down.
4. Serial `w` (wall), `s d d w` → page: robot (2,0), 4 moves, 1 wall hit, live.
5. **Pause**, then **Resume** on the page → WAIT_READY; serial `b` → RUNNING again.
6. Serial `d d s a s d s s` → robot reaches (4,4) → end dialog, ENDED, SUCCESS.
7. Board: `S-800001 SAVED: write confirmed and read-back matched`; page: **Saved to Firebase**.
8. Firebase `/sessions/S-800001` = page: Dana, SUCCESS, 48 s (300 − 252), 12 moves, 1 wall hit, 1 pause.
9. **Reset** → player cleared, the result stays shown as saved.

Note: Claude's built-in browser blocks the dashboard's WebSocket to a local address; use a normal browser.

## Task 8 · Merged console firmware (website + cloud in Nour's code)

`ESP32/EscapeBoxConsole/EscapeBoxConsole.ino` is the console firmware: Nour's display and card reader
(`Unit Tests/tft_nfc_integration_test.ino`, `ESP32/console_pins.h`) + the website, WebSocket, Firebase and
results modules + the tested game logic of `ConsoleTest`. Compiled and run on 2026-12-17: it boots without the
display and reader too (reports `NFC missing`, keeps the website and cloud running). Full game test on 2026-12-18
(Task 7 steps, from Chrome): S-000001 saved, page = Firebase (Dana, SUCCESS, 30 s, 12 moves, 1 wall hit, 1 pause).
Once, right after an upload, the board stopped answering just after the Firebase sign-in; a reset fixed it and it
did not happen again. If it happens on the console, press EN and keep the Serial log.

Changes to Nour's code while merging:
- PN532 read without blocking, only in IDLE: the search command is started once and the reader's "ready" status is
  checked every 50 ms. Do not call `readPassiveTargetID()` in `loop()`: with no card on the reader the Seeed library
  blocks for about 7 s, and the website shows "Disconnected" after 6 s of silence.
- UID as uppercase hex without spaces (`04A1B2C3`), as the protocol and the card list need.
- Missing reader = warning on Serial and screen, not an endless stop.
- PN532 library by Seeed Studio (<https://github.com/Seeed-Studio/PN532>), the one that reads cards on Nour's board.
- Display: the maze from `MAZE_ART` (same as the website), player, timer, steps / wall hits and result. A move redraws
  two cells, not the whole screen.

**2026-12-20:** pins now come only from `console_pins.h` (PN532 on SDA 25 / SCL 26), and Nour's card (`8B4D5E4F`) is
registered. Compiled with ESP32 core 3.3.12 and run in a PC simulation against the real website; not yet run on the board.

**Open points (TODO in the code):**
1. More real card UIDs in `CARDS` (an unknown card prints its UID on Serial and on the screen).
2. LEDs and sound (Nour); Jawad's ESP-NOW receiver calls `tilt()` / `pressButton()`. Until then the robot moves with
   the Serial keys, and the website shows the hand module as "Linked" because `handConnected` is fixed to `true`.
3. **Flash is 96 % full** (1,266,041 of 1,310,720 bytes). Set
   **Tools → Partition Scheme → "Huge APP (3MB No OTA/1MB SPIFFS)"** (no SPIFFS/OTA is used).

Libraries: ESP Async WebServer, Async TCP, ArduinoJson 7, FirebaseClient 2, Adafruit ILI9341, Adafruit GFX,
PN532 by Seeed Studio. Credentials stay in `ESP32/secrets_local.h` (git-ignored, copied by `tools/build_website.py`).
