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
 * stays queued and is tried again every 5 s. Only a confirmed collision
 * with another stored game changes the session ID.
 *
 * The queue is independent of the game state: RESET does not touch it, so a
 * finished result is still uploaded after RESET or a new START (§8).
 * PERSISTENT: the queue (5 records) is kept in NVS (Preferences namespace
 * "results", one blob, written atomically on every change), so results
 * survive a reset or a power cut and are uploaded after the restart.
 * OVERFLOW: a full queue is never overwritten. resultsQueueFull() lets the
 * game refuse to START a new game until a slot is free, so no result is
 * ever dropped silently.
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

#include <ArduinoJson.h>
#ifndef PLAYER_STORE_HOST_TEST
#include <Arduino.h>
#include <Preferences.h>
#include "firebase_link.h"
#include "perf_metrics.h"     // DEBUG_MODE timings (no effect when DEBUG_MODE is 0)
#endif
#include "session_id.h"
#include "player_store.h"

#ifndef RESULTS_QUEUE_SIZE
#define RESULTS_QUEUE_SIZE 5          // protocol §8
#endif
#ifndef RESULTS_RETRY_MS
#define RESULTS_RETRY_MS 5000         // protocol §8: retry every 5 s
#endif

/** One finished game, as stored under /sessions/<sessionId> (protocol §8). */
struct GameRecord {
  char sessionId[SESSION_ID_SIZE] = "";   // "S-3FA9C21B-000124" (or the old "S-000124")
  char playerId[24] = "";      // permanent player ID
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
/** Called when a record had to get a new session ID because a DIFFERENT game
 *  already uses its ID in Firebase (the existing record is never changed). */
typedef void (*ResultRenamedFn)(const char *oldId, const char *newId);

/* ---------- internals (not for direct use) ---------- */
namespace game_results_detail {

enum class Step : uint8_t { IDLE, WRITING, VERIFYING, CHECKING };

/* Version 1 of the NVS blob (session IDs "S-NNNNNN", 12 bytes). Read once and
 * converted, so results queued by the previous firmware are not lost. */
struct GameRecordV1 {
  char sessionId[12]; char playerId[24]; char playerName[24]; bool success; uint32_t durationSec;
  uint16_t moves, wallHits, pauses; uint8_t mazeSize, level; uint64_t endedAt; int64_t perfQueuedUs; bool perfWriteTimed;
};
struct PersistedV1 { uint8_t version; uint8_t count; GameRecordV1 queue[RESULTS_QUEUE_SIZE]; };

struct Persisted {             // the NVS blob: version, count, records
  uint8_t version = 2;
  uint8_t count = 0;
  GameRecord queue[RESULTS_QUEUE_SIZE];
};

struct State {
  bool loaded = false;
  bool nvsOk = true;
  GameRecord queue[RESULTS_QUEUE_SIZE];
  uint8_t count = 0;
  Step step = Step::IDLE;
  bool retryNow = true;        // try at once (new record, or the previous one succeeded)
  uint32_t lastTry = 0;
  ResultSavedFn onSaved = nullptr;
  ResultRenamedFn onRenamed = nullptr;
  String writeError;           // why the last write was refused (for the conflict check)
  uint32_t savedCount = 0;
  uint32_t failedCount = 0;
  String lastError;
};
inline State &state() { static State s; return s; }

/* Writes the whole queue as one NVS blob. NVS writes the new blob before it
 * erases the old one, so a power cut keeps either the old or the new queue. */
inline void persist() {
  State &s = state();
  static Persisted p;                                  // ~550 bytes: not on the stack
  p = Persisted();
  p.count = s.count;
  for (uint8_t i = 0; i < s.count; i++) { p.queue[i] = s.queue[i]; p.queue[i].perfQueuedUs = 0; p.queue[i].perfWriteTimed = false; }
  Preferences prefs;
  s.nvsOk = prefs.begin("results", false) && prefs.putBytes("queue", &p, sizeof(p)) == sizeof(p);
  prefs.end();
  if (!s.nvsOk) Serial.println("[RESULTS] WARNING: could not save the queue to flash (kept in RAM only)");
}

/* Loads the queue saved before the last reset / power cut (once). */
inline void load() {
  State &s = state();
  if (s.loaded) return;
  s.loaded = true;
  static Persisted p;
  Preferences prefs;
  if (prefs.begin("results", true)) {
    if (prefs.getBytesLength("queue") == sizeof(p) && prefs.getBytes("queue", &p, sizeof(p)) == sizeof(p) &&
        p.version == 2 && p.count <= RESULTS_QUEUE_SIZE) {
      for (uint8_t i = 0; i < p.count; i++) { s.queue[i] = p.queue[i]; s.queue[i].perfQueuedUs = 0; s.queue[i].perfWriteTimed = true; }
      s.count = p.count;
    } else if (prefs.getBytesLength("queue") == sizeof(PersistedV1)) {          // previous firmware's queue
      static PersistedV1 v1;
      if (prefs.getBytes("queue", &v1, sizeof(v1)) == sizeof(v1) && v1.version == 1 && v1.count <= RESULTS_QUEUE_SIZE) {
        for (uint8_t i = 0; i < v1.count; i++) {
          const GameRecordV1 &o = v1.queue[i];
          GameRecord r;
          strlcpy(r.sessionId, o.sessionId, sizeof(r.sessionId)); strlcpy(r.playerId, o.playerId, sizeof(r.playerId));
          strlcpy(r.playerName, o.playerName, sizeof(r.playerName));
          r.success = o.success; r.durationSec = o.durationSec; r.moves = o.moves; r.wallHits = o.wallHits;
          r.pauses = o.pauses; r.mazeSize = o.mazeSize; r.level = o.level; r.endedAt = o.endedAt; r.perfWriteTimed = true;
          s.queue[i] = r;
        }
        s.count = v1.count;
        prefs.end();
        persist();                                     // rewrite as version 2
        prefs.begin("results", true);
      }
    }
    prefs.end();
  }
  if (s.count) Serial.printf("[RESULTS] %u result(s) from before the restart are waiting for upload (oldest %s)\n",
                             s.count, s.queue[0].sessionId);
}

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
inline bool matches(const GameRecord &r, const String &payload, String &why, bool *occupied = nullptr) {
  JsonDocument doc;
  if (deserializeJson(doc, payload) || !doc.is<JsonObject>()) { why = "read-back is not a JSON object"; return false; }
  auto str = [&](const char *key, const char *want) {
    return doc[key].is<const char *>() && strcmp(doc[key].as<const char *>(), want) == 0;
  };
  auto num = [&](const char *key, unsigned long long want) {
    return doc[key].is<uint64_t>() && doc[key].as<uint64_t>() == want;
  };
  if (!str("sessionId", r.sessionId)) { why = "sessionId differs"; return false; }
  if (occupied) *occupied = doc["playerId"].is<const char *>() && doc["result"].is<const char *>();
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

inline void completeSaved(const char *how);

inline void onRead(bool ok, const String &payload) {
  State &s = state();
  if (s.step != Step::VERIFYING || !s.count) return;
  if (!ok) { fail("read-back failed: " + payload); return; }
  String why;
  if (!matches(s.queue[0], payload, why)) { fail("read-back " + why); return; }
  completeSaved("write confirmed and read-back matched");
}

/* The record is in Firebase exactly as we have it: remove it from the queue. */
inline void completeSaved(const char *how) {
  State &s = state();
  PERF_RECORD_SINCE(PERF_FB_END_TO_SAVED, s.queue[0].perfQueuedUs);   // includes any offline wait / 5 s retries
  char id[SESSION_ID_SIZE];
  strlcpy(id, s.queue[0].sessionId, sizeof(id));
  for (uint8_t i = 1; i < s.count; i++) s.queue[i - 1] = s.queue[i];   // oldest first
  s.count--;
  persist();                                      // only now, after Firebase confirmed it
  s.step = Step::IDLE;
  s.savedCount++;
  s.retryNow = true;                              // next record (if any) right away
  Serial.printf("[RESULTS] %s SAVED: %s (%u still queued)\n", id, how, s.count);
  if (s.onSaved) s.onSaved(id);
}

/* After a refused write: what is stored under our ID now?
 *   - exactly our record  -> it was already saved (idempotent retry): done
 *   - another game's data -> CONFLICT: never touch it; this game gets a new ID
 *   - empty or inconclusive read -> retain the ID and retry with backoff */
inline void onChecked(bool ok, const String &payload) {
  State &s = state();
  if (s.step != Step::CHECKING || !s.count) return;
  if (!ok) { fail("write failed (" + s.writeError + "), check failed: " + payload); return; }
  bool occupied = false;
  String why;
  if (matches(s.queue[0], payload, why, &occupied)) { completeSaved("already stored with identical data (retry)"); return; }
  if (!occupied) {
    fail("write failed, no confirmed conflict: " + s.writeError);
    // A tombstone can deny one path indefinitely. Give other ready results
    // a turn after backoff, without writing flash just to change retry order.
    for (uint8_t i = 1; i < s.count; ++i) {
      if (!players::validId(s.queue[i].playerId)) continue;
      const GameRecord deferred = s.queue[0];
      for (uint8_t j = 1; j < s.count; ++j) s.queue[j - 1] = s.queue[j];
      s.queue[s.count - 1] = deferred;
      break;
    }
    return;
  }
  char newId[SESSION_ID_SIZE], oldId[SESSION_ID_SIZE];
  strlcpy(oldId, s.queue[0].sessionId, sizeof(oldId));
  if (!sessionIdRenew(newId, sizeof(newId))) { fail("session ID conflict, and no new ID could be saved"); return; }
  strlcpy(s.queue[0].sessionId, newId, sizeof(s.queue[0].sessionId));
  persist();
  if (!s.nvsOk) {
    strlcpy(s.queue[0].sessionId, oldId, sizeof(s.queue[0].sessionId));
    fail("cannot persist replacement session ID");
    return;
  }
  s.step = Step::IDLE;
  s.retryNow = true;
  Serial.printf("[RESULTS] CONFLICT: %s already holds a different game in Firebase (left unchanged). "
                "This game is saved as %s instead.\n", oldId, newId);
  if (s.onRenamed) s.onRenamed(oldId, newId);
}

inline void onWritten(bool ok, const String &payload) {
  State &s = state();
  if (s.step != Step::WRITING || !s.count) return;
  if (!ok) {                                       // refused or failed: look at what is there before retrying
    s.writeError = payload;
    s.step = Step::CHECKING;
    if (!firebaseGet(firebaseSessionPath(s.queue[0].sessionId), onChecked)) fail("write failed: " + payload);
    return;
  }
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
/** Called when a queued result moved to a new session ID after a conflict. */
inline void resultsOnRenamed(ResultRenamedFn fn) { game_results_detail::state().onRenamed = fn; }

/** Puts a finished game in the upload queue. Returns false (and keeps the
 *  queue as it is) if the sessionId is not "S-" + 6 digits, or the queue is
 *  full. The same sessionId twice replaces the queued copy (no duplicates). */
inline bool resultsEnqueue(const GameRecord &r) {
  using namespace game_results_detail;
  State &s = state();
  load();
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
      s.retryNow = true;
      persist();
      Serial.printf("[RESULTS] %s updated in the queue\n", r.sessionId);
      return true;
    }
  }
  if (s.count >= RESULTS_QUEUE_SIZE) {             // never overwrite: the game refuses START before this
    Serial.printf("[RESULTS] ERROR: queue full (%u), %s NOT SAVED. Connect the console to the internet.\n",
                  (unsigned)RESULTS_QUEUE_SIZE, r.sessionId);
    return false;
  }
  s.queue[s.count] = r;
  s.queue[s.count].perfQueuedUs = PERF_NOW();
  s.queue[s.count].perfWriteTimed = false;
  s.count++;
  s.retryNow = true;
  persist();
  Serial.printf("[RESULTS] %s queued for upload (%u in queue)\n", r.sessionId, s.count);
  return true;
}

/** Call every loop(), after firebaseLoop(). Non-blocking. */
inline void resultsLoop() {
  using namespace game_results_detail;
  State &s = state();
  load();
  if (s.step != Step::IDLE || s.count == 0) return;
  if (!s.retryNow && millis() - s.lastTry < RESULTS_RETRY_MS) return;
  if (!firebaseCanSend()) return;               // offline or busy: try as soon as it can
  // Keep unresolved UIDs intact. Promote the oldest uploadable record without
  // changing the relative order of the other records or the NVS layout.
  uint8_t next = s.count;
  bool migrated = false;
  for (uint8_t i = 0; i < s.count; ++i) {
    GameRecord &r = s.queue[i];
    if (!players::validId(r.playerId)) {
      const auto *owner = players::legacyOwner(r.playerId, r.playerName);
      if (!owner) continue;
      strlcpy(r.playerId, owner->id, sizeof(r.playerId));
      migrated = true;
    }
    if (next == s.count) next = i;
  }
  if (next == s.count) { fail("awaiting verified card and player name in /playerDirectory"); return; }
  if (next) {
    const GameRecord ready = s.queue[next];
    for (uint8_t i = next; i > 0; --i) s.queue[i] = s.queue[i - 1];
    s.queue[0] = ready;
  }
  if (migrated || !s.nvsOk) {
    persist();
    if (!s.nvsOk) { fail("cannot persist upload queue"); return; }
  }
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
  load();
  for (uint8_t i = 0; i < s.count; i++) if (!strcmp(s.queue[i].sessionId, sessionId)) return true;
  return false;
}

inline uint8_t resultsPendingCount() { game_results_detail::load(); return game_results_detail::state().count; }
/** True when no further result fits: the game must not START a new game. */
inline bool resultsQueueFull() { return resultsPendingCount() >= RESULTS_QUEUE_SIZE; }
/** Call once in setup(): loads the results saved before a reset / power cut. */
inline void resultsBegin() { game_results_detail::load(); }
inline uint32_t resultsSavedCount() { return game_results_detail::state().savedCount; }
inline uint32_t resultsFailedCount() { return game_results_detail::state().failedCount; }
inline const String &resultsLastError() { return game_results_detail::state().lastError; }

/** The JSON that is written for a record (for logs and tests). */
inline String resultsRecordJson(const GameRecord &r) { return game_results_detail::toJson(r); }

#endif  // GAME_RESULTS_H
