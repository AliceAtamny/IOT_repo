/* =====================================================================
 * game_results.h · IoT Escape Box console · saving game results to Firebase
 * Group 6 · Owner: Alice · Task 6 (game result instead of the test value)
 * Protocol v1.1 §8 (Firebase record, upload queue, RESET keeps the queue)
 *
 * When a game reaches ENDED, the game builds a GameRecord and calls
 * resultsEnqueue(). This module then, on its own and without blocking loop():
 *   1. writes the record to /sessions/<sessionId>          (firebase_link.h)
 *   2. waits for Firebase to CONFIRM the write
 *   3. reads the record back and compares every field exactly
 *   4. only then removes it from the queue and calls onSaved(sessionId),
 *      where the game sets resultSaved = true and sends RESULT_SAVED.
 * If any step fails (offline, refused, timeout, different data) the record
 * stays queued and is tried again every 5 s. Writing to the same path again
 * replaces the record, so a retry never makes a copy.
 *
 * The queue is independent of the game state: RESET does not touch it, so a
 * finished result is still uploaded after RESET or a new START (§8).
 * In the POC the queue is in RAM (5 records) and is lost on a power cut.
 *
 * Usage (header-only, include it in ONE .ino/.cpp file, after firebase_link.h):
 *   #include "firebase_link.h"
 *   #include "game_results.h"
 *   void onResultSaved(const char *sessionId) { ... resultSaved = true; RESULT_SAVED ... }
 *   void setup() { ...; startFirebase(); resultsOnSaved(onResultSaved); }
 *   void loop()  { firebaseLoop(); resultsLoop(); ... }
 *   // at ENDED:
 *   GameRecord r;  ... fill it ...;  resultsEnqueue(r);
 *
 * Optional settings (define BEFORE including this file):
 *   #define RESULTS_QUEUE_SIZE 5
 *   #define RESULTS_RETRY_MS   5000
 * ===================================================================== */
#ifndef GAME_RESULTS_H
#define GAME_RESULTS_H

#include <Arduino.h>
#include <ArduinoJson.h>
#ifdef MANAGED_BOX
#include <Preferences.h>
#endif
#include "firebase_link.h"
#include "perf_metrics.h"     // DEBUG_MODE timings (no effect when DEBUG_MODE is 0)

#ifndef RESULTS_QUEUE_SIZE
#define RESULTS_QUEUE_SIZE 5          // protocol §8
#endif
#ifndef RESULTS_RETRY_MS
#define RESULTS_RETRY_MS 5000         // protocol §8: retry every 5 s
#endif

/** One finished game, as stored under /sessions/<sessionId> (protocol §8). */
struct GameRecord {
  char sessionId[12] = "";     // "S-000124"
  char playerId[24] = "";      // stable player ID on managed consoles
  char playerName[24] = "";
  bool success = false;        // true = SUCCESS, false = TIMEOUT
  uint32_t durationSec = 0;    // active play only, pauses not counted
  uint16_t moves = 0;          // successful robot moves ("steps")
  uint16_t wallHits = 0;
  uint16_t pauses = 0;
  uint8_t mazeSize = 5;
  uint8_t level = 1;
  uint64_t endedAt = 0;        // Unix ms from NTP (firebaseEpochMs()); 0 = unknown → null
  // DEBUG_MODE only, never written to Firebase:
  int64_t perfQueuedUs = 0;    // when the game ended and the record was queued (console clock, µs)
  bool perfWriteTimed = false; // fb.game_end->write_confirmed already recorded for this record
};

/** Called once per record, after the write was confirmed AND the read-back matched. */
typedef void (*ResultSavedFn)(const char *sessionId);

