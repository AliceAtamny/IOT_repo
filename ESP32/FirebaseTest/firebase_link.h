/* =====================================================================
 * firebase_link.h · IoT Escape Box console · Firebase Realtime Database
 * Group 6 · Owner: Alice · Task 5 (Firebase from the unit test) · protocol v1.1 §8
 *
 * Built from "Unit Tests/firebase_test.ino" (the tested sign-in):
 *   FirebaseClient by Mobizt (2.x), email/password user, Google root CAs, NTP.
 * What changed compared with the unit test:
 *   - credentials come from secrets_local.h (git-ignored), not from the code
 *   - nothing blocks: WiFi, clock, sign-in and requests advance in loop()
 *   - results have one fixed place:  /sessions/<sessionId>   (protocol §8)
 *   - firebaseConnected() gives the protocol's `firebaseConnected` field
 *
 * Usage (header-only, include it in ONE .ino/.cpp file):
 *   #include "wifi_manager.h"
 *   #include "firebase_link.h"
 *   void setup() { connectToWiFi(); startFirebase(); }
 *   void loop()  { firebaseLoop(); ... }
 *
 *   String path = firebaseSessionPath("S-000124");     // "/sessions/S-000124"
 *   firebaseSetJson(path, json, onSaved);               // async, one request at a time
 *   void onSaved(bool ok, const String &payload) { ... }   // ok = Firebase confirmed
 *
 * secrets_local.h must define (see secrets_local.example.h):
 *   FIREBASE_API_KEY, FIREBASE_USER_EMAIL, FIREBASE_USER_PASSWORD, FIREBASE_DATABASE_URL
 *
 * Optional settings (define BEFORE including this file):
 *   #define FIREBASE_SESSIONS_ROOT "/sessions"
 *   #define FIREBASE_LOG 1          // print sign-in and request results to Serial
 * ===================================================================== */
#ifndef FIREBASE_LINK_H
#define FIREBASE_LINK_H

#define ENABLE_USER_AUTH
#define ENABLE_DATABASE
#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <FirebaseClient.h>
#include <ArduinoJson.h>
#include <time.h>
#include <sys/time.h>
#include <HTTPClient.h>
#include "secrets_local.h"
#include "perf_metrics.h"     // DEBUG_MODE timings (no effect when DEBUG_MODE is 0)
#include "session_id.h"

#if defined(ESCAPE_GATEWAY) || defined(ESCAPE_CLOUD)
#include "device_setup.h"
#elif !defined(FIREBASE_API_KEY) || !defined(FIREBASE_USER_EMAIL) || !defined(FIREBASE_USER_PASSWORD) || !defined(FIREBASE_DATABASE_URL)
#error "Add FIREBASE_API_KEY, FIREBASE_USER_EMAIL, FIREBASE_USER_PASSWORD and FIREBASE_DATABASE_URL to secrets_local.h (see secrets_local.example.h)."
#endif

#ifndef FIREBASE_SESSIONS_ROOT
#define FIREBASE_SESSIONS_ROOT "/sessions"     // protocol §8: /sessions/<sessionId>
#endif
#ifndef FIREBASE_LOG
#define FIREBASE_LOG 1
#endif

/** Called when a request finishes. ok = true only when Firebase confirmed it.
 *  payload = the data Firebase returned (for a read: the value as JSON text),
 *  or the error message when ok is false. */
typedef void (*FirebaseDone)(bool ok, const String &payload);

