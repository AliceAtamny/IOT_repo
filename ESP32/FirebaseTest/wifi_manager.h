/* =====================================================================
 * wifi_manager.h · IoT Escape Box console · shared Wi-Fi manager
 * Group 6 · Owner: Alice · dynamic Wi-Fi configuration
 *
 * ONE place that owns the console's Wi-Fi. The touchscreen settings
 * (wifi_settings_ui.h) and the website Settings page (wifi_settings_web.h)
 * only send REQUESTS and read STATUS SNAPSHOTS; neither touches WiFi directly.
 *
 *   - Non-blocking: wifiManagerLoop() in loop() advances everything.
 *   - Credentials live in NVS (Preferences namespace "wifi"). secrets_local.h
 *     WIFI_SSID / WIFI_PASSWORD are used ONLY on a fresh install (nothing in
 *     NVS yet). After that, networks are changed from the screen or the
 *     website: no code change, no rebuild, no reflash.
 *   - A new network is TRIED first. It is saved only after it really
 *     connected; on failure the previous network is restored and the reason is
 *     reported (wrong password / not found / timeout).
 *   - Automatic reconnect with back-off (5 s .. 2 min). Paused while a game is
 *     running (wifiSetQuiet), because every reconnect attempt scans all
 *     channels and would interrupt the ESP-NOW hand module mid-game.
 *   - Temporary password-protected access point "EscapeBox-Setup" for offline
 *     setup. Its random password is shown ONLY on the console's screen.
 *   - Passwords are never printed, logged, returned by the API or shown
 *     (the keyboard masks them unless the admin presses the eye button).
 *   - ESP-NOW: the hand unit hunts channels 1..13 by itself when the console
 *     moves (HandLinkSender), so nothing has to be reflashed. When offline,
 *     the radio is parked on the last router channel (saved in NVS), so the
 *     hand finds the console again at once. wifiOnChannelChange() tells other
 *     modules (e.g. HandReceiver) that the channel moved.
 *
 * Threading: request functions and wifiGetStatus()/wifiGetNetworks() are safe
 * from any task (the web server's AsyncTCP task included). Everything that
 * calls the WiFi library runs in wifiManagerLoop(), i.e. in loop().
 *
 * Legacy API kept for the test sketches: connectToWiFi() (blocking, up to
 * 15 s), isWiFiConnected(), printVisibleNetworks().
 * ===================================================================== */
#ifndef WIFI_MANAGER_H
#define WIFI_MANAGER_H

#include <Arduino.h>
#include <WiFi.h>
#include <Preferences.h>
#include <esp_wifi.h>
#include <esp_random.h>
#include "secrets_local.h"
#if defined(ESCAPE_GATEWAY) || defined(ESCAPE_CLOUD)
#include "device_setup.h"
#endif

#ifndef WIFI_CONNECT_TIMEOUT_MS
#define WIFI_CONNECT_TIMEOUT_MS 20000   // one connection attempt (all its tries together)
#endif
#ifndef WIFI_CONNECT_TRIES
#define WIFI_CONNECT_TRIES 4            // Nour: many routers and phone hotspots reject the ESP32's first try and accept the next
#endif
#ifndef WIFI_RETRY_MIN_MS
#define WIFI_RETRY_MIN_MS 5000          // first automatic retry
#endif
#ifndef WIFI_RETRY_MAX_MS
#define WIFI_RETRY_MAX_MS 120000        // back-off limit
#endif
#ifndef WIFI_AP_SSID
#define WIFI_AP_SSID "EscapeBox-Setup"
#endif
#ifndef WIFI_FALLBACK_SSID
#define WIFI_FALLBACK_SSID "EscapeBox-Offline"   // offline mode: local dashboard (offline_mode.h)
#endif
#ifndef WIFI_AP_BUSY_RETRY_MS
#define WIFI_AP_BUSY_RETRY_MS 60000     // devices on our AP: try the router at most once a minute
#endif
#ifndef WIFI_AP_IDLE_TIMEOUT_MS
#define WIFI_AP_IDLE_TIMEOUT_MS 600000  // setup AP closes after 10 min with no client
#endif
#ifndef WIFI_AP_AFTER_SUCCESS_MS
#define WIFI_AP_AFTER_SUCCESS_MS 60000  // ...or 1 min after a successful network change
#endif
#ifndef WIFI_SCAN_MAX
#define WIFI_SCAN_MAX 16
#endif
#ifndef WIFI_HOSTNAME
#define WIFI_HOSTNAME "escapebox"
#endif

