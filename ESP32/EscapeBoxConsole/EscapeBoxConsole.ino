/* =====================================================================
 * EscapeBoxConsole.ino · Group 6 · the console firmware (POC)
 * Task 8 (Alice): the website and cloud code merged into Nour's console code.
 *
 *   From Nour  (Unit Tests/tft_nfc_integration_test.ino, Display/, console_pins.h):
 *     ILI9341 2.8" display (maze, player, result) + PN532 card reader (I2C)
 *   From Alice (Tasks 3–7):
 *     web_server.h  gateway-only listener
 *     ws_link.h     ws://<console-ip>/ws  (protocol v1.1 commands, state, events)
 *     firebase_link.h + game_results.h  results at /sessions/<sessionId>
 *   Game logic (state machine, timer, fixed 5×5 maze, session IDs in NVS):
 *     the tested ConsoleTest version, unchanged. The display draws the same MAZE_ART.
 *
 *   Managed deployment and touchscreen pairing: Documentation/admin.md
 *
 * NOT YET IN THIS VERSION (other tasks, marked TODO below):
 *   - LEDs + speaker (Nour)
 *   - ESP-NOW receiver of the hand module (Jawad)
 *   Until then, tilt and the hand-module button come from the Serial Monitor:
 *     w a s d = tilt, b = button, h = hand link on/off, N = NFC retry, i = status
 *
 * Credentials: only in secrets_local.h (git-ignored). Never put them here.
 * BEFORE COMPILING (from the repo root):  python3 tools/build_website.py
 * Libraries: ESP Async WebServer + Async TCP (ESP32Async), ArduinoJson 7.x,
 *   FirebaseClient 2.x (Mobizt), Adafruit ILI9341 + Adafruit GFX,
 *   PN532 by Seeed Studio (github.com/Seeed-Studio/PN532): the library that reads
 *   cards on Nour's board. No IRQ/RESET wires needed.
 * Tools → Partition Scheme → "Huge APP (3MB No OTA/1MB SPIFFS)" is REQUIRED: the
 *   program (1.35 MB) does not fit the default scheme.
 * ===================================================================== */
/* ---------- DEVELOPER PERFORMANCE MEASUREMENTS (mentor feedback) ----------
 * 1 = measure real response times and print them to the Serial Monitor only
 *     (keys: p = report, x = reset). Nothing changes on the display, the
 *     website or the WebSocket protocol. See Documentation/performance_measurement.md
 * 0 = normal build: all measurement code compiles away.                      */
#define DEBUG_MODE 0

#define WS_LINK_LOG 1

#include <SPI.h>
#include <Wire.h>
#include <Preferences.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ILI9341.h>
#define NFC_INTERFACE_I2C
#include <PN532_I2C.h>
#include <PN532.h>

#include "console_pins.h"
#include "wifi_manager.h"
#include "web_server.h"
#define MANAGED_BOX 1
#include "ws_link.h"
#include "card_registration.h"
#include "firebase_link.h"
#include "game_results.h"
#include "perf_metrics.h"
#include "espnow_perf.h"
#include "admin_auth.h"
#include "touch_xpt2046.h"
#include "wifi_settings_ui.h"


#ifndef TFT_ROTATION
#define TFT_ROTATION 0                      // portrait. Use 2 if the picture is upside down.
#endif
const uint32_t RFID_I2C_HZ = 100000;        // pins: console_pins.h (NFC_SDA, NFC_SCL)
const uint8_t RFID_I2C_ADDR = 0x24;

CardRegistration registration;
uint8_t difficulty = 1;
char pendingCard[24] = {};
uint32_t scanAt = 0;

/* The fixed maze. MUST be identical to CONFIG.MAZE in Website/script.js. */
static const char *const MAZE_ART[] = {
  "+---+---+---+---+---+",
  "|       |           |",
  "+   +---+   +---+   +",
  "|           |       |",
  "+   +---+---+   +---+",
  "|   |       |       |",
  "+   +   +   +---+   +",
  "|   |   |   |   |   |",
  "+   +   +   +   +   +",
  "|       |       |   |",
  "+---+---+---+---+---+",
};
const uint8_t N = 5;
const uint16_t TIME_LIMIT = 300;
const uint32_t TILT_HOLD_MS = 350;
const uint32_t RFID_POLL_MS = 50;           // ask the reader "card found?" every 50 ms, only in IDLE
const uint32_t RFID_REARM_MS = 2000;        // start the search again if nothing was found for 2 s

Adafruit_ILI9341 tft(TFT_CS, TFT_DC, TFT_RST);
PN532_I2C pn532_i2c(Wire);
PN532 nfc(pn532_i2c);
bool nfcOk = false;
TouchXpt2046 touch;                         // XPT2046 on the display PCB (T_CS = TOUCH_CS)
WifiSettingsUi wifiUi;                      // Wi-Fi settings screens (administrators)