/* ---------- internals (not for direct use) ---------- */
namespace firebase_link_detail {

enum class Phase : uint8_t { WAIT_WIFI, WAIT_CLOCK, SIGNING_IN, READY };

const uint32_t CLOCK_TIMEOUT_MS = 30000;     // then start NTP again
const uint32_t HTTP_TIME_AFTER_MS = 8000;    // NTP silent this long -> read the time over HTTP
const uint32_t AUTH_TIMEOUT_MS = 120000;     // as in the unit test
const uint32_t REQUEST_TIMEOUT_MS = 20000;   // give up on a request with no answer

extern const char GOOGLE_ROOTS[];

struct State {
  Phase phase = Phase::WAIT_WIFI;
  bool started = false;
  bool appInitialized = false;
  bool lastRequestOk = true;      // false after a failed request, true after a confirmed one
  bool authTimeoutReported = false;
  uint32_t phaseSince = 0;
  // the one request in flight
  bool busy = false;
  uint32_t requestSince = 0;
  int64_t requestStartUs = 0;     // DEBUG_MODE: request start (µs) for fb.request_ok / _failed
  uint32_t requestCount = 0;      // makes each request's uid unique: "fb_req_1", "fb_req_2", ...
  String uid;                     // uid of the request in flight
  FirebaseDone done = nullptr;
  String lastError;
  bool httpTimeTried = false;     // HTTP time fallback tried in this WAIT_CLOCK round
};

inline State &state() { static State s; return s; }
inline WiFiClientSecure &tls() { static WiFiClientSecure c; return c; }
inline AsyncClientClass &client() { static AsyncClientClass c(tls()); return c; }
inline UserAuth &userAuth() {
#if defined(ESCAPE_GATEWAY) || defined(ESCAPE_CLOUD)
  static UserAuth u(FIREBASE_API_KEY, deviceSetup::identity.email, deviceSetup::identity.password);
#else
  static UserAuth u(FIREBASE_API_KEY, FIREBASE_USER_EMAIL, FIREBASE_USER_PASSWORD);
#endif
  return u;
}
inline FirebaseApp &app() { static FirebaseApp a; return a; }
inline RealtimeDatabase &db() { static RealtimeDatabase d; return d; }

inline void setPhase(Phase p) { state().phase = p; state().phaseSince = millis(); }
inline bool clockValid() { return time(nullptr) > 1700000000; }   // TLS needs the real date

/* Fallback when NTP (UDP port 123) is blocked, as on the ICST lab network:
 * read the "Date" header of a plain HTTP reply (port 80) and set the clock.
 * Blocks for at most ~3 s, and only while the clock is not set yet. */
inline bool setClockFromHttp(const char *url) {
  HTTPClient http;
  http.setTimeout(3000);
  http.setConnectTimeout(3000);
  if (!http.begin(url)) return false;
  const char *keys[] = {"Date"};
  http.collectHeaders(keys, 1);
  int code = http.sendRequest("HEAD");
  String date = http.header("Date");          // e.g. "Sun, 20 Dec 2026 16:30:00 GMT"
  http.end();
  if (code <= 0 || date.length() < 25) return false;
  static const char *MONTHS = "JanFebMarAprMayJunJulAugSepOctNovDec";
  char mon[4] = {0};
  struct tm t = {};
  if (sscanf(date.c_str(), "%*3s, %d %3s %d %d:%d:%d", &t.tm_mday, mon, &t.tm_year,
             &t.tm_hour, &t.tm_min, &t.tm_sec) != 6) return false;
  const char *m = strstr(MONTHS, mon);
  if (!m) return false;
  t.tm_mon = (m - MONTHS) / 3;
  t.tm_year -= 1900;
  setenv("TZ", "UTC0", 1); tzset();           // the console runs in UTC (configTime(0, 0, ...))
  time_t epoch = mktime(&t);
  if (epoch < 1700000000) return false;
  struct timeval tv = { epoch, 0 };
  settimeofday(&tv, nullptr);
  return true;
}

/* The Realtime Database REST API reports refused requests (rules, bad auth) as a
 * body like {"error":"Permission denied"}, and FirebaseClient can hand that over
 * as an ordinary payload. Our records never have a top-level "error" field, so an
 * object whose only member is a text "error" means the request failed. */
inline bool isErrorBody(const char *payload, String &message) {
  if (!payload) return false;
  while (*payload == ' ' || *payload == '\n' || *payload == '\r' || *payload == '\t') payload++;
  if (*payload != '{') return false;                // "null", numbers, strings: never an error body
  JsonDocument doc;
  if (deserializeJson(doc, payload)) return false;
  JsonObject obj = doc.as<JsonObject>();
  if (obj.size() != 1 || !obj["error"].is<const char *>()) return false;
  message = obj["error"].as<const char *>();
  return true;
}

inline void finishRequest(bool ok, const String &payload) {
  State &s = state();
  FirebaseDone cb = s.done;
  s.busy = false;
  s.done = nullptr;
  s.lastRequestOk = ok;
  if (!ok) s.lastError = payload;
  PERF_RECORD_SINCE(ok ? PERF_FB_REQUEST_OK : PERF_FB_REQUEST_FAILED, s.requestStartUs);
  if (cb) cb(ok, payload);
}

/* Sign-in results (same handling as the unit test, but no stop: the console keeps going). */
inline void onAuth(AsyncResult &r) {
  if (r.isError()) {
    state().lastError = r.error().message();
    Serial.printf("[FIREBASE] SIGN-IN ERROR: %s (code %d)\n", r.error().message().c_str(), r.error().code());
  }
}

/* Request results. FirebaseClient calls this for debug and event messages too
 * (isResult() is true for all of them), so only two things finish a request:
 *   - isError()   -> failed
 *   - available() -> Firebase answered with a payload: confirmed, unless the
 *     payload is an error body like {"error":"Permission denied"} (failed).
 *     SET returns the written JSON, GET the value, DELETE returns "null".
 * Debug and event messages are ignored. Each request has its own uid, so a late
 * answer from a request that already timed out can never finish a newer one. */
inline void onRequest(AsyncResult &r) {
  State &s = state();
  if (!s.busy || r.uid() != s.uid) return;      // nothing in flight, or an old request's answer
  if (r.isError()) {
#if FIREBASE_LOG
    Serial.printf("[FIREBASE] request FAILED: %s (code %d)\n", r.error().message().c_str(), r.error().code());
#endif
    finishRequest(false, r.error().message());
  } else if (r.available()) {
    String message;
    if (isErrorBody(r.c_str(), message)) {
#if FIREBASE_LOG
      Serial.printf("[FIREBASE] request REFUSED: %s\n", message.c_str());
#endif
      finishRequest(false, message);
    } else {
      finishRequest(true, String(r.c_str()));
    }
  }
  // anything else (debug / event) is progress information only
}

inline bool beginRequest(FirebaseDone cb) {
  State &s = state();
  if (s.busy || s.phase != Phase::READY || !app().ready() || WiFi.status() != WL_CONNECTED) return false;
  s.busy = true;
  s.done = cb;
  s.requestSince = millis();
  s.requestStartUs = PERF_NOW();
  s.uid = String("fb_req_") + String(++s.requestCount);
  return true;
}

}  // namespace firebase_link_detail

