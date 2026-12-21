/* =====================================================================
 * WebSocketTest.ino · Task 4 · Alice · Group 6
 * Tests the dashboard ↔ console WebSocket (ws_link.h) on a real ESP32,
 * without the rest of the hardware. It runs a small stand-in for the game
 * that follows protocol v1.1: state machine, timer, the fixed 5×5 maze,
 * session IDs in NVS and a pretend Firebase upload.
 *
 * The real hardware is replaced by keys typed in the Serial Monitor
 * (115200 baud, any line ending). Type ? for the list:
 *     c / v   scan Dana's / Noam's card       u   scan an unknown card
 *     w a s d tilt UP / LEFT / DOWN / RIGHT   b   hand-module button (CONFIRM)
 *     h       hand module linked on/off        n   internet (Firebase) on/off
 *     x       jump to the last 10 seconds      i   print status
 *
 * BEFORE COMPILING (from the repo root, after every website change):
 *     python3 tools/build_website.py
 * It copies web_server.h, website_data.h, wifi_manager.h, ws_link.h and
 * secrets_local.h into this folder (git-ignored copies).
 *
 * Libraries: "ESP Async WebServer" + "Async TCP" (ESP32Async), "ArduinoJson" 7.x.
 * Board: ESP32 Dev Module.
 *
 * Pass criteria (task 4): Start / Pause / Resume / Reset from the page reach
 * the console (Serial shows them), and the page updates without a refresh.
 * ===================================================================== */
#define WS_LINK_LOG 1

#include <Preferences.h>
#include "wifi_manager.h"
#include "web_server.h"
#include "ws_link.h"

/* The fixed maze. MUST be identical to CONFIG.MAZE in Website/script.js (gap G1). */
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

struct Card { const char *uid; const char *name; };
static const Card CARDS[] = { {"04A1B2C3", "Dana"}, {"04D5E6F7", "Noam"} };

const uint16_t TIME_LIMIT = 300;
const uint32_t TILT_HOLD_MS = 350;
const uint32_t UPLOAD_DELAY_MS = 1500;      // pretend Firebase round trip
const uint8_t QUEUE_MAX = 5;                // protocol §8

ConsoleState game;
Preferences prefs;
uint32_t lastTick = 0, tiltSince = 0, lastUploadTry = 0;
uint32_t lastEndedSession = 0;              // number of the last game that reached ENDED
GameResult lastEndedResult = GameResult::NONE;
uint32_t uploadQueue[QUEUE_MAX];            // session numbers waiting for "Firebase"
uint8_t queued = 0;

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

/* ---------- helpers ---------- */
void sendState() { wsSendState(game); }

void formatSession(uint32_t n, char *out, size_t len) { snprintf(out, len, "S-%06lu", (unsigned long)n); }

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
      const uint32_t n = prefs.getUInt("session", 0) + 1;
      prefs.putUInt("session", n);                     // saved BEFORE the game begins (§8)
      formatSession(n, game.sessionId, sizeof(game.sessionId));
      resetLiveFields();
      game.result = GameResult::NONE;
      game.resultSaved = SaveStatus::NONE;
      game.state = GameState::RUNNING;
      lastTick = millis();
      break;
    }
    case WsCmd::PAUSE:
      if (game.state != GameState::RUNNING) { wsSendAck(c, WS_INVALID_STATE); return; }
      game.state = GameState::PAUSED;
      game.tilt = Tilt::NONE;
      break;
    case WsCmd::RESUME:
      if (game.state != GameState::PAUSED) { wsSendAck(c, WS_INVALID_STATE); return; }
      game.state = GameState::WAIT_READY;                // play continues only after CONFIRM
      Serial.println("[GAME] Waiting for the hand-module button: type b");
      break;
    case WsCmd::SET_TIME:                                // only in EscapeBoxConsole
      wsSendAck(c, "UNKNOWN_COMMAND");
      return;
    case WsCmd::RESET:
      game.state = GameState::IDLE;
      game.playerId[0] = 0; game.playerName[0] = 0;
      resetLiveFields();
      // Keep showing the last finished game (§3); the upload queue is not touched (§8).
      if (lastEndedSession) {
        formatSession(lastEndedSession, game.sessionId, sizeof(game.sessionId));
        game.result = lastEndedResult;
        bool pending = false;
        for (uint8_t i = 0; i < queued; i++) pending |= (uploadQueue[i] == lastEndedSession);
        game.resultSaved = pending ? SaveStatus::PENDING : SaveStatus::SAVED;
      } else {
        game.sessionId[0] = 0; game.result = GameResult::NONE; game.resultSaved = SaveStatus::NONE;
      }
      break;
  }
  Serial.printf("[GAME] %s accepted -> %s\n", wsCmdName(c.cmd), gameStateName(game.state));
  wsSendAck(c);          // ack first, then state (§2)
  sendState();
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
  if (queued < QUEUE_MAX) uploadQueue[queued++] = lastEndedSession;
  else Serial.println("[GAME] WARNING: upload queue full, result not queued");
  lastUploadTry = millis();
  Serial.printf("[GAME] %s ended: %s\n", game.sessionId, r == GameResult::SUCCESS ? "SUCCESS" : "TIMEOUT");
  sendState();
}