ConsoleState game;
Preferences prefs;
uint32_t lastTick = 0, tiltSince = 0;
uint32_t lastRfidPoll = 0, rfidArmedAt = 0;
bool rfidArmed = false;                     // the PN532 is searching for a card
uint8_t rfidFails = 0;                      // commands in a row the reader did not accept
uint16_t pauses = 0;
uint32_t lastEndedSession = 0;
GameResult lastEndedResult = GameResult::NONE;
char lastUnknownCard[24] = "";
bool screenDirty = true;                    // redraw the whole screen
uint32_t shownKey = 0;                      // what the full screen shows; redraw only when it changes
uint32_t shownLinks = 0;                    // what the bottom line shows
uint16_t shownTimeLeft = 0xFFFF;            // during a game only the parts that changed are redrawn:
uint16_t shownMoves = 0, shownHits = 0;     //   timer, counters, and the two cells of a move
uint8_t shownX = 0, shownY = 0;

#if DEBUG_MODE
/* Measurement helpers (DEBUG_MODE only). All times: this console's clock, µs. */
uint32_t perfStateSends = 0;                // counts sendState(): tells whether an input produced a `state`
int64_t perfCardUidUs = 0;                  // when the PN532 returned the UID being handled now
bool perfFirebaseWasUp = false;             // fb.reconnect_outage counts only after a first connection
volatile int64_t perfWifiBeginUs = 0;       // WiFi.begin() at boot
volatile int64_t perfWifiDownUs = 0;        // WiFi lost
volatile bool perfWifiUp = false;

/* WiFi events arrive on the event task: only timestamps here, printing happens in loop(). */
void perfOnWiFiEvent(WiFiEvent_t event, WiFiEventInfo_t) {
  if (event == ARDUINO_EVENT_WIFI_STA_GOT_IP) {
    if (perfWifiBeginUs) { perfRecordSince(PERF_WIFI_FIRST_CONNECT, perfWifiBeginUs); perfWifiBeginUs = 0; }
    else if (perfWifiDownUs) { perfRecordSince(PERF_WIFI_RECONNECT, perfWifiDownUs); perfWifiDownUs = 0; }
    perfWifiUp = true;
  } else if (event == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) {
    if (perfWifiUp) { perfWifiDownUs = perfNowUs(); perfWifiUp = false; }
  }
}
#endif

/* ---------- maze ---------- */
bool wallAt(uint8_t x, uint8_t y, Tilt dir) {
  switch (dir) {
    case Tilt::UP:    return MAZE_ART[2 * y][4 * x + 2] == '-';
    case Tilt::DOWN:  return MAZE_ART[2 * y + 2][4 * x + 2] == '-';
    case Tilt::LEFT:  return MAZE_ART[2 * y + 1][4 * x] == '|';
    case Tilt::RIGHT: return MAZE_ART[2 * y + 1][4 * x + 4] == '|';
    default: return true;
  }
}

/* ---------- TFT (portrait 240 x 320; same game and maze as the website) ---------- */
#define C_BG       tft.color565(53,24,46)
#define C_HEADER   tft.color565(167,46,104)
#define C_PANEL    tft.color565(121,56,99)
#define C_SOFT     tft.color565(251,207,232)
#define C_PATH     tft.color565(252,231,243)
#define C_ACCENT   tft.color565(233,30,121)
#define C_GOAL     tft.color565(167,243,208)
#define C_WALL     tft.color565(110,48,88)
const int TFT_W = 240, MAZE_CELL = 40, MAZE_X = 20, MAZE_Y = 80;

void centered(const char *text, int y, uint8_t size, uint16_t color) {
  int16_t bx, by;
  uint16_t bw, bh;
  do {
    tft.setTextSize(size);
    tft.getTextBounds(text, 0, y, &bx, &by, &bw, &bh);
    if (bw <= tft.width() - 8 || size == 1) break;
    --size;
  } while (true);
  tft.setTextColor(color);
  tft.setCursor(bw < tft.width() ? (tft.width() - bw) / 2 : 2, y);
  tft.print(text);
}

void drawTimer() {
  char timeText[8];
  snprintf(timeText, sizeof(timeText), "%02u:%02u", game.timeLeft / 60, game.timeLeft % 60);
  tft.fillRect(9, 57, 98, 17, C_PANEL);
  tft.setTextColor(game.timeLeft <= 30 ? ILI9341_RED : ILI9341_WHITE);
  tft.setTextSize(2);
  tft.setCursor(13, 57); tft.print(timeText);
  shownTimeLeft = game.timeLeft;
}

void drawStats() {
  tft.fillRect(124, 57, 108, 17, C_PANEL);
  tft.setTextColor(ILI9341_WHITE);
  tft.setTextSize(2);
  tft.setCursor(126, 57);
  tft.printf("%u / %u", (unsigned)game.moves, (unsigned)game.wallHits);
  shownMoves = game.moves;
  shownHits = game.wallHits;
}

/* One maze cell: floor, reactor, robot and the cell's walls, from the SAME
 * MAZE_ART that wallAt() uses. Everything stays inside the cell, so a move
 * redraws two cells and not the whole screen. */