/* ---------- public API ---------- */

/** Call once in setup(), after connectToWiFi() (it may have failed: the
 *  module waits for WiFi by itself). Never blocks. */
inline void startFirebase() {
  using namespace firebase_link_detail;
  State &s = state();
  if (s.started) return;
  s.started = true;
  tls().setCACert(GOOGLE_ROOTS);
  tls().setHandshakeTimeout(15);
  setPhase(Phase::WAIT_WIFI);
  Serial.println("[FIREBASE] started: waiting for WiFi, clock and sign-in");
}

/** Call every loop(). Non-blocking. */
inline void firebaseLoop() {
  using namespace firebase_link_detail;
  State &s = state();
  if (!s.started) return;

  switch (s.phase) {
    case Phase::WAIT_WIFI:
      if (WiFi.status() == WL_CONNECTED) {
        configTime(0, 0, "time.google.com", "pool.ntp.org");   // UTC, as in the unit test
        s.httpTimeTried = false;
        if (!clockValid()) PERF_START_IF_IDLE(PERF_FB_CLOCK_SYNC);   // kept across 30 s retries
        setPhase(Phase::WAIT_CLOCK);
      }
      break;
    case Phase::WAIT_CLOCK:
      if (clockValid()) {
        Serial.println("[FIREBASE] clock synchronized, signing in...");
        PERF_STOP(PERF_FB_CLOCK_SYNC);
        PERF_START_IF_IDLE(PERF_FB_SIGN_IN);
        if (!s.appInitialized) {
          initializeApp(client(), app(), getAuth(userAuth()), onAuth, "auth");
          app().getApp<RealtimeDatabase>(db());
          db().url(FIREBASE_DATABASE_URL);
          s.appInitialized = true;
        }
        setPhase(Phase::SIGNING_IN);
      } else if (!s.httpTimeTried && millis() - s.phaseSince > HTTP_TIME_AFTER_MS) {
        s.httpTimeTried = true;
        Serial.println("[FIREBASE] no NTP answer, reading the time over HTTP instead...");
        if (setClockFromHttp("http://www.google.com/") || setClockFromHttp("http://neverssl.com/"))
          Serial.println("[FIREBASE] clock set from HTTP Date header");
        else
          Serial.println("[FIREBASE] HTTP time failed too (is there internet on this WiFi?)");
      } else if (millis() - s.phaseSince > CLOCK_TIMEOUT_MS) {
        Serial.println("[FIREBASE] clock not synchronized yet (internet/NTP?), retrying");
        setPhase(Phase::WAIT_WIFI);
      }
      break;
    case Phase::SIGNING_IN:
    case Phase::READY:
      break;
  }

  if (!s.appInitialized) return;
  app().loop();                                   // sign-in, token refresh and async requests

  if (s.phase == Phase::SIGNING_IN && app().ready()) {
    PERF_STOP(PERF_FB_SIGN_IN);                   // first sign-in, or a token refresh after READY was lost
    setPhase(Phase::READY);
    s.lastRequestOk = true;
    Serial.printf("[FIREBASE] signed in (uid %s). Results go to %s/<sessionId>\n",
                  app().getUid().c_str(), FIREBASE_SESSIONS_ROOT);
  } else if (s.phase == Phase::SIGNING_IN && !s.authTimeoutReported && millis() - s.phaseSince > AUTH_TIMEOUT_MS) {
    // millis() each time: setPhase(SIGNING_IN) above may have run a moment ago
    s.authTimeoutReported = true;
    Serial.println("[FIREBASE] SIGN-IN NOT READY: check the API key, the user's email/password and the Email/Password provider.");
  } else if (s.phase == Phase::READY && !app().ready()) {
    PERF_START_IF_IDLE(PERF_FB_SIGN_IN);
    setPhase(Phase::SIGNING_IN);                  // token being refreshed, or lost
  }

  // Fresh millis(): a callback inside app().loop() may have just started a new
  // request; an older time value would make millis() - requestSince wrap around.
  if (s.busy && millis() - s.requestSince > REQUEST_TIMEOUT_MS) {
    Serial.println("[FIREBASE] request timed out");
    finishRequest(false, "timeout");
  }
}

