/* =====================================================================
 * cloud_panel.h · IoT Escape Box console · touchscreen settings in the
 * default ESCAPE_CLOUD build (website on Firebase Hosting, no gateway)
 *
 * Same interface as the gateway's `panel` (secure_link.h), so the existing
 * touchscreen screens (wifi_settings_ui.h, admin_touch.inc.h, the keyboard,
 * calibration and theme) work unchanged. Two ways in:
 *
 *  1. ONLINE (Firebase reachable): hold the touchscreen 3 s on the idle
 *     screen, then sign in with an ADMIN account's email and password. The
 *     console checks them with Firebase itself (Identity Toolkit sign-in, then
 *     /access/users/<uid> read with that user's own token): only an active
 *     admin is accepted. Facilitators and players are refused. The password
 *     and the token are wiped as soon as the check is done; nothing is stored.
 *     Five wrong passwords lock the sign-in for 60 s.
 *  2. OFFLINE (Firebase unreachable): hold the BOOT button 3 s (inside the
 *     box = physical access, the same rule as the offline access code), then
 *     tap "Wi-Fi setup" on the offline screen. Recorded in the offline audit
 *     log, uploaded to /audit when the console is back online.
 *
 * In both cases only Wi-Fi actions are served here (status, scan, networks,
 * connect, cancel, forget, hotspot), through the same wifiAction() as the
 * website, and never while a game is running, paused or waiting.
 * Other administration stays on the website.
 * ===================================================================== */
#ifndef CLOUD_PANEL_H
#define CLOUD_PANEL_H

#include <Arduino.h>
#include <new>
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>

inline void wifiAction(JsonDocument &req, JsonObject d);   // wifi_settings_web.h
namespace firebase_link_detail { extern const char GOOGLE_ROOTS[]; }

#ifndef CLOUD_PANEL_MAX_FAILS
#define CLOUD_PANEL_MAX_FAILS 5
#endif
#ifndef CLOUD_PANEL_LOCK_MS
#define CLOUD_PANEL_LOCK_MS 60000
#endif