void drawCell(uint8_t x, uint8_t y) {
  const int px = MAZE_X + x * MAZE_CELL, py = MAZE_Y + y * MAZE_CELL;
  tft.fillRect(px, py, MAZE_CELL, MAZE_CELL, C_PATH);
  if (x == game.goalX && y == game.goalY) {
    tft.fillRoundRect(px + 7, py + 7, MAZE_CELL - 14, MAZE_CELL - 14, 4, C_GOAL);
    tft.drawLine(px + 13, py + 30, px + 13, py + 10, C_WALL);
    tft.fillTriangle(px + 13, py + 10, px + 31, py + 17, px + 13, py + 23, C_WALL);
  }
  if (x == game.robotX && y == game.robotY) {
    const int cx = px + MAZE_CELL / 2, cy = py + MAZE_CELL / 2;
    tft.fillCircle(cx, cy, 13, C_ACCENT);
    tft.fillRoundRect(cx - 9, cy - 7, 18, 14, 3, ILI9341_WHITE);
    tft.fillCircle(cx - 4, cy - 1, 2, C_BG);
    tft.fillCircle(cx + 4, cy - 1, 2, C_BG);
    tft.drawLine(cx, cy - 12, cx, cy - 16, C_ACCENT);
  }
  tft.fillRect(px, py, 3, 3, C_WALL);                  // corner post
  if (wallAt(x, y, Tilt::UP)) tft.fillRect(px, py, MAZE_CELL, 3, C_WALL);
  if (wallAt(x, y, Tilt::LEFT)) tft.fillRect(px, py, 3, MAZE_CELL, C_WALL);
  if (x == N - 1) tft.fillRect(px + MAZE_CELL - 3, py, 3, MAZE_CELL, C_WALL);   // outer walls
  if (y == N - 1) tft.fillRect(px, py + MAZE_CELL - 3, MAZE_CELL, 3, C_WALL);
}

void drawMaze() {
  for (uint8_t y = 0; y < N; y++) for (uint8_t x = 0; x < N; x++) drawCell(x, y);
  shownX = game.robotX;
  shownY = game.robotY;
}

/* Bottom line: address and cloud (helps the facilitator during setup). */
uint32_t linksKey() {
  return isWiFiConnected() ? (uint32_t)WiFi.localIP() ^ (firebaseConnected() ? 1u : 0u) : 0;
}
void drawLinks() {
  shownLinks = linksKey();
  char text[52];
  if (isWiFiConnected()) {
    snprintf(text, sizeof(text), "IP %s  Cloud %s", WiFi.localIP().toString().c_str(), firebaseConnected() ? "OK" : "offline");
  } else {
    snprintf(text, sizeof(text), "WiFi not connected");
  }
  tft.fillRect(0, 308, TFT_W, 12, C_BG);
  centered(text, 310, 1, C_SOFT);
}

void drawScreen() {
  screenDirty = false;
  shownKey = screenKey();
  tft.fillScreen(C_BG);
  tft.fillRect(0, 0, tft.width(), 38, C_HEADER);
  centered("ESCAPE BOX", 9, 3, ILI9341_WHITE);

  if (registration.active()) {
    centered(registration.captured ? "Card scanned" : "Please scan your card", 125,
             registration.captured ? 2 : 1, C_SOFT);
    centered(registration.captured ? "Remove card" : "Add Player", 165, 2, ILI9341_WHITE);
    drawLinks();
    return;
  }
  if (game.state == GameState::IDLE) {
    if (game.playerId[0]) {
      tft.drawCircle(120, 94, 26, C_GOAL);
      tft.drawLine(106,94,117,105,C_GOAL);
      tft.drawLine(117,105,135,82,C_GOAL);
      centered("Welcome", 145, 3, ILI9341_WHITE);
      centered(game.playerName, 179, 4, C_SOFT);
      centered("Press Start", 236, 2, ILI9341_WHITE);
      centered("on the website", 258, 2, ILI9341_WHITE);
    } else {
      centered(nfcOk ? "Scan your card" : "NFC ERROR", 112, 3, C_SOFT);
      if (lastUnknownCard[0]) {
        centered("Unknown card", 160, 2, ILI9341_YELLOW);
        centered(lastUnknownCard, 190, 2, ILI9341_WHITE);
      } else {
        centered(nfcOk ? "Waiting for player" : "Check reader / send N", 165, 2, ILI9341_WHITE);
      }
    }
  } else if (game.state == GameState::ENDED) {
    centered(game.result == GameResult::SUCCESS ? "SUCCESS!" : "TIME UP", 85, 3,
             game.result == GameResult::SUCCESS ? C_GOAL : ILI9341_YELLOW);
    centered(game.playerName, 123, 2, C_SOFT);
    char stats[48];
    snprintf(stats,sizeof(stats),"Time: %u sec", (unsigned)(game.timeLimit-game.timeLeft));
    centered(stats, 168, 2, ILI9341_WHITE);
    snprintf(stats,sizeof(stats),"Steps: %u", (unsigned)game.moves);
    centered(stats, 199, 2, ILI9341_WHITE);
    snprintf(stats,sizeof(stats),"Wall hits: %u", (unsigned)game.wallHits);
    centered(stats, 230, 2, ILI9341_WHITE);
    snprintf(stats, sizeof(stats), "%s %s", game.sessionId,
             game.resultSaved == SaveStatus::SAVED ? "saved to the cloud" : "waiting for upload");
    centered(stats, 264, 1, C_SOFT);
  } else {
    tft.fillRoundRect(5, 42, 110, 34, 5, C_PANEL);
    tft.fillRoundRect(120,42,115,34,5,C_PANEL);
    tft.setTextSize(1); tft.setTextColor(C_SOFT);
    tft.setCursor(13,46); tft.print("TIME LEFT");
    tft.setCursor(126,46); tft.print("STEPS / HITS");
    drawStats();
    drawTimer();
    drawMaze();
    if (game.state == GameState::WAIT_READY) {         // protocol §2 RESUME text
      centered("Press the button", 283, 2, ILI9341_YELLOW);
      centered("on the hand module when ready", 300, 1, ILI9341_YELLOW);
    } else if (game.state == GameState::PAUSED) {
      centered("PAUSED", 285, 2, ILI9341_YELLOW);
    } else {
      centered("Guide the robot", 285, 2, C_SOFT);
    }
  }
  drawLinks();
}