/** The protocol's `firebaseConnected` (§3): WiFi up, signed in, and the last
 *  request (if any) succeeded. */
inline bool firebaseConnected() {
  using namespace firebase_link_detail;
  return state().phase == Phase::READY && app().ready() && WiFi.status() == WL_CONNECTED && state().lastRequestOk;
}

/** True when a new request can start now (connected-ish and nothing in flight).
 *  Unlike firebaseConnected(), this ignores lastRequestOk, so a retry is allowed. */
inline bool firebaseCanSend() {
  using namespace firebase_link_detail;
  return state().phase == Phase::READY && !state().busy && app().ready() && WiFi.status() == WL_CONNECTED;
}

/** Where a game's result is stored: "/sessions/S-000124". Returns "" when the
 *  id is not "S-" followed by 6 digits, so a bad id never writes elsewhere. */
inline String firebaseSessionPath(const char *sessionId) {
  if (!sessionIdValid(sessionId)) return String();     // "S-XXXXXXXX-NNNNNN" or the old "S-NNNNNN"
  return String(FIREBASE_SESSIONS_ROOT) + "/" + sessionId;
}

/** Writes JSON at path (replaces what is there, so a repeated upload never
 *  makes a copy). Returns false if it could not start (not ready, or busy). */
inline bool firebaseSetJson(const String &path, const String &json, FirebaseDone done) {
  using namespace firebase_link_detail;
  if (path.isEmpty() || !beginRequest(done)) return false;
#if FIREBASE_LOG
  Serial.printf("[FIREBASE] SET %s\n", path.c_str());
#endif
  db().set<object_t>(client(), path, object_t(json.c_str()), onRequest, state().uid);
  return true;
}