enum class WifiState : uint8_t { NO_NETWORK, CONNECTING, CONNECTED, WAITING_RETRY };
enum class WifiChange : uint8_t { NONE, TRYING, SUCCESS, FAILED };      // last requested network change
enum class WifiError : uint8_t { NONE, WRONG_PASSWORD, NOT_FOUND, TIMEOUT, LOST, SCAN_FAILED, OTHER };

struct WifiNetwork {
  char ssid[33];
  int8_t rssi;          // dBm
  uint8_t channel;
  bool secure;          // false = open network
};

struct WifiStatus {
  WifiState state = WifiState::NO_NETWORK;
  bool connected = false;
  char ssid[33] = "";           // network connected to / being tried
  char savedSsid[33] = "";      // network stored in NVS ("" = none)
  IPAddress ip;
  int8_t rssi = 0;
  uint8_t channel = 0;
  WifiChange change = WifiChange::NONE;
  char changeSsid[33] = "";     // network of the last requested change
  WifiError lastError = WifiError::NONE;
  uint32_t retryInMs = 0;       // WAITING_RETRY: time to the next attempt
  bool quiet = false;           // automatic reconnect paused (game running)
  bool scanning = false;
  uint8_t scanCount = 0;
  uint32_t scanAgeMs = 0;       // since the last finished scan (UINT32_MAX = never)
  bool apActive = false;
  bool apFallback = false;      // the offline-mode access point (no idle timeout)
  uint8_t apClients = 0;
  uint32_t apSecondsLeft = 0;
  IPAddress apIp;
};

inline const char *wifiStateName(WifiState s) {
  switch (s) {
    case WifiState::CONNECTED: return "connected";
    case WifiState::CONNECTING: return "connecting";
    case WifiState::WAITING_RETRY: return "offline (retrying)";
    default: return "no network";
  }
}
inline const char *wifiErrorText(WifiError e) {
  switch (e) {
    case WifiError::WRONG_PASSWORD: return "Wrong password";
    case WifiError::NOT_FOUND: return "Network not found";
    case WifiError::TIMEOUT: return "No answer (timeout)";
    case WifiError::LOST: return "Connection lost";
    case WifiError::SCAN_FAILED: return "Scan failed";
    case WifiError::OTHER: return "Could not connect";
    default: return "";
  }
}
inline const char *wifiChangeName(WifiChange c) {
  switch (c) {
    case WifiChange::TRYING: return "trying";
    case WifiChange::SUCCESS: return "success";
    case WifiChange::FAILED: return "failed";
    default: return "none";
  }
}

typedef void (*WifiChannelFn)(uint8_t newChannel);