/* Call every loop(): a full redraw (~0.3 s) only for a new screen, otherwise
 * just what changed, so the website and the game keep running smoothly. */
void displayLoop() {
  if (screenDirty || screenKey() != shownKey) { drawScreen(); return; }
  if (linksKey() != shownLinks) drawLinks();
  if (game.state == GameState::IDLE || game.state == GameState::ENDED) return;
  if (game.robotX != shownX || game.robotY != shownY) {
    const uint8_t oldX = shownX, oldY = shownY;
    shownX = game.robotX;
    shownY = game.robotY;
    drawCell(oldX, oldY);
    drawCell(shownX, shownY);
  }
  if (game.moves != shownMoves || game.wallHits != shownHits) drawStats();
  if (game.timeLeft != shownTimeLeft) drawTimer();
}

/* ---------- helpers ---------- */
void sendState() {
#if DEBUG_MODE
  perfStateSends++;
#endif
  wsSendState(game);
}

/* What the full screen shows, except the parts displayLoop() updates alone. */
uint32_t screenKey() {
  uint32_t k = (uint32_t)game.state | ((uint32_t)nfcOk << 3);
  if (game.state == GameState::ENDED) k |= ((uint32_t)game.result << 4) | ((uint32_t)game.resultSaved << 6);
  for (const char *p = game.playerId; *p; p++) k = k * 31 + *p;
  for (const char *p = lastUnknownCard; *p; p++) k = k * 31 + *p;
  return k;
}
void formatSession(uint32_t n, char *out, size_t len) { snprintf(out, len, "S-%06lu", (unsigned long)(n % 1000000)); }
void resetLiveFields() {
  game.timeLeft = game.timeLimit;
  game.robotX = 0; game.robotY = 0;
  game.moves = 0; game.wallHits = 0;
  game.tilt = Tilt::NONE;
}

/* ---------- commands from the website (protocol §2) ---------- */
void handleCommand(const WsCommand &c) {
  switch (c.cmd) {
    case WsCmd::START: {
      if (game.state != GameState::IDLE) { wsSendAck(c, WS_INVALID_STATE); return; }
      if (!game.playerId[0]) { wsSendAck(c, WS_NO_PLAYER); return; }
      const uint32_t n = c.number;
      if (!n || n >= 900000 || resultsPendingCount() >= RESULTS_QUEUE_SIZE) { wsSendAck(c, WS_INVALID_STATE); return; }
      prefs.putUInt("session", n);                     // saved BEFORE the game begins (§8)
      formatSession(n, game.sessionId, sizeof(game.sessionId));
      resetLiveFields();
      game.result = GameResult::NONE;
      game.resultSaved = SaveStatus::NONE;
      game.state = GameState::RUNNING;
      pauses = 0;
      lastTick = millis();
      break;
    }
    case WsCmd::PAUSE:
      if (game.state != GameState::RUNNING) { wsSendAck(c, WS_INVALID_STATE); return; }
      game.state = GameState::PAUSED;
      game.tilt = Tilt::NONE;
      pauses++;
      break;
    case WsCmd::RESUME:
      if (game.state != GameState::PAUSED) { wsSendAck(c, WS_INVALID_STATE); return; }
      game.state = GameState::WAIT_READY;              // play continues only after CONFIRM
      break;
    case WsCmd::RESET:
      game.state = GameState::IDLE;
      game.playerId[0] = 0; game.playerName[0] = 0;
      pendingCard[0] = lastUnknownCard[0] = 0;
      resetLiveFields();
      if (lastEndedSession) {                          // keep showing the last finished game (§3)
        formatSession(lastEndedSession, game.sessionId, sizeof(game.sessionId));
        game.result = lastEndedResult;
        game.resultSaved = resultsIsPending(game.sessionId) ? SaveStatus::PENDING : SaveStatus::SAVED;
      } else {
        game.sessionId[0] = 0; game.result = GameResult::NONE; game.resultSaved = SaveStatus::NONE;
      }
      break;
  }
  Serial.printf("[GAME] %s accepted -> %s\n", wsCmdName(c.cmd), gameStateName(game.state));
  wsSendAck(c);          // ack first, then state (§2)
  sendState();
  PERF_RECORD_SINCE(PERF_WS_CMD_RX_TO_STATE, c.rxUs);   // `state` queued to AsyncWebSocket
}

