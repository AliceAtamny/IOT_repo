/* =====================================================================
 * offline_mode.h · IoT Escape Box console · local dashboard while offline
 * Group 6 · used by gateway_commands.h (ESCAPE_GATEWAY builds)
 *
 * NORMAL OPERATION: nothing here runs. The console has no listener; browsers
 * reach it only through the gateway (secure_link.h).
 *
 * OFFLINE MODE starts when the gateway has been unreachable for 30 s (Wi-Fi
 * lost, or Wi-Fi without internet):
 *   - access point "EscapeBox-Offline" (WPA2, new random password each time)
 *   - the dashboard (index.html, script.js, style.css from flash) and a local
 *     WebSocket ws://192.168.4.1/ws with the same protocol v1.1 messages
 *     (state / event / ack / command), so the game can be watched and
 *     controlled locally
 *   - served ONLY to devices on that access point, never on the router side
 * It ends when the gateway has been back for 10 s and no game is running
 * (a game that is being played locally is never cut off). Pending results
 * are uploaded by game_results.h once Firebase is reachable again.
 *
 * AUTHENTICATION (no accounts are reachable offline): physical presence.
 * Holding the console's BOOT button shows the access point password and a
 * 6-digit access code (offline_screen.h), new each time offline mode starts.
 * A browser must send {"type":"auth","code":"123456"} first; until then it
 * gets nothing. 5 wrong codes lock local access for 60 s (doubling, max
 * 15 min). At most 3 devices on the access point, 2 dashboards.
 * ESP-NOW keeps working: the access point stays on the radio's channel.
 * ===================================================================== */
#ifndef OFFLINE_MODE_H
#define OFFLINE_MODE_H

#include <ESPAsyncWebServer.h>
#include <ArduinoJson.h>
#include <esp_random.h>
#include "website_data.h"
#include "wifi_manager.h"

#ifndef OFFLINE_ENTER_MS
#define OFFLINE_ENTER_MS 30000        // gateway unreachable this long -> offline mode
#endif
#ifndef OFFLINE_LEAVE_MS
#define OFFLINE_LEAVE_MS 10000        // gateway back this long (and no game) -> normal mode
#endif
#ifndef OFFLINE_ORIGIN
#ifdef ADMIN_ORIGIN
#define OFFLINE_ORIGIN ADMIN_ORIGIN
#else
#define OFFLINE_ORIGIN ""
#endif
#endif