/* ---------- internals ---------- */
namespace wifi_mgr_detail {

struct Creds { char ssid[33] = ""; char pass[65] = ""; };

struct Requests {                    // written by any task, taken by the loop
  bool scan = false, connect = false, forget = false, cancel = false, apOn = false, apOff = false;
  bool fallbackOn = false, fallbackOff = false;
  Creds connectTo;
};

struct State {
  bool started = false;
  Preferences prefs;
  Creds saved;      bool hasSaved = false;
  Creds trying;     bool isTrying = false;       // a requested change being tested
  WifiState st = WifiState::NO_NETWORK;
  WifiChange change = WifiChange::NONE;
  char changeSsid[33] = "";
  WifiError lastError = WifiError::NONE;
  uint32_t attemptStart = 0, nextRetry = 0, retryDelay = WIFI_RETRY_MIN_MS;
  uint8_t tries = 0;                             // WiFi.begin() calls in this attempt
  uint32_t tryStart = 0; bool tryAgain = false;  // rejected: next try half a second later
  bool quiet = false;
  uint8_t parkChannel = 1, lastReportedChannel = 0;
  WifiChannelFn onChannel = nullptr;
  // scan
  bool scanning = false; uint32_t scanDoneMs = 0; bool scanEver = false;
  WifiNetwork nets[WIFI_SCAN_MAX]; uint8_t netCount = 0;
  // setup AP
  bool apActive = false; bool apFallback = false; char apPass[9] = ""; uint32_t apLastClientMs = 0, apStopAt = 0;
  // events (WiFi event task)
  volatile uint8_t discReason = 0; volatile bool discFlag = false;
  // cross-task
  portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
  Requests req;
  WifiStatus snap;
};
inline State &s() { static State x; return x; }

inline bool validSsid(const char *ssid) { size_t n = ssid ? strlen(ssid) : 0; return n >= 1 && n <= 32; }
inline bool validPass(const char *p) { size_t n = p ? strlen(p) : 0; return n == 0 || (n >= 8 && n <= 63); }

inline void loadSaved() {
  State &x = s();
  x.prefs.begin("wifi", false);
  if (x.prefs.isKey("cfg")) {                      // configured from the screen/website at least once
    x.prefs.getString("ssid", x.saved.ssid, sizeof(x.saved.ssid));
    x.prefs.getString("pass", x.saved.pass, sizeof(x.saved.pass));
    x.hasSaved = x.saved.ssid[0] != 0;
  }
#if defined(ESCAPE_GATEWAY) || defined(ESCAPE_CLOUD)
  if (!x.hasSaved || digitalRead(0)==LOW) {
    // BOOT during startup selects only the pre-provisioned recovery network.
    // All actions still require live gateway authentication.
    strlcpy(x.saved.ssid,deviceSetup::identity.ssid,sizeof(x.saved.ssid));
    strlcpy(x.saved.pass,deviceSetup::identity.psk,sizeof(x.saved.pass));
    x.hasSaved=true;
  }
#else
  else {
    strlcpy(x.saved.ssid, WIFI_SSID, sizeof(x.saved.ssid));
    strlcpy(x.saved.pass, WIFI_PASSWORD, sizeof(x.saved.pass));
    x.hasSaved = validSsid(x.saved.ssid) && strcmp(x.saved.ssid, "YOUR_WIFI_NAME") != 0;
  }
  #endif
#if defined(LOCAL_WIFI_REVISION) && !defined(ESCAPE_GATEWAY) && !defined(ESCAPE_CLOUD)
  // Apply each local Wi-Fi revision once, even over a previous NVS network.
  // Commit it only on connection. Later settings changes still take priority.
  if (x.prefs.getUInt("localRev", 0) != LOCAL_WIFI_REVISION) {
    strlcpy(x.saved.ssid, WIFI_SSID, sizeof(x.saved.ssid));
    strlcpy(x.saved.pass, WIFI_PASSWORD, sizeof(x.saved.pass));
    x.hasSaved = true;
  }
#endif
  x.parkChannel = x.prefs.getUChar("ch", 1);
  if (x.parkChannel < 1 || x.parkChannel > 13) x.parkChannel = 1;
}

inline void storeSaved(const Creds &c) {
  State &x = s();
  x.saved = c; x.hasSaved = true;
  x.prefs.putString("ssid", c.ssid);
  x.prefs.putString("pass", c.pass);
  x.prefs.putBool("cfg", true);
#if defined(LOCAL_WIFI_REVISION) && !defined(ESCAPE_GATEWAY) && !defined(ESCAPE_CLOUD)
  x.prefs.putUInt("localRev", LOCAL_WIFI_REVISION);
#endif
}

inline void eraseSaved() {
  State &x = s();
  memset(&x.saved, 0, sizeof(x.saved)); x.hasSaved = false;
  x.prefs.remove("ssid");
  x.prefs.remove("pass");
  x.prefs.putBool("cfg", true);                    // do not fall back to the compiled defaults
#if defined(LOCAL_WIFI_REVISION) && !defined(ESCAPE_GATEWAY) && !defined(ESCAPE_CLOUD)
  x.prefs.putUInt("localRev", LOCAL_WIFI_REVISION);
#endif
}

/* One WiFi.begin() of an attempt (Nour's retry: a rejected try is repeated). */
inline void beginTry(const Creds &c) {
  State &x = s();
  WiFi.disconnect(false, false);
  x.discFlag = false; x.discReason = 0;
  WiFi.begin(c.ssid, c.pass[0] ? c.pass : nullptr);
  x.tryStart = millis(); x.tryAgain = false;
  x.tries++;
}
inline void startAttempt(const Creds &c) {
  State &x = s();
  x.tries = 0;
  beginTry(c);
  x.st = WifiState::CONNECTING;
  x.attemptStart = millis();
  Serial.printf("[WIFI] connecting to \"%s\"...\n", c.ssid);   // never the password
}

inline void parkRadio() {                          // offline: stay on the last router channel (ESP-NOW)
  State &x = s();
  if (!x.apActive && !x.scanning) esp_wifi_set_channel(x.parkChannel, WIFI_SECOND_CHAN_NONE);
}

inline WifiError reasonToError(uint8_t r) {
  switch (r) {
    case WIFI_REASON_AUTH_FAIL: case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT: case WIFI_REASON_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_AUTH_EXPIRE: case WIFI_REASON_MIC_FAILURE: return WifiError::WRONG_PASSWORD;
    case WIFI_REASON_NO_AP_FOUND: return WifiError::NOT_FOUND;
    default: return WifiError::OTHER;
  }
}

inline void scheduleRetry() {
  State &x = s();
  x.st = WifiState::WAITING_RETRY;
  x.nextRetry = millis() + x.retryDelay;
  x.retryDelay = min<uint32_t>(x.retryDelay * 2, WIFI_RETRY_MAX_MS);
  parkRadio();
}

inline void attemptFailed(WifiError why) {
  State &x = s();
  WiFi.disconnect(false, false);
  x.lastError = why;
  if (x.isTrying) {                                // a requested change failed: keep the old network
    x.isTrying = false;
    x.change = WifiChange::FAILED;
    Serial.printf("[WIFI] \"%s\" failed: %s. Previous network kept.\n", x.trying.ssid, wifiErrorText(why));
    memset(&x.trying, 0, sizeof(x.trying));
    if (x.hasSaved) { x.retryDelay = WIFI_RETRY_MIN_MS; startAttempt(x.saved); }
    else { x.st = WifiState::NO_NETWORK; parkRadio(); }
    return;
  }
  Serial.printf("[WIFI] \"%s\": %s, retry in %lu s\n", x.saved.ssid, wifiErrorText(why), (unsigned long)(x.retryDelay / 1000));
  scheduleRetry();
}

inline void startAp(bool fallback = false) {
  State &x = s();
  if (x.apActive) {
    x.apLastClientMs = millis();
    if (fallback && !x.apFallback) { x.apFallback = true; x.apStopAt = 0; }   // setup AP becomes the offline AP
    return;
  }
  x.apFallback = fallback;
  snprintf(x.apPass, sizeof(x.apPass), "%08lu", (unsigned long)(esp_random() % 100000000UL));
  const uint8_t ch = WiFi.status() == WL_CONNECTED ? WiFi.channel() : x.parkChannel;
  WiFi.mode(WIFI_AP_STA);
  if (!WiFi.softAP(fallback ? WIFI_FALLBACK_SSID : WIFI_AP_SSID, x.apPass, ch, 0, fallback ? 3 : 2)) {
    Serial.println("[WIFI] setup access point could not start");
    WiFi.mode(WIFI_STA);
    return;
  }
  x.apActive = true; x.apStopAt = 0; x.apLastClientMs = millis();
  Serial.printf("[WIFI] %s access point \"%s\" on, http://%s/ (password on the console screen)\n",
                fallback ? "offline" : "setup", fallback ? WIFI_FALLBACK_SSID : WIFI_AP_SSID, WiFi.softAPIP().toString().c_str());
}

inline void stopAp() {
  State &x = s();
  if (!x.apActive) return;
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
  x.apActive = false; x.apFallback = false;
  memset(x.apPass, 0, sizeof(x.apPass));
  Serial.println("[WIFI] setup access point off");
}

inline void takeScanResults(int n) {
  State &x = s();
  WifiNetwork tmp[WIFI_SCAN_MAX];
  uint8_t count = 0;
  for (int i = 0; i < n; i++) {
    String ssid = WiFi.SSID(i);
    if (ssid.isEmpty() || ssid.length() > 32) continue;           // hidden networks: "Other network"
    const int8_t rssi = (int8_t)WiFi.RSSI(i);
    int dup = -1;
    for (uint8_t k = 0; k < count; k++) if (ssid == tmp[k].ssid) { dup = k; break; }
    if (dup >= 0) { if (rssi > tmp[dup].rssi) { tmp[dup].rssi = rssi; tmp[dup].channel = WiFi.channel(i); } continue; }
    WifiNetwork w;
    strlcpy(w.ssid, ssid.c_str(), sizeof(w.ssid));
    w.rssi = rssi; w.channel = WiFi.channel(i); w.secure = WiFi.encryptionType(i) != WIFI_AUTH_OPEN;
    if (count < WIFI_SCAN_MAX) tmp[count++] = w;
    else {                                                       // full: replace the weakest
      uint8_t weakest = 0;
      for (uint8_t k = 1; k < count; k++) if (tmp[k].rssi < tmp[weakest].rssi) weakest = k;
      if (rssi > tmp[weakest].rssi) tmp[weakest] = w;
    }
  }
  for (uint8_t i = 1; i < count; i++) {                         // strongest first
    WifiNetwork v = tmp[i]; int j = i - 1;
    while (j >= 0 && tmp[j].rssi < v.rssi) { tmp[j + 1] = tmp[j]; j--; }
    tmp[j + 1] = v;
  }
  portENTER_CRITICAL(&x.lock);
  memcpy(x.nets, tmp, sizeof(WifiNetwork) * count);
  x.netCount = count;
  portEXIT_CRITICAL(&x.lock);
  x.scanDoneMs = millis(); x.scanEver = true;
}

inline void updateSnapshot() {
  State &x = s();
  WifiStatus n;
  n.state = x.st;
  n.connected = x.st == WifiState::CONNECTED;
  strlcpy(n.ssid, x.st == WifiState::CONNECTING && x.isTrying ? x.trying.ssid : x.saved.ssid, sizeof(n.ssid));
  strlcpy(n.savedSsid, x.hasSaved ? x.saved.ssid : "", sizeof(n.savedSsid));
  if (n.connected) { n.ip = WiFi.localIP(); n.rssi = (int8_t)WiFi.RSSI(); }
  uint8_t ch = 0; wifi_second_chan_t sc; esp_wifi_get_channel(&ch, &sc); n.channel = ch;
  n.change = x.change; strlcpy(n.changeSsid, x.changeSsid, sizeof(n.changeSsid));
  n.lastError = x.lastError;
  n.retryInMs = x.st == WifiState::WAITING_RETRY && (int32_t)(x.nextRetry - millis()) > 0 ? x.nextRetry - millis() : 0;
  n.quiet = x.quiet;
  n.scanning = x.scanning;
  n.scanCount = x.netCount;
  n.scanAgeMs = x.scanEver ? millis() - x.scanDoneMs : UINT32_MAX;
  n.apActive = x.apActive;
  n.apFallback = x.apFallback;
  if (x.apActive) {
    n.apClients = WiFi.softAPgetStationNum();
    n.apIp = WiFi.softAPIP();
    const uint32_t end = x.apStopAt ? x.apStopAt : x.apLastClientMs + WIFI_AP_IDLE_TIMEOUT_MS;
    n.apSecondsLeft = x.apFallback ? 0 : (int32_t)(end - millis()) > 0 ? (end - millis()) / 1000 : 0;
  }
  portENTER_CRITICAL(&x.lock);
  x.snap = n;
  portEXIT_CRITICAL(&x.lock);
}

}  // namespace wifi_mgr_detail

