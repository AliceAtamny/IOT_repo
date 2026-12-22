/* =====================================================================
 * ConsoleTest.ino · Task 7 · Alice · Group 6
 * The console stand-in from Task 4 (WebSocketTest) with REAL Firebase:
 * dashboard over WebSocket (ws_link.h) + results saved to Firebase
 * (firebase_link.h + game_results.h), all on one board, as in protocol v1.1.
 * Used to test "the page and the cloud on the console": run a game from the
 * browser, watch it update live, and compare the page with the Firebase record.
 *
 * The hardware is still replaced by Serial Monitor keys (115200 baud):
 *     c / v   scan Dana's / Noam's card       u   scan an unknown card
 *     w a s d tilt UP / LEFT / DOWN / RIGHT   b   hand-module button (CONFIRM)
 *     h       hand module linked on/off        x   jump to the last 10 seconds
 *     i       print status                     ?   help
 * "Internet" is real now: firebaseConnected comes from firebase_link.h.
 *
 * Session IDs of this test start at S-800001 (NVS), apart from real games
 * (S-000001 ...) and the Task 6 tests (S-900001 ...).
 *
 * BEFORE COMPILING (from the repo root):  python3 tools/build_website.py
 * Libraries: ESP Async WebServer + Async TCP, ArduinoJson 7.x, FirebaseClient 2.x.
 *
 * Pass criteria (task 7): commands from the page work, the page updates live,
 * and after ENDED the page shows "Saved to Firebase" with the same values as
 * /sessions/<sessionId> in the Firebase console.
 * ===================================================================== */
#define WS_LINK_LOG 1

#include <Preferences.h>
#include "wifi_manager.h"
#include "web_server.h"
#include "ws_link.h"
#include "firebase_link.h"
#include "game_results.h"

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
const uint32_t TEST_ID_BASE = 800000;      // test sessions: S-800001, S-800002, ...

ConsoleState game;
Preferences prefs;
uint32_t lastTick = 0, tiltSince = 0;
uint16_t pauses = 0;                        // RUNNING -> PAUSED in this game (record field)
uint32_t lastEndedSession = 0;              // number of the last game that reached ENDED
GameResult lastEndedResult = GameResult::NONE;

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
      const uint32_t n = prefs.getUInt("session", TEST_ID_BASE) + 1;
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
        game.resultSaved = resultsIsPending(game.sessionId) ? SaveStatus::PENDING : SaveStatus::SAVED;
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

  // The Firebase record (protocol §8). Active time = timeLimit - timeLeft, because
  // the timer only runs in RUNNING, so it equals what the page shows.
  GameRecord rec;
  strlcpy(rec.sessionId, game.sessionId, sizeof(rec.sessionId));
  strlcpy(rec.playerId, game.playerId, sizeof(rec.playerId));
  strlcpy(rec.playerName, game.playerName, sizeof(rec.playerName));
  rec.success = (r == GameResult::SUCCESS);
  rec.durationSec = game.timeLimit - game.timeLeft;
  rec.moves = game.moves;
  rec.wallHits = game.wallHits;
  rec.pauses = pauses;
  rec.mazeSize = game.mazeSize;
  rec.level = 1;
  rec.endedAt = firebaseEpochMs();
  if (!resultsEnqueue(rec)) Serial.println("[GAME] WARNING: result not queued (see above)");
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

/* Called by game_results.h when Firebase confirmed the write and the read-back
 * matched (protocol §8): resultSaved = true and RESULT_SAVED, then a state. */
void onResultSaved(const char *id) {
  if (!strcmp(id, game.sessionId)) game.resultSaved = SaveStatus::SAVED;
  wsSendEvent("RESULT_SAVED", "sessionId", id);
  sendState();
}

/* ---------- Serial keys ---------- */
void printHelp() {
  Serial.println("Keys: c/v = Dana/Noam card, u = unknown card, w a s d = tilt, b = hand button,");
  Serial.println("      h = hand link on/off, x = last 10 s, i = status, ? = help");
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
    case 'x':
      if (game.state == GameState::RUNNING || game.state == GameState::PAUSED || game.state == GameState::WAIT_READY) {
        if (game.timeLeft > 10) game.timeLeft = 10;
        sendState();
      }
      break;
    case 'i':
      Serial.printf("[STATUS] %s | player %s | session %s | %us left | robot (%u,%u) | moves %u | browsers %u | Firebase %s | queued %u | saved %lu | heap %u (min %u)\n",
                    gameStateName(game.state), game.playerName[0] ? game.playerName : "-",
                    game.sessionId[0] ? game.sessionId : "-", game.timeLeft, game.robotX, game.robotY, game.moves,
                    (unsigned)wsClientCount(), firebaseStatusText(), resultsPendingCount(),
                    (unsigned long)resultsSavedCount(), (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMinFreeHeap());
      break;
    case '?': printHelp(); break;
    default: break;                                   // ignore newlines and other keys
  }
}

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println();
  Serial.println("=== Escape Box · ConsoleTest (Task 7) ===");
  prefs.begin("consoletest", false);                  // separate from the real firmware's counter
  Serial.printf("Next test session: S-%06lu\n", (unsigned long)prefs.getUInt("session", TEST_ID_BASE) + 1);

  game.timeLimit = TIME_LIMIT;
  game.mazeSize = N;
  game.goalX = N - 1; game.goalY = N - 1;
  game.handConnected = true;
  game.firebaseConnected = false;                     // real value from firebase_link.h
  resetLiveFields();

  connectToWiFi();
  startWebServer();
  startWebSocket();
  startFirebase();
  resultsOnSaved(onResultSaved);
  printHelp();
}

void loop() {
  webServerLoop();
  firebaseLoop();
  resultsLoop();
  if (firebaseConnected() != game.firebaseConnected) {   // protocol §6 (b): send on change
    game.firebaseConnected = firebaseConnected();
    sendState();
  }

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

  webSocketLoop(game);                                // periodic state + cleanup
}