namespace offline {
constexpr uint32_t LOCAL_FLAG = 0x80000000u;   // WsCommand.clientId of a local dashboard
constexpr uint8_t MAX_DASHBOARDS = 2;

enum class In : uint8_t { CONNECT, AUTH, COMMAND, BAD, GONE };
struct Inbox { In kind; uint32_t client; int32_t id; WsCmd cmd; char code[8]; };

struct State {
  bool active = false, serverUp = false;
  uint32_t gatewayDownSince = 0, gatewayUpSince = 0;
  char code[7] = "";
  uint32_t authed[MAX_DASHBOARDS] = {0, 0};
  uint32_t pendingAuth[4] = {0, 0, 0, 0}, pendingSince[4] = {0, 0, 0, 0};
  uint8_t failures = 0; uint32_t lockedUntil = 0, lockMs = 60000;
  bool hasCmd = false; WsCommand cmd{};
  uint32_t lastStateMs = 0;
  QueueHandle_t inbox = nullptr;
  AsyncWebServer *server = nullptr;
  AsyncWebSocket *ws = nullptr;
};
inline State &st() { static State x; return x; }

inline bool viaAccessPoint(AsyncClient *c) { return c && c->localIP() == WiFi.softAPIP(); }
inline bool isAuthed(uint32_t id) { for (uint32_t a : st().authed) if (a == id) return true; return false; }
inline uint32_t lockedSeconds() { const int32_t l = (int32_t)(st().lockedUntil - millis()); return l > 0 ? (l + 999) / 1000 : 0; }

inline void push(const Inbox &m) { if (st().inbox) xQueueSend(st().inbox, &m, 0); }

inline void sendTo(uint32_t client, JsonDocument &d) {
  if (!st().ws) return;
  char buf[512];
  const size_t n = serializeJson(d, buf, sizeof(buf));
  if (n && n < sizeof(buf)) st().ws->text(client, buf, n);
}
inline void sendAll(JsonDocument &d) {
  for (uint32_t a : st().authed) if (a) sendTo(a, d);
}
inline void drop(uint32_t client, uint16_t code, const char *why) {
  if (st().ws) { if (AsyncWebSocketClient *c = st().ws->client(client)) c->close(code, why); }
  for (uint32_t &a : st().authed) if (a == client) a = 0;
}

/* ---- AsyncTCP task: parse only, never touch the game ---- */
inline void onWs(AsyncWebSocket *, AsyncWebSocketClient *c, AwsEventType t, void *arg, uint8_t *data, size_t len) {
  Inbox m{}; m.client = c->id();
  if (t == WS_EVT_CONNECT) {
    if (!st().active || !viaAccessPoint(c->client())) { c->close(4403, "local access only while offline"); return; }
    m.kind = In::CONNECT; push(m);
  } else if (t == WS_EVT_DISCONNECT) {
    m.kind = In::GONE; push(m);
  } else if (t == WS_EVT_DATA) {
    AwsFrameInfo *info = (AwsFrameInfo *)arg;
    m.kind = In::BAD;
    if (info->final && info->index == 0 && info->len == len && info->opcode == WS_TEXT && len < 200) {
      JsonDocument d;
      if (!deserializeJson(d, (const char *)data, len)) {
        const char *type = d["type"] | "";
        if (!strcmp(type, "auth")) { m.kind = In::AUTH; strlcpy(m.code, d["code"] | "", sizeof(m.code)); }
        else if (!strcmp(type, "command") && ws_link_detail::parseCmd(d["cmd"] | "", m.cmd) && d["id"].is<int32_t>()) {
          m.kind = In::COMMAND; m.id = d["id"].as<int32_t>();
        }
      }
    }
    memset(data, 0, len);
    push(m);
  }
}

inline void sendAsset(AsyncWebServerRequest *r, size_t i) {
  if (!st().active || !viaAccessPoint(r->client())) { r->send(403, "text/plain", "Local access only in offline mode, on the EscapeBox-Offline Wi-Fi."); return; }
  const WebAsset &a = WEB_ASSETS[i];
  AsyncWebServerResponse *res = r->beginResponse(200, a.mime, a.data, a.length);
  res->addHeader("Content-Encoding", "gzip");
  res->addHeader("Cache-Control", "no-store");
  res->addHeader("X-Content-Type-Options", "nosniff");
  r->send(res);
}

inline void startServer() {
  State &x = st();
  if (!x.server) {
    x.inbox = xQueueCreate(12, sizeof(Inbox));
    x.server = new AsyncWebServer(80);
    x.ws = new AsyncWebSocket("/ws");
    x.ws->onEvent(onWs);
    x.server->addHandler(x.ws);
    for (size_t i = 0; i < WEB_ASSET_COUNT; i++) {           // only the dashboard itself
      const char *p = WEB_ASSETS[i].path;
      if (strcmp(p, "/index.html") && strcmp(p, "/script.js") && strcmp(p, "/style.css")) continue;
      x.server->on(p, HTTP_GET, [i](AsyncWebServerRequest *r) { sendAsset(r, i); });
    }
    x.server->on("/", HTTP_GET, [](AsyncWebServerRequest *r) { sendAsset(r, WEB_INDEX); });
    x.server->onNotFound([](AsyncWebServerRequest *r) { r->send(404, "text/plain", "Not available offline"); });
  }
  x.server->begin();
  x.serverUp = true;
}
inline void stopServer() {
  State &x = st();
  if (!x.serverUp) return;
  x.ws->closeAll(4000, "online again");
  x.server->end();
  x.serverUp = false;
}

inline void enter() {
  State &x = st();
  x.active = true;
  snprintf(x.code, sizeof(x.code), "%06lu", (unsigned long)(esp_random() % 1000000UL));
  memset(x.authed, 0, sizeof(x.authed)); memset(x.pendingAuth, 0, sizeof(x.pendingAuth));
  x.failures = 0;
  wifiRequestFallbackAp(true);
  startServer();
  Serial.println("[OFFLINE] gateway unreachable: offline mode on. Local dashboard on Wi-Fi " WIFI_FALLBACK_SSID
                 " at http://192.168.4.1/ (password and access code: hold BOOT 3 s)");
}
inline void leave() {
  State &x = st();
  JsonDocument d; d["type"] = "offline"; d["ended"] = true; d["origin"] = OFFLINE_ORIGIN;
  sendAll(d);
  stopServer();
  wifiRequestFallbackAp(false);
  x.active = false; x.hasCmd = false;
  memset(x.code, 0, sizeof(x.code)); memset(x.authed, 0, sizeof(x.authed));
  Serial.println("[OFFLINE] gateway reachable again: offline mode off, local dashboard closed");
}

inline bool checkCode(const char *c) {
  const char *k = st().code;
  uint8_t diff = strlen(c) != 6;
  for (int i = 0; i < 6; i++) diff |= (uint8_t)(k[i] ^ (c[i] ? c[i] : 0));
  return !diff;
}
}  // namespace offline

/* ---------- used by gateway_commands.h and the game ---------- */

/** True while the local dashboard / offline access point is on. */
inline bool offlineActive() { return offline::st().active; }
/** The access code, for the console's OWN SCREEN only (offline_screen.h). */
inline const char *offlineAccessCode() { return offline::st().active ? offline::st().code : ""; }
inline uint8_t offlineDashboards() { uint8_t n = 0; for (uint32_t a : offline::st().authed) if (a) n++; return n; }