/* ---------- public API: requests (safe from any task) ---------- */

/** Start a network scan (results via wifiGetNetworks). */
inline void wifiRequestScan() {
  using namespace wifi_mgr_detail;
  portENTER_CRITICAL(&s().lock); s().req.scan = true; portEXIT_CRITICAL(&s().lock);
}
/** Try a network. Saved only if it connects; otherwise the previous one is
 *  restored. Returns false (and nothing happens) for an invalid SSID/password
 *  (SSID 1-32 bytes; password empty for open networks, else 8-63 characters). */
inline bool wifiRequestConnect(const char *ssid, const char *pass) {
  using namespace wifi_mgr_detail;
  if (!validSsid(ssid) || !validPass(pass)) return false;
  portENTER_CRITICAL(&s().lock);
  s().req.connect = true;
  strlcpy(s().req.connectTo.ssid, ssid, sizeof(s().req.connectTo.ssid));
  strlcpy(s().req.connectTo.pass, pass ? pass : "", sizeof(s().req.connectTo.pass));
  portEXIT_CRITICAL(&s().lock);
  return true;
}
/** Abort a requested change that is still being tried (the old network comes back). */
inline void wifiRequestCancel() { using namespace wifi_mgr_detail; portENTER_CRITICAL(&s().lock); s().req.cancel = true; portEXIT_CRITICAL(&s().lock); }
/** Erase the saved network and disconnect. The game keeps working offline. */
inline void wifiRequestForget() { using namespace wifi_mgr_detail; portENTER_CRITICAL(&s().lock); s().req.forget = true; portEXIT_CRITICAL(&s().lock); }
/** Turn the temporary "EscapeBox-Setup" access point on or off. */
inline void wifiRequestSetupAp(bool on) {
  using namespace wifi_mgr_detail;
  portENTER_CRITICAL(&s().lock);
  if (on) { s().req.apOn = true; s().req.apOff = false; } else { s().req.apOff = true; s().req.apOn = false; }
  portEXIT_CRITICAL(&s().lock);
}

