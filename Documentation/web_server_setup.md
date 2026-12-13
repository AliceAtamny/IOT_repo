# ESP32 web server (Task 3) · setup and integration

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

## One-time setup (Arduino IDE)

1. Boards Manager: **esp32 by Espressif Systems** (3.x). Board: **ESP32 Dev Module**.
2. Library Manager: install **ESP Async WebServer** by ESP32Async and **Async TCP** by ESP32Async.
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
4. Task 4 (WebSocket) will attach to the same server:
   `static AsyncWebSocket ws("/ws"); getWebServer().addHandler(&ws);`.
   Messages arrive on the server task, so they must be handed to the game loop through a queue or flag. They must not change game state directly.