/* ---------- internals (not for direct use) ---------- */
namespace game_results_detail {

enum class Step : uint8_t { IDLE, WRITING, VERIFYING };

struct State {
  GameRecord queue[RESULTS_QUEUE_SIZE];
  uint8_t count = 0;
  Step step = Step::IDLE;
  bool retryNow = true;        // try at once (new record, or the previous one succeeded)
  uint32_t lastTry = 0;
  ResultSavedFn onSaved = nullptr;
  uint32_t savedCount = 0;
  uint32_t failedCount = 0;
  String lastError;
};
inline State &state() { static State s; return s; }

#ifdef MANAGED_BOX
// Bounded, versioned NVS blob. Write only when a game finishes or is confirmed.
inline Preferences *&storage() { static Preferences *p = nullptr; return p; }
inline void persist() {
  State &s = state();
  if (!storage()) return;
  if (!s.count) { storage()->remove("pendingV1"); return; }
  const size_t bytes = sizeof(GameRecord) * s.count;
  if (storage()->putBytes("pendingV1", s.queue, bytes) != bytes)
    Serial.println("[RESULTS] NVS full, pending games in RAM only");
}
inline void restore(Preferences &prefs) {
  storage() = &prefs;
  State &s = state();
  if (!prefs.isKey("pendingV1")) return;
  const size_t n = prefs.getBytesLength("pendingV1");
  if (!n || n > sizeof(s.queue) || n % sizeof(GameRecord) ||
      prefs.getBytes("pendingV1", s.queue, n) != n) return;
  for (size_t i = 0; i < n/sizeof(GameRecord); ++i) {
    GameRecord &r = s.queue[i];
    r.sessionId[sizeof(r.sessionId)-1] = r.playerId[sizeof(r.playerId)-1] = r.playerName[sizeof(r.playerName)-1] = 0;
    if (firebaseSessionPath(r.sessionId).isEmpty()) return;
  }
  s.count = n/sizeof(GameRecord);
}
#else
inline void persist() {}
#endif

/* JSON text for a string: quotes, backslash and control characters escaped. */
inline void appendJsonString(String &out, const char *s) {
  out += '"';
  for (; *s; s++) {
    const char c = *s;
    if (c == '"' || c == '\\') { out += '\\'; out += c; }
    else if ((unsigned char)c < 0x20) { char b[8]; snprintf(b, sizeof(b), "\\u%04x", c); out += b; }
    else out += c;
  }
  out += '"';
}

/* The record exactly as protocol §8 defines it. */
inline String toJson(const GameRecord &r) {
  String j;
  j.reserve(320);
  char num[48];                 // longest: ,"endedAt": + 20 digits
  j += "{\"sessionId\":"; appendJsonString(j, r.sessionId);
  j += ",\"playerId\":"; appendJsonString(j, r.playerId);
  j += ",\"playerName\":"; appendJsonString(j, r.playerName);
  j += ",\"puzzle\":\"maze\",\"mode\":\"movement\"";
  snprintf(num, sizeof(num), ",\"level\":%u", (unsigned)r.level); j += num;
  snprintf(num, sizeof(num), ",\"mazeSize\":%u", (unsigned)r.mazeSize); j += num;
  j += r.success ? ",\"result\":\"SUCCESS\"" : ",\"result\":\"TIMEOUT\"";
  snprintf(num, sizeof(num), ",\"durationSec\":%lu", (unsigned long)r.durationSec); j += num;
  snprintf(num, sizeof(num), ",\"moves\":%u", (unsigned)r.moves); j += num;
  snprintf(num, sizeof(num), ",\"wallHits\":%u", (unsigned)r.wallHits); j += num;
  snprintf(num, sizeof(num), ",\"pauses\":%u", (unsigned)r.pauses); j += num;
  if (r.endedAt) { snprintf(num, sizeof(num), ",\"endedAt\":%llu", (unsigned long long)r.endedAt); j += num; }
  else j += ",\"endedAt\":null";
  j += '}';
  return j;
}

/* Exact comparison of what Firebase returned with the record we wrote. */
inline bool matches(const GameRecord &r, const String &payload, String &why) {
  JsonDocument doc;
  if (deserializeJson(doc, payload) || !doc.is<JsonObject>()) { why = "read-back is not a JSON object"; return false; }
  auto str = [&](const char *key, const char *want) {
    return doc[key].is<const char *>() && strcmp(doc[key].as<const char *>(), want) == 0;
  };
  auto num = [&](const char *key, unsigned long long want) {
    return doc[key].is<uint64_t>() && doc[key].as<uint64_t>() == want;
  };
  if (!str("sessionId", r.sessionId)) { why = "sessionId differs"; return false; }
  if (!str("playerId", r.playerId)) { why = "playerId differs"; return false; }
  if (!str("playerName", r.playerName)) { why = "playerName differs"; return false; }
  if (!str("puzzle", "maze") || !str("mode", "movement")) { why = "puzzle/mode differs"; return false; }
  if (!num("level", r.level) || !num("mazeSize", r.mazeSize)) { why = "level/mazeSize differs"; return false; }
  if (!str("result", r.success ? "SUCCESS" : "TIMEOUT")) { why = "result differs"; return false; }
  if (!num("durationSec", r.durationSec)) { why = "durationSec differs"; return false; }
  if (!num("moves", r.moves)) { why = "moves differs"; return false; }
  if (!num("wallHits", r.wallHits)) { why = "wallHits differs"; return false; }
  if (!num("pauses", r.pauses)) { why = "pauses differs"; return false; }
  // Firebase does not store null, so an unknown endedAt comes back as a missing key.
  if (r.endedAt ? !num("endedAt", r.endedAt) : !doc["endedAt"].isNull()) { why = "endedAt differs"; return false; }
  return true;
}

inline void fail(const String &why) {
  State &s = state();
  s.step = Step::IDLE;
  s.failedCount++;
  s.lastError = why;
  s.lastTry = millis();
  s.retryNow = false;
  Serial.printf("[RESULTS] %s not saved yet (%s), retry in %u s\n",
                s.count ? s.queue[0].sessionId : "?", why.c_str(), (unsigned)(RESULTS_RETRY_MS / 1000));
}

#ifdef MANAGED_BOX
inline void checkDeletion(bool ok, const String &payload) {
  State &s = state();
  if (s.step != Step::VERIFYING || !s.count) return;
  if (!ok || payload != "true") { fail("read-back unavailable or conflict"); return; }
  // A confirmed administrative deletion wins over a delayed retry.
  for (uint8_t i=1; i<s.count; i++) s.queue[i-1] = s.queue[i];
  s.count--;
  persist();
  s.step = Step::IDLE;
  s.retryNow = true;
}
#endif

inline void onRead(bool ok, const String &payload) {
  State &s = state();
  if (s.step != Step::VERIFYING || !s.count) return;
#ifdef MANAGED_BOX
  if ((!ok || payload == "null") && firebaseCanSend() &&
      firebaseGet(String("/deletedSessions/")+s.queue[0].sessionId, checkDeletion)) return;
#endif
  if (!ok) { fail("read-back failed: " + payload); return; }
  String why;
  if (!matches(s.queue[0], payload, why)) { fail("read-back " + why); return; }
  PERF_RECORD_SINCE(PERF_FB_END_TO_SAVED, s.queue[0].perfQueuedUs);   // includes any offline wait / 5 s retries

  char id[12];
  strlcpy(id, s.queue[0].sessionId, sizeof(id));
  for (uint8_t i = 1; i < s.count; i++) s.queue[i - 1] = s.queue[i];   // oldest first
  s.count--;
  persist();
  s.step = Step::IDLE;
  s.savedCount++;
  s.retryNow = true;                              // next record (if any) right away
  Serial.printf("[RESULTS] %s SAVED: write confirmed and read-back matched (%u still queued)\n", id, s.count);
  if (s.onSaved) s.onSaved(id);
}

inline void onWritten(bool ok, const String &payload) {
  State &s = state();
  if (s.step != Step::WRITING || !s.count) return;
#ifndef MANAGED_BOX
  if (!ok) { fail("write failed: " + payload); return; }
#else
  // A previous attempt may have committed before the network dropped.
  // Verify the immutable record even when a retry was refused.
  if (!ok && !firebaseCanSend()) { fail("write unavailable"); return; }
#endif
  if (!s.queue[0].perfWriteTimed) {
    s.queue[0].perfWriteTimed = true;
    PERF_RECORD_SINCE(PERF_FB_END_TO_WRITE_OK, s.queue[0].perfQueuedUs);
  }
  s.step = Step::VERIFYING;
  if (!firebaseGet(firebaseSessionPath(s.queue[0].sessionId), onRead)) fail("could not start the read-back");
}

}  // namespace game_results_detail