/* ---------- game events ---------- */
void endGame(GameResult r) {
  game.state = GameState::ENDED;
  game.result = r;
  game.tilt = Tilt::NONE;
  game.resultSaved = SaveStatus::PENDING;
  wsSendEvent(r == GameResult::SUCCESS ? "GOAL_REACHED" : "TIME_UP");
  lastEndedSession = strtoul(game.sessionId + 2, nullptr, 10);
  lastEndedResult = r;

  GameRecord rec;                                      // protocol §8
  strlcpy(rec.sessionId, game.sessionId, sizeof(rec.sessionId));
  strlcpy(rec.playerId, game.playerId, sizeof(rec.playerId));
  strlcpy(rec.playerName, game.playerName, sizeof(rec.playerName));
  rec.success = (r == GameResult::SUCCESS);
  rec.durationSec = game.timeLimit - game.timeLeft;    // active play only (timer frozen while paused)
  rec.moves = game.moves;
  rec.wallHits = game.wallHits;
  rec.pauses = pauses;
  rec.mazeSize = game.mazeSize;
  rec.level = difficulty;
  rec.endedAt = firebaseEpochMs();
  if (!resultsEnqueue(rec)) Serial.println("[GAME] WARNING: result not queued (see above)");
  Serial.printf("[GAME] %s ended: %s\n", game.sessionId, rec.success ? "SUCCESS" : "TIMEOUT");
  // TODO (Nour): success LEDs + sound here.
  sendState();
}

/* TODO (Jawad/Nour): call tilt() and pressButton() from the ESP-NOW receiver. */
void tilt(Tilt dir) {
  if (!game.handConnected) return;
  game.tilt = dir;
  tiltSince = millis();
  if (game.state != GameState::RUNNING) return;
  if (wallAt(game.robotX, game.robotY, dir)) {
    game.wallHits++;
    wsSendEvent("WALL_HIT");
    sendState();
    return;
  }
  if (dir == Tilt::UP) game.robotY--;
  if (dir == Tilt::DOWN) game.robotY++;
  if (dir == Tilt::LEFT) game.robotX--;
  if (dir == Tilt::RIGHT) game.robotX++;
  game.moves++;
  if (game.robotX == game.goalX && game.robotY == game.goalY) endGame(GameResult::SUCCESS);
  else sendState();
}

void pressButton() {
  if (!game.handConnected || game.state != GameState::WAIT_READY) return;
  game.state = GameState::RUNNING;
  lastTick = millis();
  wsSendEvent("PLAYER_READY");
  sendState();
}

// Registration events travel only over the encrypted gateway connection.
void registrationEvent(const char *event, const char *request, const char *uid) {
  JsonDocument d;
  d["type"] = "event"; d["event"] = event; d["request"] = request;
  if (uid) d["uid"] = uid;
  ws_link_detail::sendDoc(d);
}

void endRegistration() {
  registration.clear();
  screenDirty = true;
}

// Store only gameplay fields. NVS keys are limited to 15 characters.
// Check the full ID before replacing or removing a cached profile.
void cachePlayer(JsonDocument &d) {
  const char *id = d["key"] | "";
  const char *revision = d["revision"] | "";
  if (strlen(id) != 20 || strlen(revision) != 20) return;
  char key[16]; strlcpy(key, id, sizeof(key));
  Preferences local;
  bool ok = local.begin("players", false);
  if (ok) {
    String old = local.getString(key, "");
    JsonDocument previous;
    if (old.length() && (deserializeJson(previous,old) || strcmp(previous["id"] | "",id))) ok = false;
    if (ok && d["profile"].isNull()) ok = !local.isKey(key) || local.remove(key);
    else if (ok) {
      String value;
      serializeJson(d["profile"], value);
      ok = !strcmp(d["profile"]["id"] | "",id) && value.length() < 320 &&
           (old == value || local.putString(key,value) == value.length()) &&
           local.getString(key,"") == value;
    }
    local.end();
  }
  JsonDocument reply;
  reply["type"]="event"; reply["event"]="PLAYER_CACHE"; reply["ok"]=ok;
  reply["key"]=id; reply["revision"]=revision;
  ws_link_detail::sendDoc(reply);
}

void scanCard(const char *uid) {
  if (registration.suppress(uid, millis())) return;
  if (registration.active()) {
    registrationEvent("CARD_SCANNED", registration.request, uid);
    screenDirty = true;
    return;
  }
  if (game.state != GameState::IDLE || wifiUi.active() || !wsClientCount() || !firebaseConnected()) return;
  if (!strcmp(uid, pendingCard) && millis()-scanAt < (game.playerId[0] ? 15000u : 8000u)) return;
  scanAt = millis();
  strlcpy(pendingCard, uid, sizeof(pendingCard));
  game.playerId[0] = game.playerName[0] = lastUnknownCard[0] = 0;
  JsonDocument d;
  d["type"] = "scan"; d["card"] = uid;
  ws_link_detail::sendDoc(d);
}