/* ---------- public API: status (safe from any task) ---------- */
inline void wifiGetStatus(WifiStatus &out) {
  using namespace wifi_mgr_detail;
  portENTER_CRITICAL(&s().lock); out = s().snap; portEXIT_CRITICAL(&s().lock);
}
/** Copies the last scan results (strongest first). Returns how many. */
inline uint8_t wifiGetNetworks(WifiNetwork *out, uint8_t max) {
  using namespace wifi_mgr_detail;
  portENTER_CRITICAL(&s().lock);
  const uint8_t n = min(max, s().netCount);
  memcpy(out, s().nets, sizeof(WifiNetwork) * n);
  portEXIT_CRITICAL(&s().lock);
  return n;
}
/** Offline mode: turn the "EscapeBox-Offline" access point on/off (offline_mode.h). */
inline void wifiRequestFallbackAp(bool on) {
  using namespace wifi_mgr_detail;
  portENTER_CRITICAL(&s().lock);
  if (on) { s().req.fallbackOn = true; s().req.fallbackOff = false; } else { s().req.fallbackOff = true; s().req.fallbackOn = false; }
  portEXIT_CRITICAL(&s().lock);
}
/** Name of the access point that is on now ("" when off). */
inline const char *wifiApSsid() {
  using namespace wifi_mgr_detail;
  return !s().apActive ? "" : s().apFallback ? WIFI_FALLBACK_SSID : WIFI_AP_SSID;
}
/** The setup AP's temporary password, for the console's OWN SCREEN only. */
inline const char *wifiSetupApPassword() { return wifi_mgr_detail::s().apActive ? wifi_mgr_detail::s().apPass : ""; }