/* ---------- public API ---------- */

/** Called with the sessionId of each record once it is really saved. */
inline void resultsOnSaved(ResultSavedFn fn) { game_results_detail::state().onSaved = fn; }

/** Puts a finished game in the upload queue. Returns false (and keeps the
 *  queue as it is) if the sessionId is not "S-" + 6 digits, or the queue is
 *  full. The same sessionId twice replaces the queued copy (no duplicates). */
inline bool resultsEnqueue(const GameRecord &r) {
  using namespace game_results_detail;
  State &s = state();
  if (firebaseSessionPath(r.sessionId).isEmpty()) {
    Serial.printf("[RESULTS] ERROR: bad sessionId \"%s\", result not queued\n", r.sessionId);
    return false;
  }
  for (uint8_t i = 0; i < s.count; i++) {
    if (!strcmp(s.queue[i].sessionId, r.sessionId)) {
      if (i == 0 && s.step != Step::IDLE) {
        // The copy being uploaded now must not change under the read-back check:
        // replace it and start that upload again.
        s.step = Step::IDLE;
      }
      const int64_t queuedUs = s.queue[i].perfQueuedUs;   // keep the original end time
      const bool writeTimed = s.queue[i].perfWriteTimed;  // and never time the same game twice
      s.queue[i] = r;
      s.queue[i].perfQueuedUs = queuedUs;
      s.queue[i].perfWriteTimed = writeTimed;
      persist();
      s.retryNow = true;
      Serial.printf("[RESULTS] %s updated in the queue\n", r.sessionId);
      return true;
    }
  }
  if (s.count >= RESULTS_QUEUE_SIZE) {
    Serial.printf("[RESULTS] ERROR: queue full (%u), %s not queued\n", (unsigned)RESULTS_QUEUE_SIZE, r.sessionId);
    return false;
  }
  s.queue[s.count] = r;
  s.queue[s.count].perfQueuedUs = PERF_NOW();
  s.queue[s.count].perfWriteTimed = false;
  s.count++;
  persist();
  s.retryNow = true;
  Serial.printf("[RESULTS] %s queued for upload (%u in queue)\n", r.sessionId, s.count);
  return true;
}