inline void offlineSendState(const ConsoleState &s) {
  if (!offline::st().active || !offlineDashboards()) return;
  JsonDocument d;
  ws_link_detail::fillState(d, s);
  offline::sendAll(d);
  offline::st().lastStateMs = millis();
}
inline void offlineSendEvent(const char *event, const char *key, const char *value) {
  if (!offline::st().active || !offlineDashboards()) return;
  JsonDocument d; d["type"] = "event"; d["event"] = event;
  if (key && value) d[key] = value;
  offline::sendAll(d);
}
/** Ack for a command that came from a local dashboard (clientId has LOCAL_FLAG). */
inline void offlineSendAck(const WsCommand &c, const char *reason) {
  JsonDocument d;
  d["type"] = "ack"; d["id"] = c.id; d["cmd"] = wsCmdName(c.cmd); d["ok"] = reason == nullptr;
  if (reason) d["reason"] = reason;
  offline::sendTo(c.clientId & ~offline::LOCAL_FLAG, d);
}
inline bool offlineNextCommand(WsCommand &out) {
  offline::State &x = offline::st();
  if (!x.hasCmd) return false;
  x.hasCmd = false;
  out = x.cmd;
  return true;
}

/** Call every loop() with whether the gateway is open and a game is being played. */
inline void offlineLoop(const ConsoleState &s, bool gatewayOpen, bool gameActive) {
  using namespace offline;
  State &x = st();
  const uint32_t now = millis();
  if (gatewayOpen) { x.gatewayDownSince = 0; if (!x.gatewayUpSince) x.gatewayUpSince = now; }
  else { x.gatewayUpSince = 0; if (!x.gatewayDownSince) x.gatewayDownSince = now; }

  if (!x.active && !gatewayOpen && now - x.gatewayDownSince >= OFFLINE_ENTER_MS) enter();
  if (x.active && gatewayOpen && !gameActive && now - x.gatewayUpSince >= OFFLINE_LEAVE_MS) leave();
  if (!x.active || !x.inbox) return;

  Inbox m;
  while (xQueueReceive(x.inbox, &m, 0) == pdTRUE) {
    switch (m.kind) {
      case In::CONNECT:
        for (uint8_t i = 0; i < 4; i++) if (!x.pendingAuth[i]) { x.pendingAuth[i] = m.client; x.pendingSince[i] = now; break; }
        break;
      case In::GONE:
        for (uint32_t &a : x.authed) if (a == m.client) a = 0;
        for (uint32_t &p : x.pendingAuth) if (p == m.client) p = 0;
        break;
      case In::AUTH: {
        for (uint32_t &p : x.pendingAuth) if (p == m.client) p = 0;
        JsonDocument d; d["type"] = "auth";
        if (lockedSeconds()) { d["ok"] = false; d["reason"] = "LOCKED"; d["retryIn"] = lockedSeconds(); sendTo(m.client, d); drop(m.client, 4429, "locked"); break; }
        if (!checkCode(m.code)) {
          if (++x.failures >= 5) { x.failures = 0; x.lockedUntil = now + x.lockMs; x.lockMs = min<uint32_t>(x.lockMs * 2, 900000); }
          d["ok"] = false; d["reason"] = "WRONG_CODE"; sendTo(m.client, d); drop(m.client, 4401, "wrong code");
          Serial.println("[OFFLINE] wrong access code from a local dashboard");
          break;
        }
        int slot = -1;
        for (int i = 0; i < MAX_DASHBOARDS; i++) if (!x.authed[i] || x.authed[i] == m.client) { slot = i; break; }
        if (slot < 0) { d["ok"] = false; d["reason"] = "FULL"; sendTo(m.client, d); drop(m.client, 4409, "full"); break; }
        x.failures = 0; x.lockMs = 60000;
        x.authed[slot] = m.client;
        d["ok"] = true; sendTo(m.client, d);
        JsonDocument st2; ws_link_detail::fillState(st2, s); sendTo(m.client, st2);   // §6 a: state at once
        Serial.printf("[OFFLINE] local dashboard #%u signed in\n", (unsigned)m.client);
        break;
      }
      case In::COMMAND:
        if (!isAuthed(m.client)) { drop(m.client, 4401, "sign in first"); break; }
        x.cmd = WsCommand{}; x.cmd.clientId = m.client | LOCAL_FLAG; x.cmd.id = m.id; x.cmd.cmd = m.cmd; x.cmd.rxUs = PERF_NOW();
        x.hasCmd = true;
        break;
      case In::BAD:
        if (!isAuthed(m.client)) drop(m.client, 4401, "sign in first");
        break;
    }
  }
  for (uint8_t i = 0; i < 4; i++)                                    // 15 s to send the code
    if (x.pendingAuth[i] && now - x.pendingSince[i] > 15000) { drop(x.pendingAuth[i], 4401, "no code"); x.pendingAuth[i] = 0; }
  static uint32_t lastCleanup = 0;
  if (x.ws && now - lastCleanup >= 1000) { lastCleanup = now; x.ws->cleanupClients(); }
  const uint32_t period = s.state == GameState::RUNNING ? WS_STATE_RUNNING_MS : WS_STATE_IDLE_MS;
  if (now - x.lastStateMs >= period) offlineSendState(s);
}

#endif  // OFFLINE_MODE_H
