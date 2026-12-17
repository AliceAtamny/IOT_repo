/* =====================================================================
 * GameResultTest.ino · Task 6 · Alice · Group 6
 * Saves GAME RESULTS (instead of Task 5's test value) with game_results.h:
 * player, duration, steps (moves) and success, in the protocol §8 format,
 * at /sessions/<sessionId>. Each upload is only "saved" after Firebase
 * confirmed the write AND the read-back matched every field.
 *
 * Until Nour's console code exists, the end of a game is simulated from the
 * Serial Monitor (115200 baud):
 *     g = a game ends with SUCCESS          t = a game ends with TIMEOUT
 *     b = three games end at once (queue order)
 *     d = the same game ends twice (must replace, never duplicate)
 *     i = status                            x = delete this boot's test records
 * Test session IDs start at S-900001 (kept in NVS, so never reused), far
 * from the real games (S-000001 ...). They stay in Firebase so you can
 * compare them in the console; x removes them.
 *
 * BEFORE COMPILING (from the repo root):
 *     python3 tools/build_website.py
 * Libraries: FirebaseClient 2.x, ArduinoJson 7.x, ESP Async WebServer + Async TCP.
 *
 * Pass criteria (task 6): for every game, "[RESULTS] S-9xxxxx SAVED: write
 * confirmed and read-back matched", then "[TEST] RESULT_SAVED" — and the same
 * values under /sessions in the Firebase console.
 * ===================================================================== */
#include <Preferences.h>
#include "wifi_manager.h"
#include "web_server.h"
#include "firebase_link.h"
#include "game_results.h"

const uint32_t TEST_ID_BASE = 900000;     // test IDs: S-900001, S-900002, ...
const uint8_t MAX_TRACKED = 20;

Preferences prefs;
char savedIds[MAX_TRACKED][12];           // test records saved this boot (for x)
uint8_t savedCount = 0;
uint8_t removeIndex = 0;
bool removing = false;
uint32_t lastStatus = 0;
bool lastConnected = false;

void printStatus() {
  Serial.printf("[TEST] WiFi %s | Firebase %s | queued %u | saved %lu | failed attempts %lu | free heap %u (min %u)\n",
                isWiFiConnected() ? "OK" : "DOWN", firebaseStatusText(), resultsPendingCount(),
                (unsigned long)resultsSavedCount(), (unsigned long)resultsFailedCount(),
                (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMinFreeHeap());
}

/* Like the game will do at ENDED: the protocol's resultSaved becomes true and
 * the RESULT_SAVED event is sent. Here we only print it. */
void onResultSaved(const char *sessionId) {
  Serial.printf("[TEST] RESULT_SAVED %s  (protocol: resultSaved = true)\n", sessionId);
  if (savedCount < MAX_TRACKED) strlcpy(savedIds[savedCount++], sessionId, sizeof(savedIds[0]));
}

/* A finished game with realistic values, as the console will build it. */
GameRecord makeGame(bool success) {
  const uint32_t n = prefs.getUInt("session", TEST_ID_BASE) + 1;
  prefs.putUInt("session", n);                     // never reuse an ID, even after a reset
  GameRecord r;
  snprintf(r.sessionId, sizeof(r.sessionId), "S-%06lu", (unsigned long)(n % 1000000));   // always 6 digits
  strlcpy(r.playerId, (n % 2) ? "04A1B2C3" : "04D5E6F7", sizeof(r.playerId));
  strlcpy(r.playerName, (n % 2) ? "Dana" : "Noam", sizeof(r.playerName));
  r.success = success;
  r.durationSec = success ? 60 + n % 200 : 300;    // a TIMEOUT used the whole 300 s
  r.moves = 12 + n % 15;
  r.wallHits = n % 6;
  r.pauses = n % 3;
  r.mazeSize = 5;
  r.level = 1;
  r.endedAt = firebaseEpochMs();                   // 0 → null if the clock is not set
  return r;
}

void endGame(bool success) {
  GameRecord r = makeGame(success);
  Serial.printf("[TEST] game %s ended: %s\n", r.sessionId, success ? "SUCCESS" : "TIMEOUT");
  Serial.printf("[TEST] record: %s\n", resultsRecordJson(r).c_str());
  if (!resultsEnqueue(r)) Serial.println("[TEST] NOT QUEUED (see the error above)");
  else if (!firebaseConnected()) Serial.println("[TEST] offline now: the result waits in the queue");
}

void onRemoved(bool ok, const String &payload) {
  Serial.printf("[TEST] delete %s: %s\n", savedIds[removeIndex], ok ? "OK" : payload.c_str());
  removeIndex++;
  if (removeIndex >= savedCount) {
    removing = false;
    savedCount = 0;
    Serial.println("[TEST] delete finished");
  }
}

void removeLoop() {
  if (!removing || removeIndex >= savedCount || !firebaseCanSend() || resultsPendingCount()) return;
  if (!firebaseRemove(firebaseSessionPath(savedIds[removeIndex]), onRemoved)) return;
}

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println();
  Serial.println("=== Escape Box · GameResultTest (Task 6) ===");
  prefs.begin("restest", false);
  Serial.printf("Next test session: S-%06lu\n", (unsigned long)prefs.getUInt("session", TEST_ID_BASE) + 1);
  connectToWiFi();
  startWebServer();
  startFirebase();
  resultsOnSaved(onResultSaved);
  Serial.println("Keys: g = SUCCESS game, t = TIMEOUT game, b = 3 games, d = same game twice, i = status, x = delete test records");
}

void loop() {
  webServerLoop();
  firebaseLoop();
  resultsLoop();
  removeLoop();

  const bool connected = firebaseConnected();
  if (connected != lastConnected) {
    lastConnected = connected;
    Serial.printf("[TEST] firebaseConnected -> %s\n", connected ? "true" : "false");
  }

  while (Serial.available()) {
    const char k = Serial.read();
    if (k == 'g') endGame(true);
    else if (k == 't') endGame(false);
    else if (k == 'b') { endGame(true); endGame(false); endGame(true); }
    else if (k == 'd') {
      GameRecord r = makeGame(true);
      resultsEnqueue(r);
      r.moves += 1;                                  // the game ends "again" with one more move
      Serial.printf("[TEST] %s queued twice; the second copy (moves %u) must be the one saved\n", r.sessionId, r.moves);
      resultsEnqueue(r);
    }
    else if (k == 'i') printStatus();
    else if (k == 'x' && savedCount) { removing = true; removeIndex = 0; Serial.printf("[TEST] deleting %u test records...\n", savedCount); }
  }

  if (millis() - lastStatus >= 30000) { lastStatus = millis(); printStatus(); }
}