/** Call every loop(), after firebaseLoop(). Non-blocking. */
inline void resultsLoop() {
  using namespace game_results_detail;
  State &s = state();
  if (s.step != Step::IDLE || s.count == 0) return;
  if (!s.retryNow && millis() - s.lastTry < RESULTS_RETRY_MS) return;
  if (!firebaseCanSend()) return;               // offline or busy: try as soon as it can
  s.step = Step::WRITING;
  s.lastTry = millis();
  s.retryNow = false;
  if (!firebaseSetJson(firebaseSessionPath(s.queue[0].sessionId), toJson(s.queue[0]), onWritten)) {
    s.step = Step::IDLE;                        // could not start: next loop tries again
  }
}

/** True while this session's result is still waiting (protocol: resultSaved = false). */
inline bool resultsIsPending(const char *sessionId) {
  using namespace game_results_detail;
  State &s = state();
  for (uint8_t i = 0; i < s.count; i++) if (!strcmp(s.queue[i].sessionId, sessionId)) return true;
  return false;
}

inline uint8_t resultsPendingCount() { return game_results_detail::state().count; }
inline uint32_t resultsSavedCount() { return game_results_detail::state().savedCount; }
inline uint32_t resultsFailedCount() { return game_results_detail::state().failedCount; }
inline const String &resultsLastError() { return game_results_detail::state().lastError; }

/** The JSON that is written for a record (for logs and tests). */
inline String resultsRecordJson(const GameRecord &r) { return game_results_detail::toJson(r); }

#endif  // GAME_RESULTS_H