/* ---------- public API: loop side ---------- */

/** Pause automatic reconnects (call with true while a game is running). */
inline void wifiSetQuiet(bool quiet) { wifi_mgr_detail::s().quiet = quiet; }
/** Called (in loop) when the radio's channel changed after a connection. */
inline void wifiOnChannelChange(WifiChannelFn fn) { wifi_mgr_detail::s().onChannel = fn; }

/** Call once in setup(). Never blocks; connects to the saved network in the background. */
inline void wifiManagerBegin() {
  using namespace wifi_mgr_detail;
  State &x = s();
  if (x.started) return;
  x.started = true;
  loadSaved();
  WiFi.persistent(false);                          // credentials only in OUR namespace
  WiFi.setHostname(WIFI_HOSTNAME);
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(false);                    // the manager does it, with back-off and quiet mode
  WiFi.onEvent([](WiFiEvent_t e, WiFiEventInfo_t info) {
    if (e == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) {
      s().discReason = info.wifi_sta_disconnected.reason;
      s().discFlag = true;
    }
  });
  if (x.hasSaved) startAttempt(x.saved);
  else { x.st = WifiState::NO_NETWORK; parkRadio(); Serial.println("[WIFI] no network saved: use Settings on the screen or the setup access point"); }
  updateSnapshot();
}

