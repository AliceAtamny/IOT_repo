# ESP32 web server + WebSocket (Tasks 3–4) · setup and integration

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

## One-time setup (Arduino IDE)

1. Boards Manager: **esp32 by Espressif Systems** (3.x). Board: **ESP32 Dev Module**.
2. Library Manager: install **ESP Async WebServer** by ESP32Async, **Async TCP** by ESP32Async and **ArduinoJson** by Benoit Blanchon (7.x).
   Remove any old copy of `ESPAsyncWebServer` or `AsyncTCP` by me-no-dev from `~/Documents/Arduino/libraries`.
3. `ESP32/secrets_local.h` must exist with `WIFI_SSID` and `WIFI_PASSWORD` (never commit it).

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
