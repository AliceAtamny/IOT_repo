/* =====================================================================
 * wifi_settings_web.h · IoT Escape Box console · Wi-Fi settings for the website
 * Group 6 · REST endpoints on the existing web server (port 80), used by
 * Website/settings.html. The WebSocket protocol v1.1 is NOT changed.
 *
 * Every request needs the admin PIN in the "X-Admin-Pin" header
 * (admin_auth.h: 5 wrong PINs -> lock-out). Wi-Fi passwords are accepted
 * but never returned, logged or echoed. The handlers run on the AsyncTCP
 * task, so they only call wifi_manager.h request/status functions.
 *
 *   GET  /api/wifi/status            current status (JSON)
 *   POST /api/wifi/scan              start a scan
 *   GET  /api/wifi/networks          last scan results
 *   POST /api/wifi/connect           form: ssid, password  (tried, saved only if it works)
 *   POST /api/wifi/cancel            stop a connection attempt
 *   POST /api/wifi/forget            erase the saved network
 *   POST /api/wifi/hotspot           form: on=1|0  (setup access point)
 *   POST /api/admin/pin              form: newPin (4-8 digits)
 * ===================================================================== */
#ifndef WIFI_SETTINGS_WEB_H
#define WIFI_SETTINGS_WEB_H

#include <ArduinoJson.h>
#include "web_server.h"
#include "wifi_manager.h"
#include "admin_auth.h"

namespace wifi_web_detail {
inline void sendJson(AsyncWebServerRequest *r, int code, JsonDocument &doc) {
  String out;
  serializeJson(doc, out);
  AsyncWebServerResponse *res = r->beginResponse(code, "application/json", out);
  res->addHeader("Cache-Control", "no-store");
  r->send(res);
}
inline void sendSimple(AsyncWebServerRequest *r, int code, const char *key, const char *value) {
  JsonDocument d; d[key] = value; sendJson(r, code, d);
}
/** PIN check. Sends 401/429 itself and returns false when not allowed. */
inline bool authorized(AsyncWebServerRequest *r) {
  if (const uint32_t locked = adminLockedSeconds()) {
    JsonDocument d; d["error"] = "locked"; d["retryIn"] = locked; sendJson(r, 429, d); return false;
  }
  const AsyncWebHeader *h = r->getHeader("X-Admin-Pin");
  if (!h || !adminCheckPin(h->value().c_str())) {
    JsonDocument d; d["error"] = "pin";
    if (const uint32_t locked = adminLockedSeconds()) d["retryIn"] = locked; else d["triesLeft"] = adminTriesLeft();
    sendJson(r, 401, d);
    return false;
  }
  return true;
}
inline String formValue(AsyncWebServerRequest *r, const char *name) {
  const AsyncWebParameter *p = r->getParam(name, true);
  return p ? p->value() : String();
}
}  // namespace wifi_web_detail

/** Call once in setup(), after startWebServer(). */
inline void startWifiSettingsWeb() {
  using namespace wifi_web_detail;
  AsyncWebServer &srv = getWebServer();

  srv.on("/api/wifi/status", HTTP_GET, [](AsyncWebServerRequest *r) {
    if (!authorized(r)) return;
    WifiStatus st; wifiGetStatus(st);
    JsonDocument d;
    d["state"] = wifiStateName(st.state);
    d["connected"] = st.connected;
    d["ssid"] = (const char *)st.ssid;
    d["savedSsid"] = (const char *)st.savedSsid;
    d["ip"] = st.connected ? st.ip.toString() : String();
    d["rssi"] = st.rssi;
    d["channel"] = st.channel;
    d["change"] = wifiChangeName(st.change);
    d["changeSsid"] = (const char *)st.changeSsid;
    d["error"] = wifiErrorText(st.lastError);
    d["retryInSec"] = st.retryInMs / 1000;
    d["quiet"] = st.quiet;
    d["hotspot"] = st.apActive;
    d["hotspotSsid"] = WIFI_AP_SSID;
    d["hotspotClients"] = st.apClients;
    d["hotspotSecondsLeft"] = st.apSecondsLeft;
    d["hotspotIp"] = st.apActive ? st.apIp.toString() : String();
    d["hostname"] = WIFI_HOSTNAME;
    sendJson(r, 200, d);
  });

  srv.on("/api/wifi/scan", HTTP_POST, [](AsyncWebServerRequest *r) {
    if (!authorized(r)) return;
    wifiRequestScan();
    sendSimple(r, 202, "ok", "scanning");
  });

  srv.on("/api/wifi/networks", HTTP_GET, [](AsyncWebServerRequest *r) {
    if (!authorized(r)) return;
    WifiStatus st; wifiGetStatus(st);
    static WifiNetwork nets[WIFI_SCAN_MAX];        // AsyncTCP runs handlers one at a time
    const uint8_t n = wifiGetNetworks(nets, WIFI_SCAN_MAX);
    JsonDocument d;
    d["scanning"] = st.scanning;
    if (st.scanAgeMs == UINT32_MAX) d["ageSec"] = nullptr; else d["ageSec"] = st.scanAgeMs / 1000;
    JsonArray a = d["networks"].to<JsonArray>();
    for (uint8_t i = 0; i < n; i++) {
      JsonObject o = a.add<JsonObject>();
      o["ssid"] = (const char *)nets[i].ssid; o["rssi"] = nets[i].rssi;
      o["channel"] = nets[i].channel; o["secure"] = nets[i].secure;
    }
    sendJson(r, 200, d);
  });

  srv.on("/api/wifi/connect", HTTP_POST, [](AsyncWebServerRequest *r) {
    if (!authorized(r)) return;
    String ssid = formValue(r, "ssid"), pass = formValue(r, "password");
    const bool ok = wifiRequestConnect(ssid.c_str(), pass.c_str());
    for (size_t i = 0; i < pass.length(); i++) pass.setCharAt(i, 0);   // wipe our copy
    if (!ok) { sendSimple(r, 400, "error", "Network name 1-32 characters; password empty (open network) or 8-63 characters."); return; }
    sendSimple(r, 202, "ok", "trying");
  });

  srv.on("/api/wifi/cancel", HTTP_POST, [](AsyncWebServerRequest *r) {
    if (!authorized(r)) return;
    wifiRequestCancel();
    sendSimple(r, 200, "ok", "cancelled");
  });

  srv.on("/api/wifi/forget", HTTP_POST, [](AsyncWebServerRequest *r) {
    if (!authorized(r)) return;
    wifiRequestForget();
    sendSimple(r, 200, "ok", "forgotten");
  });

  srv.on("/api/wifi/hotspot", HTTP_POST, [](AsyncWebServerRequest *r) {
    if (!authorized(r)) return;
    const bool on = formValue(r, "on") == "1";
    wifiRequestSetupAp(on);
    sendSimple(r, 200, "ok", on ? "starting (password on the console screen)" : "stopping");
  });

  srv.on("/api/admin/pin", HTTP_POST, [](AsyncWebServerRequest *r) {
    if (!authorized(r)) return;
    String pin = formValue(r, "newPin");
    const bool ok = adminSetPin(pin.c_str());
    for (size_t i = 0; i < pin.length(); i++) pin.setCharAt(i, 0);
    if (!ok) { sendSimple(r, 400, "error", "The PIN must be 4-8 digits."); return; }
    sendSimple(r, 200, "ok", "changed");
  });

  Serial.println("[WEB] Wi-Fi settings API ready (admin PIN required): /settings.html");
}

#endif  // WIFI_SETTINGS_WEB_H