namespace panel {
/* ---- set by the console sketch ---- */
static bool (*reachable)() = nullptr;       // Firebase reachable (cloudOnline)
static bool (*gameFree)() = nullptr;        // IDLE or ENDED: network changes allowed
static void (*audit)(const char *op, const char *target, bool ok) = nullptr;   // online audit (/audit)

/* ---- session ---- */
static bool physical = false;               // opened with BOOT while offline
static bool admin = false;                  // signed in as an active admin (online)
static char adminUid[40] = "";
static uint8_t fails = 0;
static uint32_t lockedUntil = 0;
static bool locked = false;                 // same name as the gateway panel (unused here)

/* ---- one request at a time (the screens wait for it) ---- */
static JsonDocument result;
static volatile bool hasResult = false, pendingLogin = false;
static bool discardLogin = false;           // the session ended while a sign-in was still running
static uint32_t since = 0;

struct LoginJob { char email[255]; char password[257]; };
struct LoginOutcome { volatile bool done; bool ok; char role[16]; char uid[40]; char error[64]; };
static LoginOutcome outcome;

inline bool online() { return physical || (reachable && reachable()); }
inline bool busy() { return pendingLogin; }

inline void wipe(LoginJob *j) { if (!j) return; memset(j, 0, sizeof(*j)); delete j; }

/* Runs in its own FreeRTOS task: two HTTPS requests (~1-2 s), never in loop(). */
inline void loginTask(void *arg) {
  LoginJob *job = static_cast<LoginJob *>(arg);
  LoginOutcome out{};
  strlcpy(out.error, "Sign-in failed", sizeof(out.error));
  {
    WiFiClientSecure tls;
    tls.setCACert(firebase_link_detail::GOOGLE_ROOTS);
    HTTPClient http;
    http.setTimeout(15000);
    http.setConnectTimeout(10000);
    String idToken;
    // 1. Email + password -> ID token (Firebase Authentication REST API).
    if (http.begin(tls, "https://identitytoolkit.googleapis.com/v1/accounts:signInWithPassword?key=" FIREBASE_API_KEY)) {
      http.addHeader("Content-Type", "application/json");
      JsonDocument req;
      req["email"] = (const char *)job->email;
      req["password"] = (const char *)job->password;
      req["returnSecureToken"] = true;
      String body;
      serializeJson(req, body);
      req.clear();
      const int code = http.POST(body);
      body.replace(job->password, "");               // no copy of the password survives
      body = String();
      String reply = http.getString();
      http.end();
      JsonDocument d;
      if (code == 200 && !deserializeJson(d, reply)) {
        idToken = d["idToken"] | "";
        strlcpy(out.uid, d["localId"] | "", sizeof(out.uid));
      } else if (code == 400) {
        strlcpy(out.error, reply.indexOf("TOO_MANY_ATTEMPTS") >= 0 ? "Too many attempts. Try later."
                                                                  : "Wrong email or password", sizeof(out.error));
      } else {
        strlcpy(out.error, code > 0 ? "Sign-in service error" : "No connection to Firebase", sizeof(out.error));
      }
      reply = String();
    }
    wipe(job);
    job = nullptr;
    // 2. The account's own access record, read with its own token.
    if (idToken.length() && out.uid[0]) {
      String url = String(FIREBASE_DATABASE_URL) + "/access/users/" + out.uid + ".json?auth=" + idToken;
      if (http.begin(tls, url)) {
        const int code = http.GET();
        String reply = http.getString();
        http.end();
        JsonDocument d;
        if (code == 200 && !deserializeJson(d, reply) && d.is<JsonObject>()) {
          strlcpy(out.role, d["role"] | "", sizeof(out.role));
          out.ok = d["active"] == true;
          if (!out.ok) strlcpy(out.error, "Account disabled", sizeof(out.error));
        } else {
          strlcpy(out.error, "Access check failed", sizeof(out.error));
        }
      }
      url.replace(idToken, "");
      idToken.replace(idToken, "");
    }
  }
  wipe(job);
  memcpy((void *)&outcome, &out, sizeof(out));
  outcome.done = true;
  vTaskDelete(nullptr);
}

inline bool startLogin(const char *email, const char *password) {
  if (ESP.getFreeHeap() < 60000) return false;         // TLS needs ~40 KB: refuse rather than crash
  LoginJob *job = new (std::nothrow) LoginJob();
  if (!job) return false;
  strlcpy(job->email, email, sizeof(job->email));
  strlcpy(job->password, password, sizeof(job->password));
  outcome.done = false;
  if (xTaskCreate(loginTask, "touchLogin", 10240, job, 1, nullptr) != pdPASS) { wipe(job); return false; }
  pendingLogin = true;
  since = millis();
  return true;
}

inline void finish(JsonDocument &body) {
  result = static_cast<JsonDocument &&>(body);
  hasResult = true;
}

/** Called by loop() through take(): turns a finished sign-in into a reply. */
inline void pollLogin() {
  if (!pendingLogin || !outcome.done) return;
  pendingLogin = false;
  if (discardLogin) {                                  // nobody is waiting for it any more
    discardLogin = false;
    memset((void *)&outcome, 0, sizeof(outcome));
    return;
  }
  JsonDocument r;
  const bool isAdmin = outcome.ok && !strcmp(outcome.role, "admin");
  if (isAdmin) {
    admin = true; fails = 0;
    strlcpy(adminUid, outcome.uid, sizeof(adminUid));
    r["role"] = "admin";
    Serial.println("[SETUP] admin signed in on the touchscreen (Firebase checked)");
  } else {
    if (++fails >= CLOUD_PANEL_MAX_FAILS) { lockedUntil = millis() + CLOUD_PANEL_LOCK_MS; fails = 0; }
    r["error"] = outcome.ok ? "Admin account required for Wi-Fi settings" : outcome.error;
    Serial.printf("[SETUP] touchscreen sign-in refused: %s\n", r["error"].as<const char *>());
  }
  if (audit) audit("touch.login", isAdmin ? adminUid : "", isAdmin);
  memset((void *)&outcome, 0, sizeof(outcome));
  finish(r);
}

/** The screens send one request and wait for take(). */
inline void pollLogin();
inline bool send(JsonDocument &body) {
  pollLogin();                                         // drops a discarded sign-in that has finished
  if (!online() || busy() || hasResult || body.overflowed()) return false;
  const char *op = body["op"] | "";
  JsonDocument r;
  if (!strcmp(op, "login")) {
    if (physical) { r["error"] = "Already in physical setup"; finish(r); return true; }
    if (millis() < lockedUntil) { r["error"] = "Too many wrong passwords. Wait 60 s."; finish(r); return true; }
    if (!startLogin(body["email"] | "", body["password"] | "")) { r["error"] = "Busy or low memory. Try again."; finish(r); }
    if (body["password"].is<const char *>()) body["password"] = "";
    return true;
  }
  if (!strncmp(op, "wifi", 4)) {
    const bool readOnly = !strcmp(op, "wifiStatus") || !strcmp(op, "wifiNetworks");
    if (!physical && !admin) r["error"] = "Admin required";
    else if (!readOnly && gameFree && !gameFree()) r["error"] = "Finish game first";
    else if (physical && !strcmp(op, "wifiHotspot")) r["error"] = "Offline mode already runs the console's hotspot";
    else {
      JsonObject out = r.to<JsonObject>();
      wifiAction(body, out);
      if (!strcmp(op, "wifiConnect") || !strcmp(op, "wifiForget") || !strcmp(op, "wifiHotspot")) {
        const bool ok = !r["error"].is<const char *>();
        if (physical) offline::auditAdd(offline::Ev::WIFI, 5, ok);        // uploaded when back online
        else if (audit) audit(!strcmp(op, "wifiConnect") ? "touch.wifiConnect" : !strcmp(op, "wifiForget")
                              ? "touch.wifiForget" : "touch.wifiHotspot", adminUid, ok);
        Serial.printf("[SETUP] touchscreen %s %s (%s)\n", op, ok ? "accepted" : "refused", physical ? "physical, offline" : "admin");
      }
    }
    if (body["password"].is<const char *>()) body["password"] = "";
    finish(r);
    return true;
  }
  r["error"] = physical ? "Only Wi-Fi settings work offline" : "Use the website for this";
  finish(r);
  return true;
}

inline bool take(JsonDocument &out) {
  pollLogin();
  if (!hasResult) return false;
  out = static_cast<JsonDocument &&>(result);
  hasResult = false; result.clear();
  return true;
}

/** Ends the touchscreen session (settings closed, signed out or timed out). */
inline void logout() {
  admin = physical = false;
  memset(adminUid, 0, sizeof(adminUid));
  hasResult = false; result.clear();
  discardLogin = pendingLogin;                         // a sign-in still running is thrown away
}
inline void invalidate() { logout(); }
inline void openPhysical() { logout(); physical = true; }
}  // namespace panel

#endif  // CLOUD_PANEL_H