/** Call every loop(). Non-blocking. */
inline void wifiManagerLoop() {
  using namespace wifi_mgr_detail;
  State &x = s();
  if (!x.started) return;
  const uint32_t now = millis();

  Requests r;
  portENTER_CRITICAL(&x.lock);
  r = x.req;
  x.req = Requests();
  if (r.scan && (x.st == WifiState::CONNECTING || x.scanning)) { x.req.scan = true; r.scan = false; }   // later
  portEXIT_CRITICAL(&x.lock);

  if (r.apOn) startAp();
  if (r.apOff && !x.apFallback) stopAp();          // the setup screen never closes the offline AP
  if (r.fallbackOn) startAp(true);
  if (r.fallbackOff && x.apFallback) stopAp();
  if (r.cancel && x.isTrying) attemptFailed(WifiError::OTHER);
  if (r.forget) {
    eraseSaved();
    if (!x.isTrying) { WiFi.disconnect(false, false); x.st = WifiState::NO_NETWORK; x.lastError = WifiError::NONE; parkRadio(); }
#if defined(ESCAPE_GATEWAY) || defined(ESCAPE_CLOUD)
    x.isTrying=false;
    strlcpy(x.saved.ssid,deviceSetup::identity.ssid,sizeof(x.saved.ssid));
    strlcpy(x.saved.pass,deviceSetup::identity.psk,sizeof(x.saved.pass));
    x.hasSaved=true;
    startAttempt(x.saved);
#endif
    Serial.println("[WIFI] saved network forgotten");
  }
  if (r.connect) {
    if (x.scanning) { WiFi.scanDelete(); x.scanning = false; }
    x.trying = r.connectTo; x.isTrying = true;
    x.change = WifiChange::TRYING; strlcpy(x.changeSsid, r.connectTo.ssid, sizeof(x.changeSsid));
    x.lastError = WifiError::NONE;
    startAttempt(x.trying);
  }
  memset(&r.connectTo, 0, sizeof(r.connectTo));    // do not leave a password copy on the stack frame
  if (r.scan) {
    if (WiFi.scanNetworks(true, false) == WIFI_SCAN_FAILED) x.lastError = WifiError::SCAN_FAILED;
    else x.scanning = true;
  }

  if (x.scanning) {
    const int16_t n = WiFi.scanComplete();
    if (n >= 0) { takeScanResults(n); WiFi.scanDelete(); x.scanning = false; if (x.st != WifiState::CONNECTED) parkRadio(); }
    else if (n == WIFI_SCAN_FAILED) { x.scanning = false; x.lastError = WifiError::SCAN_FAILED; }
  }

  const bool up = WiFi.status() == WL_CONNECTED && WiFi.localIP()[0] != 0;
  switch (x.st) {
    case WifiState::CONNECTING:
      if (up) {
        if (x.isTrying) {
          storeSaved(x.trying);
          x.isTrying = false; memset(&x.trying, 0, sizeof(x.trying));
          x.change = WifiChange::SUCCESS;
          if (x.apActive) x.apStopAt = now + WIFI_AP_AFTER_SUCCESS_MS;
#if defined(LOCAL_WIFI_REVISION) && !defined(ESCAPE_GATEWAY) && !defined(ESCAPE_CLOUD)
        } else if (x.prefs.getUInt("localRev", 0) != LOCAL_WIFI_REVISION) {
          storeSaved(x.saved);
#endif
        } else if (!x.prefs.isKey("cfg")) {
          storeSaved(x.saved);                     // fresh install: from now on NVS is the only source
        }
        x.st = WifiState::CONNECTED; x.lastError = WifiError::NONE; x.retryDelay = WIFI_RETRY_MIN_MS;
        const uint8_t ch = WiFi.channel();
        if (ch >= 1 && ch <= 13 && ch != x.parkChannel) { x.parkChannel = ch; x.prefs.putUChar("ch", ch); }
        Serial.printf("[WIFI] connected to \"%s\", IP %s, channel %u, %d dBm\n", x.saved.ssid,
                      WiFi.localIP().toString().c_str(), ch, WiFi.RSSI());
      } else if ((int32_t)(now - x.attemptStart) > (int32_t)WIFI_CONNECT_TIMEOUT_MS) {
        attemptFailed(x.tryAgain ? reasonToError(x.discReason) : WifiError::TIMEOUT);
      } else if (x.tryAgain) {
        if ((int32_t)(now - x.tryStart) > 500) beginTry(x.isTrying ? x.trying : x.saved);
      } else if (x.discFlag && x.discReason != WIFI_REASON_ASSOC_LEAVE && (int32_t)(now - x.tryStart) > 300) {
        x.discFlag = false;
        Serial.printf("[WIFI] try %u of %u rejected, reason %u (%s)\n", x.tries, WIFI_CONNECT_TRIES, x.discReason,
                      WiFi.STA.disconnectReasonName((wifi_err_reason_t)x.discReason));
        if (x.tries < WIFI_CONNECT_TRIES) { x.tryAgain = true; x.tryStart = now; }
        else attemptFailed(reasonToError(x.discReason));
      }
      break;
    case WifiState::CONNECTED:
      if (!up) { x.lastError = WifiError::LOST; x.retryDelay = WIFI_RETRY_MIN_MS; Serial.println("[WIFI] connection lost"); scheduleRetry(); }
      break;
    case WifiState::WAITING_RETRY:
      if (!x.hasSaved) { x.st = WifiState::NO_NETWORK; break; }
      // With devices on our access point, try the router at most once a minute:
      // an attempt briefly moves the radio, but the gateway must come back.
      if ((int32_t)(now - x.nextRetry) >= 0 && !x.quiet && !x.scanning &&
          !(x.apActive && WiFi.softAPgetStationNum() > 0 && (int32_t)(now - x.attemptStart) < (int32_t)WIFI_AP_BUSY_RETRY_MS))
        startAttempt(x.saved);
      break;
    case WifiState::NO_NETWORK:
      if (x.hasSaved && !x.quiet) startAttempt(x.saved);
      break;
  }

  // channel moved (new network): tell ESP-NOW users
  if (x.st == WifiState::CONNECTED && !x.scanning) {
    const uint8_t ch = WiFi.channel();
    if (ch && ch != x.lastReportedChannel) { x.lastReportedChannel = ch; if (x.onChannel) x.onChannel(ch); }
  }

  // setup AP lifetime
  if (x.apActive) {
    if (WiFi.softAPgetStationNum() > 0) x.apLastClientMs = now;
    if (!x.apFallback && ((x.apStopAt && (int32_t)(now - x.apStopAt) >= 0) || (int32_t)(now - x.apLastClientMs) > (int32_t)WIFI_AP_IDLE_TIMEOUT_MS)) stopAp();
  }

  updateSnapshot();
}