/** Multi-path update (PATCH) at path: each key of the JSON object is a path
 *  below it; a null value deletes. Used by the cloud link to send acks, the
 *  console state and inbox deletions in one request. */
inline bool firebaseUpdate(const String &path, const String &json, FirebaseDone done) {
  using namespace firebase_link_detail;
  if (path.isEmpty() || !beginRequest(done)) return false;
#if FIREBASE_LOG > 1
  Serial.printf("[FIREBASE] UPDATE %s\n", path.c_str());
#endif
  db().update<object_t>(client(), path, object_t(json.c_str()), onRequest, state().uid);
  return true;
}

/** The signed-in Firebase account's uid ("" before sign-in). */
inline String firebaseUid() {
  using namespace firebase_link_detail;
  return state().phase == Phase::READY ? app().getUid() : String();
}

/** Reads the value at path; done() gets it as JSON text ("null" if empty). */
inline bool firebaseGet(const String &path, FirebaseDone done) {
  using namespace firebase_link_detail;
  if (path.isEmpty() || !beginRequest(done)) return false;
#if FIREBASE_LOG
  Serial.printf("[FIREBASE] GET %s\n", path.c_str());
#endif
  db().get(client(), path, onRequest, false, state().uid);
  return true;
}

/** Deletes the value at path (used by the test sketch to clean up). */
inline bool firebaseRemove(const String &path, FirebaseDone done) {
  using namespace firebase_link_detail;
  if (path.isEmpty() || !beginRequest(done)) return false;
#if FIREBASE_LOG
  Serial.printf("[FIREBASE] REMOVE %s\n", path.c_str());
#endif
  db().remove(client(), path, onRequest, state().uid);
  return true;
}

/** Unix time in ms from NTP, for `endedAt` (§8). 0 when the clock is not set. */
inline uint64_t firebaseEpochMs() {
  struct timeval tv;
  gettimeofday(&tv, nullptr);
  if (tv.tv_sec < 1700000000) return 0;
  return (uint64_t)tv.tv_sec * 1000ULL + tv.tv_usec / 1000;
}

/** Short status for Serial lines. */
inline const char *firebaseStatusText() {
  using namespace firebase_link_detail;
  switch (state().phase) {
    case Phase::WAIT_WIFI: return "waiting for WiFi";
    case Phase::WAIT_CLOCK: return "waiting for clock";
    case Phase::SIGNING_IN: return "signing in";
    case Phase::READY: return state().lastRequestOk ? "connected" : "last request failed";
  }
  return "?";
}

/* Public CA certificates (Google Trust Services), copied from the unit test.
 * These are public trust anchors, not credentials. */