void manageConsole() {
  using namespace ws_link_detail;
  ManagementFrame frame;
  if (!managementQueue() || !xQueueReceive(managementQueue(), &frame, 0)) return;
  JsonDocument d;
  if (!firebaseConnected() || !wsClientCount() || deserializeJson(d, frame.data)) return;
  if (d["cmd"] == "SCAN_CARD") {
    const char *request = d["request"] | "";
    if (!nfcOk || wifiUi.active() || game.state != GameState::IDLE ||
        !registration.begin(request, millis())) {
      registrationEvent("SCAN_ERROR", request, nullptr);
      return;
    }
    game.playerId[0] = game.playerName[0] = pendingCard[0] = lastUnknownCard[0] = 0;
    rfidArmed = false;
    screenDirty = true;
    sendState();
    return;
  }
  if (d["cmd"] == "CANCEL_SCAN") {
    if (!strcmp(registration.request, d["request"] | "")) endRegistration();
    return;
  }
  if (game.state != GameState::IDLE && game.state != GameState::ENDED) return;
  if (d["op"] == "playerCache") { cachePlayer(d); return; }
  if (registration.active()) return;
  if (d["op"] == "identify" && game.state == GameState::IDLE &&
      !strcmp(pendingCard, d["card"] | "") && millis()-scanAt < 8000) {
    strlcpy(game.playerId, d["player"] | "", sizeof(game.playerId));
    strlcpy(game.playerName, d["name"] | "", sizeof(game.playerName));
    if (game.playerId[0]) {
      difficulty = constrain(d["level"].as<int>(), 1, 3);
      game.timeLimit = constrain(d["seconds"].as<int>(), 30, 3600) / difficulty;
      game.timeLeft = game.timeLimit;
      wsSendEvent("PLAYER_IDENTIFIED");
      if (d["number"].as<uint32_t>()) {
        WsCommand start{};
        start.cmd = WsCmd::START;
        start.number = d["number"].as<uint32_t>();
        handleCommand(start);
        return;
      }
    } else {
      strlcpy(lastUnknownCard, pendingCard, sizeof(lastUnknownCard));
      wsSendEvent("CARD_UNKNOWN");
    }
    sendState();
  } else if (d["op"] == "wifi") {
    wifiRequestConnect(d["ssid"] | "", d["pass"] | "");
    memset(frame.data, 0, sizeof(frame.data));
  } else wifiUi.response(d);
}

// Publish a random, RAM-only boot credential over the authenticated Firebase link.
// No HTTP or WS listener is opened until Firebase accepts this console.
void gatewayLoop() {
  static char key[33] = {};
  static bool published = false, ready = false;
  static uint32_t lastAttempt = 0;
  if (ready) return;
  if (!published) {
    if (!firebaseCanSend() || millis()-lastAttempt < 5000) return;
    lastAttempt = millis();
    if (!key[0]) for (int i=0; i<32; i+=8) snprintf(key+i, 9, "%08lx", (unsigned long)esp_random());
    esp_fill_random(gateway_channel::key, 16);
    char hex[33];
    for (int i=0; i<16; i++) snprintf(hex+2*i, 3, "%02x", gateway_channel::key[i]);
    JsonDocument d; d["key"] = (const char *)key; d["channel"] = (const char *)hex;
    String payload; serializeJson(d, payload);
    firebaseSetJson("/bridge", payload, [](bool ok, const String &) { published = ok; });
    return;
  }
  using namespace ws_link_detail;
  if (!managementQueue()) managementQueue() = xQueueCreate(3, sizeof(ManagementFrame));
  if (!managementQueue()) return;
  ws_link_detail::socket().setAuthentication("gateway", key, AsyncAuthType::AUTH_BASIC);
  ready = startWebSocket() && startWebServer();
}

/* Nour's PN532 read without waiting inside loop(). readPassiveTargetID() of the
 * Seeed library blocks for about 7 s when there is no card (its timeout starts a
 * second, slower wait), and the website shows "Disconnected" after 6 s of silence.
 * So: start the same search command, ask for the one-byte "ready" status every
 * 50 ms, and read the answer only when it is there. Cards count only in IDLE
 * (protocol §2). UID as uppercase hex without spaces (§3). */