void tilt(Tilt dir) {
  if (!game.handConnected) { Serial.println("[HW] hand module is off (h)"); return; }
  game.tilt = dir;
  tiltSince = millis();
  if (game.state != GameState::RUNNING) return;        // tilt moves the robot only while RUNNING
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
  Serial.printf("[GAME] robot (%u,%u), %u moves\n", game.robotX, game.robotY, game.moves);
  if (game.robotX == game.goalX && game.robotY == game.goalY) endGame(GameResult::SUCCESS);
  else sendState();
}

void scanCard(const char *uid) {
  if (game.state != GameState::IDLE) { Serial.println("[HW] card ignored: cards are read only in IDLE"); return; }
  for (const Card &c : CARDS) {
    if (!strcmp(c.uid, uid)) {
      strlcpy(game.playerId, c.uid, sizeof(game.playerId));
      strlcpy(game.playerName, c.name, sizeof(game.playerName));
      Serial.printf("[HW] player %s identified\n", c.name);
      wsSendEvent("PLAYER_IDENTIFIED");
      sendState();
      return;
    }
  }
  Serial.printf("[HW] unknown card %s\n", uid);
  wsSendEvent("CARD_UNKNOWN", "cardId", uid);
}

void pressButton() {
  if (!game.handConnected || game.state != GameState::WAIT_READY) {
    Serial.println("[HW] button ignored (only used in WAIT_READY)");
    return;
  }
  game.state = GameState::RUNNING;
  lastTick = millis();
  wsSendEvent("PLAYER_READY");
  sendState();
}

/* Pretend Firebase: the oldest result is "saved" after a short delay when online. */
void uploadLoop() {
  if (!queued || !game.firebaseConnected || millis() - lastUploadTry < UPLOAD_DELAY_MS) return;
  lastUploadTry = millis();
  const uint32_t n = uploadQueue[0];
  for (uint8_t i = 1; i < queued; i++) uploadQueue[i - 1] = uploadQueue[i];
  queued--;
  char id[12];
  formatSession(n, id, sizeof(id));
  Serial.printf("[FIREBASE] %s saved (pretend)\n", id);
  if (!strcmp(id, game.sessionId)) game.resultSaved = SaveStatus::SAVED;
  wsSendEvent("RESULT_SAVED", "sessionId", id);
  sendState();
}

/* ---------- Serial keys ---------- */
void printHelp() {
  Serial.println("Keys: c/v = Dana/Noam card, u = unknown card, w a s d = tilt, b = hand button,");
  Serial.println("      h = hand link on/off, n = internet on/off, x = last 10 s, i = status, ? = help");
}

void handleKey(char k) {
  switch (k) {
    case 'c': scanCard("04A1B2C3"); break;
    case 'v': scanCard("04D5E6F7"); break;
    case 'u': scanCard("04FFEE01"); break;
    case 'w': tilt(Tilt::UP); break;
    case 'a': tilt(Tilt::LEFT); break;
    case 's': tilt(Tilt::DOWN); break;
    case 'd': tilt(Tilt::RIGHT); break;
    case 'b': pressButton(); break;
    case 'h':
      game.handConnected = !game.handConnected;
      if (!game.handConnected) game.tilt = Tilt::NONE;
      Serial.printf("[HW] hand module %s\n", game.handConnected ? "linked" : "disconnected");
      wsSendEvent(game.handConnected ? "HAND_CONNECTED" : "HAND_DISCONNECTED");
      sendState();
      break;
    case 'n':
      game.firebaseConnected = !game.firebaseConnected;
      Serial.printf("[HW] internet %s\n", game.firebaseConnected ? "on" : "off");
      sendState();
      break;
    case 'x':
      if (game.state == GameState::RUNNING || game.state == GameState::PAUSED || game.state == GameState::WAIT_READY) {
        if (game.timeLeft > 10) game.timeLeft = 10;
        sendState();
      }
      break;
    case 'i':
      Serial.printf("[STATUS] %s | player %s | session %s | %us left | robot (%u,%u) | browsers %u | queued %u | heap %u\n",
                    gameStateName(game.state), game.playerName[0] ? game.playerName : "-",
                    game.sessionId[0] ? game.sessionId : "-", game.timeLeft, game.robotX, game.robotY,
                    (unsigned)wsClientCount(), queued, (unsigned)ESP.getFreeHeap());
      break;
    case '?': printHelp(); break;
    default: break;                                   // ignore newlines and other keys
  }
}

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println();
  Serial.println("=== Escape Box · WebSocketTest (Task 4) ===");
  prefs.begin("wstest", false);                       // separate from the real firmware's counter
  Serial.printf("Last session number in NVS: %u\n", (unsigned)prefs.getUInt("session", 0));

  game.timeLimit = TIME_LIMIT;
  game.mazeSize = N;
  game.goalX = N - 1; game.goalY = N - 1;
  game.handConnected = true;
  game.firebaseConnected = true;
  resetLiveFields();

  connectToWiFi();
  startWebServer();
  startWebSocket();
  printHelp();
}

void loop() {
  webServerLoop();

  WsCommand c;
  while (wsNextCommand(c, game)) handleCommand(c);

  while (Serial.available()) handleKey((char)Serial.read());

  const uint32_t now = millis();
  if (game.state == GameState::RUNNING && now - lastTick >= 1000) {   // game clock
    lastTick += 1000;
    if (game.timeLeft > 0) game.timeLeft--;
    if (game.timeLeft == 0) endGame(GameResult::TIMEOUT);
  }
  if (game.tilt != Tilt::NONE && now - tiltSince >= TILT_HOLD_MS) game.tilt = Tilt::NONE;
  uploadLoop();

  webSocketLoop(game);                                // periodic state + cleanup
}