namespace firebase_link_detail {
const char GOOGLE_ROOTS[] PROGMEM = R"CERTS(
-----BEGIN CERTIFICATE-----
MIIFVzCCAz+gAwIBAgINAgPlk28xsBNJiGuiFzANBgkqhkiG9w0BAQwFADBHMQsw
CQYDVQQGEwJVUzEiMCAGA1UEChMZR29vZ2xlIFRydXN0IFNlcnZpY2VzIExMQzEU
MBIGA1UEAxMLR1RTIFJvb3QgUjEwHhcNMTYwNjIyMDAwMDAwWhcNMzYwNjIyMDAw
MDAwWjBHMQswCQYDVQQGEwJVUzEiMCAGA1UEChMZR29vZ2xlIFRydXN0IFNlcnZp
Y2VzIExMQzEUMBIGA1UEAxMLR1RTIFJvb3QgUjEwggIiMA0GCSqGSIb3DQEBAQUA
A4ICDwAwggIKAoICAQC2EQKLHuOhd5s73L+UPreVp0A8of2C+X0yBoJx9vaMf/vo
27xqLpeXo4xL+Sv2sfnOhB2x+cWX3u+58qPpvBKJXqeqUqv4IyfLpLGcY9vXmX7w
Cl7raKb0xlpHDU0QM+NOsROjyBhsS+z8CZDfnWQpJSMHobTSPS5g4M/SCYe7zUjw
TcLCeoiKu7rPWRnWr4+wB7CeMfGCwcDfLqZtbBkOtdh+JhpFAz2weaSUKK0Pfybl
qAj+lug8aJRT7oM6iCsVlgmy4HqMLnXWnOunVmSPlk9orj2XwoSPwLxAwAtcvfaH
szVsrBhQf4TgTM2S0yDpM7xSma8ytSmzJSq0SPly4cpk9+aCEI3oncKKiPo4Zor8
Y/kB+Xj9e1x3+naH+uzfsQ55lVe0vSbv1gHR6xYKu44LtcXFilWr06zqkUspzBmk
MiVOKvFlRNACzqrOSbTqn3yDsEB750Orp2yjj32JgfpMpf/VjsPOS+C12LOORc92
wO1AK/1TD7Cn1TsNsYqiA94xrcx36m97PtbfkSIS5r762DL8EGMUUXLeXdYWk70p
aDPvOmbsB4om3xPXV2V4J95eSRQAogB/mqghtqmxlbCluQ0WEdrHbEg8QOB+DVrN
VjzRlwW5y0vtOUucxD/SVRNuJLDWcfr0wbrM7Rv1/oFB2ACYPTrIrnqYNxgFlQID
AQABo0IwQDAOBgNVHQ8BAf8EBAMCAYYwDwYDVR0TAQH/BAUwAwEB/zAdBgNVHQ4E
FgQU5K8rJnEaK0gnhS9SZizv8IkTcT4wDQYJKoZIhvcNAQEMBQADggIBAJ+qQibb
C5u+/x6Wki4+omVKapi6Ist9wTrYggoGxval3sBOh2Z5ofmmWJyq+bXmYOfg6LEe
QkEzCzc9zolwFcq1JKjPa7XSQCGYzyI0zzvFIoTgxQ6KfF2I5DUkzps+GlQebtuy
h6f88/qBVRRiClmpIgUxPoLW7ttXNLwzldMXG+gnoot7TiYaelpkttGsN/H9oPM4
7HLwEXWdyzRSjeZ2axfG34arJ45JK3VmgRAhpuo+9K4l/3wV3s6MJT/KYnAK9y8J
ZgfIPxz88NtFMN9iiMG1D53Dn0reWVlHxYciNuaCp+0KueIHoI17eko8cdLiA6Ef
MgfdG+RCzgwARWGAtQsgWSl4vflVy2PFPEz0tv/bal8xa5meLMFrUKTX5hgUvYU/
Z6tGn6D/Qqc6f1zLXbBwHSs09dR2CQzreExZBfMzQsNhFRAbd03OIozUhfJFfbdT
6u9AWpQKXCBfTkBdYiJ23//OYb2MI3jSNwLgjt7RETeJ9r/tSQdirpLsQBqvFAnZ
0E6yove+7u7Y/9waLd64NnHi/Hm3lCXRSHNboTXns5lndcEZOitHTtNCjv0xyBZm
2tIMPNuzjsmhDYAPexZ3FL//2wmUspO8IFgV6dtxQ/PeEMMA3KgqlbbC1j+Qa3bb
bP6MvPJwNQzcmRk13NfIRmPVNnGuV/u3gm3c
-----END CERTIFICATE-----
-----BEGIN CERTIFICATE-----
MIIFVzCCAz+gAwIBAgINAgPlrsWNBCUaqxElqjANBgkqhkiG9w0BAQwFADBHMQsw
CQYDVQQGEwJVUzEiMCAGA1UEChMZR29vZ2xlIFRydXN0IFNlcnZpY2VzIExMQzEU
MBIGA1UEAxMLR1RTIFJvb3QgUjIwHhcNMTYwNjIyMDAwMDAwWhcNMzYwNjIyMDAw
MDAwWjBHMQswCQYDVQQGEwJVUzEiMCAGA1UEChMZR29vZ2xlIFRydXN0IFNlcnZp
Y2VzIExMQzEUMBIGA1UEAxMLR1RTIFJvb3QgUjIwggIiMA0GCSqGSIb3DQEBAQUA
A4ICDwAwggIKAoICAQDO3v2m++zsFDQ8BwZabFn3GTXd98GdVarTzTukk3LvCvpt
nfbwhYBboUhSnznFt+4orO/LdmgUud+tAWyZH8QiHZ/+cnfgLFuv5AS/T3KgGjSY
6Dlo7JUle3ah5mm5hRm9iYz+re026nO8/4Piy33B0s5Ks40FnotJk9/BW9BuXvAu
MC6C/Pq8tBcKSOWIm8Wba96wyrQD8Nr0kLhlZPdcTK3ofmZemde4wj7I0BOdre7k
RXuJVfeKH2JShBKzwkCX44ofR5GmdFrS+LFjKBC4swm4VndAoiaYecb+3yXuPuWg
f9RhD1FLPD+M2uFwdNjCaKH5wQzpoeJ/u1U8dgbuak7MkogwTZq9TwtImoS1mKPV
+3PBV2HdKFZ1E66HjucMUQkQdYhMvI35ezzUIkgfKtzra7tEscszcTJGr61K8Yzo
dDqs5xoic4DSMPclQsciOzsSrZYuxsN2B6ogtzVJV+mSSeh2FnIxZyuWfoqjx5RW
Ir9qS34BIbIjMt/kmkRtWVtd9QCgHJvGeJeNkP+byKq0rxFROV7Z+2et1VsRnTKa
G73VululycslaVNVJ1zgyjbLiGH7HrfQy+4W+9OmTN6SpdTi3/UGVN4unUu0kzCq
gc7dGtxRcw1PcOnlthYhGXmy5okLdWTK1au8CcEYof/UVKGFPP0UJAOyh9OktwID
AQABo0IwQDAOBgNVHQ8BAf8EBAMCAYYwDwYDVR0TAQH/BAUwAwEB/zAdBgNVHQ4E
FgQUu//KjiOfT5nK2+JopqUVJxce2Q4wDQYJKoZIhvcNAQEMBQADggIBAB/Kzt3H
vqGf2SdMC9wXmBFqiN495nFWcrKeGk6c1SuYJF2ba3uwM4IJvd8lRuqYnrYb/oM8
0mJhwQTtzuDFycgTE1XnqGOtjHsB/ncw4c5omwX4Eu55MaBBRTUoCnGkJE+M3DyC
B19m3H0Q/gxhswWV7uGugQ+o+MePTagjAiZrHYNSVc61LwDKgEDg4XSsYPWHgJ2u
NmSRXbBoGOqKYcl3qJfEycel/FVL8/B/uWU9J2jQzGv6U53hkRrJXRqWbTKH7QMg
yALOWr7Z6v2yTcQvG99fevX4i8buMTolUVVnjWQye+mew4K6Ki3pHrTgSAai/Gev
HyICc/sgCq+dVEuhzf9gR7A/Xe8bVr2XIZYtCtFenTgCR2y59PYjJbigapordwj6
xLEokCZYCDzifqrXPW+6MYgKBesntaFJ7qBFVHvmJ2WZICGoo7z7GJa7Um8M7YNR
TOlZ4iBgxcJlkoKM8xAfDoqXvneCbT+PHV28SSe9zE8P4c52hgQjxcCMElv924Sg
JPFI/2R80L5cFtHvma3AH/vLrrw4IgYmZNralw4/KBVEqE8AyvCazM90arQ+POuV
7LXTWtiBmelDGDfrs7vRWGJB82bSj6p4lVQgw1oudCvV0b4YacCs1aTPObpRhANl
6WLAYv7YTVWW4tAR+kg0Eeye7QUd5MjWHYbL
-----END CERTIFICATE-----
-----BEGIN CERTIFICATE-----
MIICCTCCAY6gAwIBAgINAgPluILrIPglJ209ZjAKBggqhkjOPQQDAzBHMQswCQYD
VQQGEwJVUzEiMCAGA1UEChMZR29vZ2xlIFRydXN0IFNlcnZpY2VzIExMQzEUMBIG
A1UEAxMLR1RTIFJvb3QgUjMwHhcNMTYwNjIyMDAwMDAwWhcNMzYwNjIyMDAwMDAw
WjBHMQswCQYDVQQGEwJVUzEiMCAGA1UEChMZR29vZ2xlIFRydXN0IFNlcnZpY2Vz
IExMQzEUMBIGA1UEAxMLR1RTIFJvb3QgUjMwdjAQBgcqhkjOPQIBBgUrgQQAIgNi
AAQfTzOHMymKoYTey8chWEGJ6ladK0uFxh1MJ7x/JlFyb+Kf1qPKzEUURout736G
jOyxfi//qXGdGIRFBEFVbivqJn+7kAHjSxm65FSWRQmx1WyRRK2EE46ajA2ADDL2
4CejQjBAMA4GA1UdDwEB/wQEAwIBhjAPBgNVHRMBAf8EBTADAQH/MB0GA1UdDgQW
BBTB8Sa6oC2uhYHP0/EqEr24Cmf9vDAKBggqhkjOPQQDAwNpADBmAjEA9uEglRR7
VKOQFhG/hMjqb2sXnh5GmCCbn9MN2azTL818+FsuVbu/3ZL3pAzcMeGiAjEA/Jdm
ZuVDFhOD3cffL74UOO0BzrEXGhF16b0DjyZ+hOXJYKaV11RZt+cRLInUue4X
-----END CERTIFICATE-----
-----BEGIN CERTIFICATE-----
MIICCTCCAY6gAwIBAgINAgPlwGjvYxqccpBQUjAKBggqhkjOPQQDAzBHMQswCQYD
VQQGEwJVUzEiMCAGA1UEChMZR29vZ2xlIFRydXN0IFNlcnZpY2VzIExMQzEUMBIG
A1UEAxMLR1RTIFJvb3QgUjQwHhcNMTYwNjIyMDAwMDAwWhcNMzYwNjIyMDAwMDAw
WjBHMQswCQYDVQQGEwJVUzEiMCAGA1UEChMZR29vZ2xlIFRydXN0IFNlcnZpY2Vz
IExMQzEUMBIGA1UEAxMLR1RTIFJvb3QgUjQwdjAQBgcqhkjOPQIBBgUrgQQAIgNi
AATzdHOnaItgrkO4NcWBMHtLSZ37wWHO5t5GvWvVYRg1rkDdc/eJkTBa6zzuhXyi
QHY7qca4R9gq55KRanPpsXI5nymfopjTX15YhmUPoYRlBtHci8nHc8iMai/lxKvR
HYqjQjBAMA4GA1UdDwEB/wQEAwIBhjAPBgNVHRMBAf8EBTADAQH/MB0GA1UdDgQW
BBSATNbrdP9JNqPV2Py1PsVq8JQdjDAKBggqhkjOPQQDAwNpADBmAjEA6ED/g94D
9J+uHXqnLrmvT/aDHQ4thQEd0dlq7A/Cr8deVl5c1RxYIigL9zC2L7F8AjEA8GE8
p/SgguMh1YQdc4acLa/KNJvxn7kjNuK8YAOdgLOaVsjh4rsUecrNIdSUtUlD
-----END CERTIFICATE-----
)CERTS";
}  // namespace firebase_link_detail

#endif  // FIREBASE_LINK_H