void rfidLoop() {
  if (!nfcOk) return;
  if (game.state != GameState::IDLE) { rfidArmed = false; return; }   // a card shown during a game is dropped
  const uint32_t now = millis();
  if (now - lastRfidPoll < RFID_POLL_MS) return;
  lastRfidPoll = now;

  if (!rfidArmed || now - rfidArmedAt >= RFID_REARM_MS) {
    const uint8_t search[] = {PN532_COMMAND_INLISTPASSIVETARGET, 1, PN532_MIFARE_ISO14443A};
    rfidArmed = pn532_i2c.writeCommand(search, sizeof(search)) == 0;
    rfidArmedAt = now;
    if (rfidArmed) rfidFails = 0;
    else if (rfidFails < 255 && ++rfidFails == 40) Serial.println("[RFID] WARNING: the reader stopped answering. Check the wiring, then send N.");
    return;
  }
#if DEBUG_MODE
  const int64_t t0 = perfNowUs();
#endif
  if (Wire.requestFrom(RFID_I2C_ADDR, (size_t)1) != 1 || !(Wire.read() & 1)) {           // no card yet
    PERF_RECORD_SINCE(PERF_NFC_POLL_EMPTY, t0);
    return;
  }

  rfidArmed = false;                                   // search again on the next poll
  uint8_t r[32];   // [0] cards found, [1] card number, [2..3] SENS_RES, [4] SEL_RES, [5] UID length, [6..] UID
  const int16_t n = pn532_i2c.readResponse(r, sizeof(r), 20);
  if (n < 7 || r[0] != 1 || (r[5] != 4 && r[5] != 7 && r[5] != 10) || 6 + r[5] > n) return;
#if DEBUG_MODE
  perfRecordSince(PERF_NFC_READ_CARD, t0);
  perfCardUidUs = perfNowUs();
#endif
  char text[21];
  for (uint8_t i = 0; i < r[5]; i++) snprintf(text + 2 * i, 3, "%02X", r[6 + i]);
  scanCard(text);
#if DEBUG_MODE
  perfCardUidUs = 0;
#endif
}

/* Nour's working PN532 start-up (setup, and Serial key N in IDLE). A missing
 * reader is a warning, not a halt: the website and the cloud keep working. */
void initNFC() {
  nfcOk = false;
  rfidArmed = false;
  rfidFails = 0;
  Wire.begin(NFC_SDA, NFC_SCL);
  Wire.setClock(RFID_I2C_HZ);
  nfc.begin();
  delay(150);
  Wire.beginTransmission(RFID_I2C_ADDR);
  Serial.printf("[RFID] I2C 0x24 status=%u (0=ACK)\n", (unsigned)Wire.endTransmission());
  uint32_t version = 0;
  for (int i = 1; i <= 5 && !version; i++) {
    Serial.printf("[RFID] PN532 firmware check %d/5\n", i);
    version = nfc.getFirmwareVersion();
    if (!version) delay(300);
  }
  if (!version) {
    Serial.println("[RFID] PN532 NOT FOUND. Check wiring/DIP switch; send N in IDLE to retry.");
    screenDirty = true;
    return;
  }
  Serial.printf("[RFID] PN532 FOUND: 0x%08lX\n", (unsigned long)version);
  bool ok = nfc.SAMConfig();
  if (!ok) { delay(150); ok = nfc.SAMConfig(); }
  Serial.println(ok ? "[RFID] SAMConfig OK" : "[RFID] SAMConfig not confirmed; card test enabled");
  nfcOk = true;
  lastUnknownCard[0] = 0;
  screenDirty = true;
}