/* ---------- legacy API (test sketches) ---------- */

inline bool isWiFiConnected() { return WiFi.status() == WL_CONNECTED; }

/** Lists the networks the ESP32 can see (blocking, for test sketches). */
inline void printVisibleNetworks() {
  Serial.printf("Looking for \"%s\". Networks the ESP32 can see (2.4 GHz only):\n", wifi_mgr_detail::s().saved.ssid);
  const int n = WiFi.scanNetworks();
  if (n <= 0) Serial.println("  (none found)");
  for (int i = 0; i < n; i++) Serial.printf("  %-32s signal %d dBm\n", WiFi.SSID(i).c_str(), WiFi.RSSI(i));
  WiFi.scanDelete();
}

/** Old blocking start (up to 15 s) for the test sketches. The console uses
 *  wifiManagerBegin() + wifiManagerLoop() instead. */
inline bool connectToWiFi() {
  wifiManagerBegin();
  const uint32_t t0 = millis();
  while (!isWiFiConnected() && millis() - t0 < 15000) { wifiManagerLoop(); delay(50); }
  wifiManagerLoop();
  WiFi.setAutoReconnect(true);                     // test sketches do not call wifiManagerLoop()
  if (isWiFiConnected()) { Serial.printf("WiFi connected, IP %s, channel %u\n", WiFi.localIP().toString().c_str(), WiFi.channel()); return true; }
  Serial.println("WiFi not connected yet (keeps trying in wifiManagerLoop()).");
  return false;
}

#endif  // WIFI_MANAGER_H
