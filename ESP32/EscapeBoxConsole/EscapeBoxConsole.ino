/* =====================================================================
 * EscapeBoxConsole.ino · Group 6 · the console firmware (POC)
 * Task 8 (Alice): the website and cloud code merged into Nour's console code.
 *
 *   From Nour  (Unit Tests/tft_nfc_integration_test.ino, Display/, console_pins.h):
 *     ILI9341 2.8" display (maze, player, result) + PN532 card reader (I2C)
 *   From Alice (Tasks 3–7):
 *     web_server.h  dashboard at http://<console-ip>/
 *     ws_link.h     ws://<console-ip>/ws  (protocol v1.1 commands, state, events)
 *     firebase_link.h + game_results.h  results at /sessions/<sessionId>
 *   Game logic (state machine, timer, fixed 5×5 maze, session IDs in NVS):
 *     the tested ConsoleTest version, unchanged. The display draws the same MAZE_ART.
 *
 *   From Jawad: HandReceiver (ESP-NOW): the hand unit's tilt moves the robot,
 *     its button is the CONFIRM after Resume.
 *
 * NOT YET IN THIS VERSION: LEDs + speaker (Nour).
 * Serial Monitor test keys: w a s d = tilt, b = button, h = hand link on/off,
 *   H = hand unit status, c/v = test cards, N = NFC retry, i = status
 *
 * Wi-Fi (CONSOLE_OWN_WIFI 0, default): the console joins the network saved on the
 *   board (the phone hotspot) and shows the website address at the bottom of the
 *   screen. With no saved network it makes its own network instead (see below).
 *
 * Credentials: only in secrets_local.h (git-ignored). Never put them here.
 * BEFORE COMPILING (from the repo root):  python3 tools/build_website.py
 * Libraries: ESP Async WebServer + Async TCP (ESP32Async), ArduinoJson 7.x,
 *   FirebaseClient 2.x (Mobizt), Adafruit ILI9341 + Adafruit GFX,
 *   PN532 by Seeed Studio (github.com/Seeed-Studio/PN532): the library that reads
 *   cards on Nour's board. No IRQ/RESET wires needed.
 * Tools → Partition Scheme → "Huge APP (3MB No OTA/1MB SPIFFS)": with the default
 *   scheme the flash is 96 % full.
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
#include "ws_link.h"
#include "firebase_link.h"
#include "player_store.h"
#include "game_results.h"
#include "perf_metrics.h"
#include "espnow_perf.h"
#include "HandReceiver.h"                   // Jawad's hand unit receiver (ESP-NOW)

HandReceiver hand;

/* 0 = join the network saved on the board (phone hotspot). The hand unit follows
 *     the hotspot's channel only in unicast mode: if it shows "Disconnected", give it
 *     the console MAC once (type  mac <MAC>  in its Serial Monitor, see HandUnit/README.md).
 * 1 = the console makes its own Wi-Fi network on channel 1 (no router needed; the
 *     hand unit and the website work, the cloud does not). */
#ifndef CONSOLE_OWN_WIFI
#define CONSOLE_OWN_WIFI 0
#endif
#define CONSOLE_AP_SSID "EscapeBox-6"
#define CONSOLE_AP_PASS "escapebox6"        // local test network only, shown on the screen

const uint32_t RFID_I2C_HZ = 100000;        // pins: console_pins.h (NFC_SDA, NFC_SCL)
const uint8_t RFID_I2C_ADDR = 0x24;

uint8_t playerLevel = 1;
uint32_t identifiedGeneration = 0;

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

ConsoleState game;