/* ---------- Serial keys (until the hand module is connected) ---------- */
void handleKey(char k) {
#if DEBUG_MODE
  // Console response to a game input: key read here -> game updated and `state`
  // queued. Recorded only when the input really produced a `state`.
  if (k == 'w' || k == 'a' || k == 's' || k == 'd' || k == 'b') {
    const int64_t t0 = perfNowUs();
    const uint32_t sendsBefore = perfStateSends;
    if (k == 'b') pressButton();
    else tilt(k == 'w' ? Tilt::UP : k == 'a' ? Tilt::LEFT : k == 's' ? Tilt::DOWN : Tilt::RIGHT);
    if (perfStateSends != sendsBefore) perfRecordSince(PERF_INPUT_SERIAL_TO_STATE, t0);
    return;
  }
  if (k == 'p') { perfReport(); espNowPerfReport(); return; }
  if (k == 'x') { perfReset(); espNowPerfReset(); return; }
#endif
  switch (k) {
    case 'w': tilt(Tilt::UP); break;
    case 'a': tilt(Tilt::LEFT); break;
    case 's': tilt(Tilt::DOWN); break;
    case 'd': tilt(Tilt::RIGHT); break;
    case 'b': pressButton(); break;
    case 'h':
      game.handConnected = !game.handConnected;
      if (!game.handConnected) game.tilt = Tilt::NONE;
      wsSendEvent(game.handConnected ? "HAND_CONNECTED" : "HAND_DISCONNECTED");
      sendState();
      break;
    case 'n': case 'N':
      if (game.state == GameState::IDLE) initNFC();
      else Serial.println("[RFID] Reset to IDLE before retrying NFC.");
      break;
    case 'i':
      Serial.printf("[STATUS] %s | player %s | session %s | %us left | robot (%u,%u) | moves %u | browsers %u | NFC %s | Firebase %s | queued %u | heap %u (min %u)\n",
                    gameStateName(game.state), game.playerName[0] ? game.playerName : "-",
                    game.sessionId[0] ? game.sessionId : "-", game.timeLeft, game.robotX, game.robotY, game.moves,
                    (unsigned)wsClientCount(), nfcOk ? "OK" : "missing", firebaseStatusText(), resultsPendingCount(),
                    (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMinFreeHeap());
      break;
    default: break;
  }
}

void onResultSaved(const char *id) {
  if (!strcmp(id, game.sessionId)) game.resultSaved = SaveStatus::SAVED;
  wsSendEvent("RESULT_SAVED", "sessionId", id);
  sendState();
}

void setup() {
#if DEBUG_MODE
  Serial.setTxBufferSize(2048);                        // printing measurements must not block loop()
#endif
  Serial.begin(115200);
  delay(300);
  Serial.println();
  Serial.println("=== Escape Box · Console (Task 8 merge) ===");

  // Display (Nour) and its touch chip, both on hardware SPI.
  touch.begin(TOUCH_CS);                               // keeps T_CS high between reads

  SPI.begin(TFT_SCLK, TFT_MISO, TFT_MOSI);
  tft.begin(10000000);
  tft.setRotation(TFT_ROTATION);
  tft.setTextWrap(false);
  tft.fillScreen(ILI9341_BLACK);
  tft.setTextColor(ILI9341_WHITE);
  tft.setTextSize(2);
  tft.setCursor(20, 100);
  tft.print("Starting...");

  initNFC();

  prefs.begin("console", false);                       // the real session counter (§8)
  game.timeLimit = TIME_LIMIT;
  game.mazeSize = N;
  game.goalX = N - 1; game.goalY = N - 1;
  game.handConnected = true;                           // TODO (Jawad): from the ESP-NOW link
  game.firebaseConnected = false;
  resetLiveFields();

#if DEBUG_MODE
  WiFi.onEvent(perfOnWiFiEvent);
  perfWifiBeginUs = perfNowUs();
#endif

  wifiManagerBegin();                                  // non-blocking: saved network (NVS) in the background
  wifiUi.begin(tft, touch, TFT_ROTATION);
  startFirebase();
  game_results_detail::restore(prefs);
  resultsOnSaved(onResultSaved);
#if DEBUG_MODE
  espNowPerfBeginResponder();                          // answers EspNowPerfTest pings (developer only)
  Serial.println("[PERF] DEBUG_MODE on: measurements print here. Keys: p = report, x = reset");
#endif
  Serial.println("Serial keys: w a s d = tilt, b = button, h = hand link, N = NFC retry, i = status");
}

void loop() {
#if DEBUG_MODE
  const int64_t loopStartUs = perfNowUs();
#endif
  // A reconnect attempt scans every channel and would cut the hand module's
  // ESP-NOW link, so automatic reconnects wait while a game is being played.
  const bool gameActive = game.state == GameState::RUNNING || game.state == GameState::WAIT_READY;
  wifiSetQuiet(gameActive);
  wifiManagerLoop();
  webServerLoop();
  firebaseLoop();
  gatewayLoop();
  if (registration.active() && (registration.expired(millis()) || !firebaseConnected() || !wsClientCount())) {
    registrationEvent("SCAN_ERROR", registration.request, nullptr);
    endRegistration();
  }
  manageConsole();
  resultsLoop();
  if (firebaseConnected() != game.firebaseConnected) {   // protocol §6 (b)
    game.firebaseConnected = firebaseConnected();
#if DEBUG_MODE
    if (!game.firebaseConnected && perfFirebaseWasUp) PERF_START(PERF_FB_RECONNECT);
    if (game.firebaseConnected) { perfFirebaseWasUp = true; PERF_STOP(PERF_FB_RECONNECT); }
#endif
    sendState();
  }

  WsCommand c;
  while (wsNextCommand(c, game)) {
    if (firebaseConnected() && wsClientCount() && !wifiUi.active() && !registration.active()) handleCommand(c);
    else wsSendAck(c, WS_INVALID_STATE);
  }
  while (Serial.available()) handleKey((char)Serial.read());
  if (game.state == GameState::IDLE && game.playerId[0] &&
      (!wsClientCount() || !firebaseConnected() || millis()-scanAt > 60000)) {
    game.playerId[0] = game.playerName[0] = pendingCard[0] = 0;
    sendState();
  }
  rfidLoop();

  const uint32_t now = millis();
  if (game.state == GameState::RUNNING && now - lastTick >= 1000) {   // game clock
    lastTick += 1000;
    if (game.timeLeft > 0) game.timeLeft--;
    if (game.timeLeft == 0) endGame(GameResult::TIMEOUT);
  }
  if (game.tilt != Tilt::NONE && millis() - tiltSince >= TILT_HOLD_MS) game.tilt = Tilt::NONE;

  // Wi-Fi settings (administrators): they own the screen while open.
  if (wifiUi.active()) {
    if (wifiUi.loop(gameActive)) screenDirty = true;       // closed: redraw the game screen
  } else if (!gameActive && !registration.active()) {
    if (game.state != GameState::PAUSED && firebaseConnected() && wsClientCount() && wifiUi.longPressed()) wifiUi.open(false);
  }
  if (!wifiUi.active()) displayLoop();

  webSocketLoop(game);
#if DEBUG_MODE
  perfRecordSince(PERF_LOOP_ITERATION, loopStartUs);
  perfLoop();                                          // prints new samples, outside every measured interval
#endif
}