uint32_t lastTick = 0, tiltSince = 0;
uint32_t lastRfidPoll = 0, rfidArmedAt = 0;
bool rfidArmed = false;                     // the PN532 is searching for a card
uint8_t rfidFails = 0;                      // commands in a row the reader did not accept
uint16_t pauses = 0;
char lastEndedSession[SESSION_ID_SIZE] = "";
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
bool ownWifiOn() { return (WiFi.getMode() & WIFI_AP) != 0; }
uint32_t linksKey() {
  if (isWiFiConnected()) return (uint32_t)WiFi.localIP() ^ (firebaseConnected() ? 1u : 0u);
  if (ownWifiOn()) return 2u;
  WifiStatus ws; wifiGetStatus(ws);
  return 4u + (uint32_t)ws.state;
}
void drawLinks() {
  shownLinks = linksKey();
  char text[52];
  if (isWiFiConnected()) {
    snprintf(text, sizeof(text), "http://%s/  Cloud %s", WiFi.localIP().toString().c_str(), firebaseConnected() ? "OK" : "offline");
  } else if (ownWifiOn()) {
    snprintf(text, sizeof(text), "%s / %s / %s", CONSOLE_AP_SSID, CONSOLE_AP_PASS, WiFi.softAPIP().toString().c_str());
  } else {
    WifiStatus ws; wifiGetStatus(ws);
    if (ws.savedSsid[0]) snprintf(text, sizeof(text), "Connecting to %s...", ws.savedSsid);
    else snprintf(text, sizeof(text), "WiFi not connected");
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

/* The console's own Wi-Fi network, on the hand unit's channel (CONSOLE_OWN_WIFI,
 * or when no network is saved on the board). */
void startOwnWifi() {
  WiFi.mode(WIFI_AP_STA);
  if (WiFi.softAP(CONSOLE_AP_SSID, CONSOLE_AP_PASS, HAND_ESPNOW_CHANNEL, 0, 2)) {
    Serial.printf("[WIFI] console network \"%s\" on channel %u. Join it, then open http://%s/\n",
                  CONSOLE_AP_SSID, HAND_ESPNOW_CHANNEL, WiFi.softAPIP().toString().c_str());
  } else {
    Serial.println("[WIFI] ERROR: the console network could not start");
  }
}

/* Firebase keys still the template's placeholders? Then the cloud is off. */
bool cloudConfigured() { return strncmp(FIREBASE_API_KEY, "YOUR", 4) != 0 && FIREBASE_API_KEY[0]; }

/* The hand unit must send on the console's exact Wi-Fi channel. On a nearby
 * channel some messages still get through, so the link looks up but moves are lost. */
void handChannelCheck() {
  static uint32_t lastCheck = 0, lastWarn = 0;
  if (millis() - lastCheck < 2000) return;
  lastCheck = millis();
  if (!hand.connected()) return;
  const uint8_t theirs = hand.tracker().last().channel, ours = hand.channel();
  if (theirs && ours && theirs != ours && millis() - lastWarn > 10000) {
    lastWarn = millis();
    Serial.printf("[hand] WARNING: the hand unit sends on channel %u, the console is on channel %u. "
                  "Moves get lost. Restart the hand unit (EN button or unplug) so it searches again.\n", theirs, ours);
  }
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
      if (resultsQueueFull()) { wsSendAck(c, "RESULTS_QUEUE_FULL"); return; }
      if (!sessionIdNext(game.sessionId, sizeof(game.sessionId))) {
        wsSendAck(c, "SESSION_STORAGE_ERROR");
        return;
      }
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
      lastUnknownCard[0] = 0;
      resetLiveFields();
      if (*lastEndedSession) {                          // keep showing the last finished game (§3)
        strlcpy(game.sessionId, lastEndedSession, sizeof(game.sessionId));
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
  strlcpy(lastEndedSession, game.sessionId, sizeof(lastEndedSession));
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
  rec.level = playerLevel;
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

/* A card was read (or typed on Serial). Cards count only in IDLE (protocol §2). */
void scanCard(const char *uid) {
  if (game.state != GameState::IDLE) return;
  if (const players::Profile *p = players::identifyCard(uid)) {
    if (!strcmp(game.playerId, p->id) && !lastUnknownCard[0]) return;
    strlcpy(game.playerId, p->id, sizeof(game.playerId));
    strlcpy(game.playerName, p->name, sizeof(game.playerName));
    playerLevel = p->level;
    identifiedGeneration = players::generation;
    lastUnknownCard[0] = 0;
    Serial.printf("[RFID] player %s identified (%s)\n", p->name, uid);
    wsSendEvent("PLAYER_IDENTIFIED");
    sendState();
#if DEBUG_MODE
    if (perfCardUidUs) PERF_RECORD_SINCE(PERF_NFC_UID_TO_IDENTIFIED, perfCardUidUs);   // real PN532 reads only
#endif
    return;
  }
  if (game.playerId[0]) {
    game.playerId[0] = game.playerName[0] = 0;
    sendState();
  }
  if (!strcmp(lastUnknownCard, uid)) return;           // report an unknown card once, not every poll
  strlcpy(lastUnknownCard, uid, sizeof(lastUnknownCard));
  Serial.printf("[RFID] unknown card %s  (check the player directory)\n", uid);
  wsSendEvent("CARD_UNKNOWN", "cardId", uid);
  screenDirty = true;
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
  if (n < 7 || r[0] != 1 || r[5] == 0 || r[5] > 10 || 6 + r[5] > n) return;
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
    case 'c': scanCard("04A1B2C3"); break;
    case 'v': scanCard("04D5E6F7"); break;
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
    case 'H':
      hand.printStatus(millis());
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

  // Display (Nour): touch controller off, hardware SPI.
  pinMode(TOUCH_CS, OUTPUT);
  digitalWrite(TOUCH_CS, HIGH);
  SPI.begin(TFT_SCLK, TFT_MISO, TFT_MOSI);
  tft.begin(10000000);
  tft.setRotation(0);
  tft.setTextWrap(false);
  tft.fillScreen(ILI9341_BLACK);
  tft.setTextColor(ILI9341_WHITE);
  tft.setTextSize(2);
  tft.setCursor(20, 100);
  tft.print("Starting...");

  initNFC();

  game.timeLimit = TIME_LIMIT;
  game.mazeSize = N;
  game.goalX = N - 1; game.goalY = N - 1;
  game.handConnected = false;                          // set by the ESP-NOW link (hand.takeLinkChange)
  game.firebaseConnected = false;
  resetLiveFields();

#if DEBUG_MODE
  WiFi.onEvent(perfOnWiFiEvent);
  perfWifiBeginUs = perfNowUs();
#endif
#if CONSOLE_OWN_WIFI
  startOwnWifi();
#else
  wifiManagerBegin();                                  // the network saved on the board (phone hotspot)
  {
    WifiStatus ws; wifiGetStatus(ws);
    if (!ws.savedSsid[0]) {
      Serial.println("[WIFI] no network saved on this board: the console makes its own network");
      startOwnWifi();
    } else {
      Serial.printf("[WIFI] joining \"%s\" (turn the hotspot on, 2.4 GHz)\n", ws.savedSsid);
      for (uint32_t t0 = millis(); !isWiFiConnected() && millis() - t0 < 20000;) { wifiManagerLoop(); delay(50); }
      if (!isWiFiConnected()) Serial.println("[WIFI] not connected yet: keeps trying in the background");
    }
  }
  wifiOnChannelChange([](uint8_t ch) {
    Serial.printf("[hand] console is now on Wi-Fi channel %u (the hand unit follows it in unicast mode)\n", ch);
  });
#endif
  hand.begin();                                        // ESP-NOW receiver, after Wi-Fi is started
  startWebServer();
  players::begin(nfcOk);
  resultsBegin();
  startWebSocket();
  if (cloudConfigured()) startFirebase();             // placeholder keys: no sign-in attempts (and no log flood)
  else Serial.println("[FIREBASE] no keys in secrets_local.h: results stay on the console");
  resultsOnSaved(onResultSaved);
  resultsOnRenamed([](const char *oldId, const char *newId) {
    if (!strcmp(lastEndedSession, oldId)) strlcpy(lastEndedSession, newId, sizeof(lastEndedSession));
    if (!strcmp(game.sessionId, oldId)) {
      strlcpy(game.sessionId, newId, sizeof(game.sessionId));
      sendState();
    }
  });
#if DEBUG_MODE
  espNowPerfBeginResponder();                          // answers EspNowPerfTest pings (developer only)
  Serial.println("[PERF] DEBUG_MODE on: measurements print here. Keys: p = report, x = reset");
#endif
  Serial.println("Serial keys: w a s d = tilt, b = button, h = hand link, c/v = test cards, N = NFC retry, i = status");
}

void loop() {
#if DEBUG_MODE
  const int64_t loopStartUs = perfNowUs();
#endif
  // Wi-Fi: reconnects by itself, but never during a game (a reconnect scans all
  // channels and would interrupt the hand unit).
  wifiSetQuiet(game.state == GameState::RUNNING || game.state == GameState::PAUSED || game.state == GameState::WAIT_READY);
  wifiManagerLoop();
  webServerLoop();
  firebaseLoop();
  players::reader = nfcOk;
  if (game.state == GameState::IDLE || game.state == GameState::ENDED) players::sync();
  if (game.state == GameState::IDLE && game.playerId[0] &&
      (identifiedGeneration != players::generation || !players::storageOk)) {
    game.playerId[0] = game.playerName[0] = 0;
    sendState();
  }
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
  while (wsNextCommand(c, game)) handleCommand(c);
  while (Serial.available()) handleKey((char)Serial.read());
  rfidLoop();

  // Hand unit (ESP-NOW) -> game (Jawad's integration)
  for (InputEvent e; (e = hand.poll(millis())) != InputEvent::None;) {
    if (e == InputEvent::NavUp) tilt(Tilt::UP);
    else if (e == InputEvent::NavDown) tilt(Tilt::DOWN);
    else if (e == InputEvent::NavLeft) tilt(Tilt::LEFT);
    else if (e == InputEvent::NavRight) tilt(Tilt::RIGHT);
    else if (e == InputEvent::Confirm) { Serial.println("[hand] PRESS"); pressButton(); }
  }
  handChannelCheck();
  switch (hand.takeLinkChange()) {
    case HandLinkTracker::LinkChange::Connected:
      game.handConnected = true;
      Serial.printf("[hand] LINK UP (hand on channel %u)\n", hand.tracker().last().channel);
      wsSendEvent("HAND_CONNECTED"); sendState(); break;
    case HandLinkTracker::LinkChange::Lost:
      game.handConnected = false; game.tilt = Tilt::NONE;
      Serial.println("[hand] LINK LOST");
      wsSendEvent("HAND_DISCONNECTED"); sendState(); break;
    default: break;
  }

  const uint32_t now = millis();
  if (game.state == GameState::RUNNING && now - lastTick >= 1000) {   // game clock
    lastTick += 1000;
    if (game.timeLeft > 0) game.timeLeft--;
    if (game.timeLeft == 0) endGame(GameResult::TIMEOUT);
  }
  if (game.tilt != Tilt::NONE && millis() - tiltSince >= TILT_HOLD_MS) game.tilt = Tilt::NONE;

  displayLoop();
  webSocketLoop(game);
#if DEBUG_MODE
  perfRecordSince(PERF_LOOP_ITERATION, loopStartUs);
  perfLoop();                                          // prints new samples, outside every measured interval
#endif
}