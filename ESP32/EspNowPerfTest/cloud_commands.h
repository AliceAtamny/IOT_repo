#pragma once
/* =====================================================================
 * cloud_commands.h · IoT Escape Box console · commands through Firebase
 * Group 6 · used by ws_link.h when ESCAPE_CLOUD is defined
 *
 * The website runs on Firebase Hosting and works whenever the console and the
 * internet are up; no laptop or gateway is involved. Browser and console only
 * meet in the Realtime Database:
 *
 *   /console/inbox/<pushId>   browser -> console. Firebase rules let only a
 *                             signed-in facilitator or admin add an entry, and
 *                             stamp it with their uid, role and the server time.
 *                             The console deletes each entry after reading it.
 *   /console/outbox/<pushId>  console -> that browser: the ack or reply.
 *   /console/state            console -> all signed-in staff: the protocol v1.1
 *                             `state`, plus revision, settingsVersion, the last
 *                             event and updatedAt (server time).
 *   /console/scan             console -> staff: the card read for a new player,
 *                             asked for by an admin, or `unknown`: a chip
 *                             nobody owns, tapped before a game.
 *                             The rules accept a new card in /playerDirectory
 *                             only if it is this card (provenance).
 *
 * The console checks every command again (role, the identified player, the
 * session, RESET confirmation, directory and settings versions), as it does for
 * the gateway, and ignores entries older than 30 s, so a command queued while
 * the console was off never runs later.
 * When Firebase cannot be reached for 30 s, offline_mode.h takes over.
 * ===================================================================== */
#include <ArduinoJson.h>
#include "firebase_link.h"
#include "player_admin.h"
#include "wifi_settings_web.h"
#include "admin_auth.h"

inline bool offlineAuditEmit(JsonDocument &d);        // below; used by offline_mode.h
#include "offline_mode.h"                              // local dashboard while Firebase is unreachable

#ifndef CLOUD_POLL_RUNNING_MS
#define CLOUD_POLL_RUNNING_MS 700                      // inbox check during a game
#endif
#ifndef CLOUD_POLL_IDLE_MS
#define CLOUD_POLL_IDLE_MS 1500
#endif
#ifndef CLOUD_STATE_MIN_MS
#define CLOUD_STATE_MIN_MS 700                         // at most this often for a changed state
#endif
#ifndef CLOUD_HEARTBEAT_MS
#define CLOUD_HEARTBEAT_MS 5000                        // the website treats >15 s without state as "console offline"
#endif
#ifndef CLOUD_MAX_AGE_MS
#define CLOUD_MAX_AGE_MS 30000                         // older inbox entries are refused (EXPIRED)
#endif

namespace cloud {
constexpr uint32_t CLOUD_FLAG = 0x40000000u;           // WsCommand.clientId of a cloud command
constexpr uint8_t SLOTS = 8;

struct Slot { char key[32]; char by[129]; };
static Slot slots[SLOTS];
static uint8_t nextSlot = 0;
static WsCommand queue[SLOTS];
static uint8_t queued = 0;

static ConsoleState const *current = nullptr;
static JsonDocument patch;                             // paths -> values for the next update
static bool patchHas = false;
static String sending;                                 // an update in flight (resent on failure)
static bool busy = false;
static uint8_t auditInPatch = 0, auditSending = 0;
static bool stateDirty = true;
static uint32_t lastPoll = 0, lastState = 0, eventSeq = 0;
/* DEBUG_MODE timing (perf_metrics.h): the oldest command / input not yet confirmed
 * in RTDB, moved along with the update that carries it ("mark" -> "patch" -> "sending"). */
static int64_t perfAckMarkUs = 0, perfAckSendingUs = 0;
static int64_t perfInputMarkUs = 0, perfInputPatchUs = 0, perfInputSendingUs = 0;
inline void perfMarkInput(int64_t us) { if (us > 0 && !perfInputMarkUs) perfInputMarkUs = us; }
static char lastEvent[24] = "", lastEventKey[16] = "", lastEventValue[32] = "";
static char publishedScan[40] = "~";                   // what /console/scan holds ("~" = unknown)

inline bool online() { return firebaseConnected(); }
inline uint64_t nowMs() { return firebaseEpochMs(); }

inline void put(const String &path, JsonVariantConst value) {
  patch[path].set(value);
  patchHas = true;
}
inline void drop(const String &path) {
  patch[path] = nullptr;
  patchHas = true;
}
inline void serverTime(JsonObject o, const char *key) { o[key].to<JsonObject>()[".sv"] = "timestamp"; }

/* ---- acks and replies ---- */
inline void reply(const char *key, const char *by, JsonDocument &body) {
  body["by"] = by;
  serverTime(body.as<JsonObject>(), "at");
  put(String("console/outbox/") + key, body.as<JsonVariantConst>());
}
inline void ackFor(const char *key, const char *by, const char *cmd, int32_t id, const char *reason) {
  JsonDocument d;
  d["type"] = "ack"; d["cmd"] = cmd; d["id"] = id; d["ok"] = reason == nullptr;
  if (reason) d["reason"] = reason;
  reply(key, by, d);
}

/* ---- one inbox entry ---- */
inline void command(const char *key, JsonObjectConst e, const ConsoleState &s) {
  const char *by = e["by"] | "", *role = e["role"] | "", *name = e["cmd"] | "";
  const int32_t id = e["id"] | -1;
  WsCmd cmd;
  if (!ws_link_detail::parseCmd(name, cmd)) { ackFor(key, by, name, id, "UNKNOWN_COMMAND"); return; }
  const bool idleOrEnded = s.state == GameState::IDLE || s.state == GameState::ENDED;
  const bool resetIdle = cmd == WsCmd::RESET && grants::resetsIdle(by, role, idleOrEnded);
  const int level = e["level"] | 0;
  const bool levelOk = cmd == WsCmd::LEVEL && grants::setsLevel(by, role, level);
  // Like LEVEL: any facilitator may choose the next game's time, only while IDLE.
  const bool timeOk = cmd == WsCmd::SET_TIME && grants::resetsIdle(by, role, s.state == GameState::IDLE);
  const bool sameSession = !strcmp(e["session"] | "", s.sessionId);
  const bool syncOk = cmd != WsCmd::START ||
    (players::storageOk && !players::cache.conflict && e["revision"] == players::cache.dir.revision &&
     e["settingsVersion"] == players::settings.version);
  if (id < 0 || !(resetIdle || levelOk || timeOk || grants::controls(by, role, e["scope"] | "", s.playerId)) || !sameSession ||
      (cmd == WsCmd::RESET && e["confirm"] != true) || !syncOk) {
    ackFor(key, by, name, id, !syncOk ? "SYNC_REQUIRED" : "ACCESS_DENIED");
    return;
  }
  if (queued == SLOTS) { ackFor(key, by, name, id, "BUSY"); return; }
  const uint8_t slot = nextSlot++ % SLOTS;
  strlcpy(slots[slot].key, key, sizeof(slots[slot].key));
  strlcpy(slots[slot].by, by, sizeof(slots[slot].by));
  WsCommand c{};
  c.clientId = CLOUD_FLAG | slot; c.id = id; c.cmd = cmd; c.rxUs = PERF_NOW();
  c.level = levelOk ? (uint8_t)level : 0;
  c.seconds = e["seconds"] | (uint16_t)0;
  queue[queued++] = c;
}

inline void request(const char *key, JsonObjectConst e, const ConsoleState &s) {
  const char *by = e["by"] | "", *role = e["role"] | "", *op = e["op"] | "";
  JsonDocument req, body;
  req["op"] = op; req["actor"] = by; req["role"] = role;
  for (const char *k : {"ssid", "password", "confirm", "on", "id", "token", "scope"})
    if (!e[k].isNull()) req[k] = e[k];
  JsonObject out = body.to<JsonObject>();
  if (!strncmp(op, "wifi", 4)) {
    if (!grants::role(role, "admin")) out["error"] = "Admin required";
    else if (s.state != GameState::IDLE && s.state != GameState::ENDED &&
             strcmp(op, "wifiStatus") && strcmp(op, "wifiNetworks")) out["error"] = "Finish game first";
    else wifiAction(req, out);
  } else if (!strcmp(op, "scan") || !strcmp(op, "scanStatus") || !strcmp(op, "cancelScan")) {
    if (!grants::role(role, "admin")) out["error"] = "Admin required";
    else {
      players::scanner(req, out, s.state == GameState::IDLE);
      out.remove("card");                              // the card goes only to /console/scan
    }
  } else if (!strcmp(op, "refresh")) {                  // the website changed the directory or timers
    if (!grants::role(role, "admin") && !grants::role(role, "facilitator")) out["error"] = "Sign-in required";
    else { players::refresh(); out["ok"] = true; }
  } else out["error"] = "Unknown request";
  if (req["password"].is<const char *>()) req["password"] = "";   // drop the Wi-Fi password copy
  reply(key, by, body);
}

/* ---- inbox read: GET /console/inbox ---- */
inline void onInbox(bool ok, const String &payload) {
  busy = false;
  if (!ok || !current || payload == "null") return;
  JsonDocument doc;
  if (deserializeJson(doc, payload) || !doc.is<JsonObject>()) return;
  // Push IDs sort by creation time: handle the entries in that order.
  const char *keys[16]; uint8_t n = 0;
  for (JsonPairConst kv : doc.as<JsonObjectConst>()) if (n < 16) keys[n++] = kv.key().c_str();
  for (uint8_t i = 1; i < n; i++)
    for (uint8_t j = i; j > 0 && strcmp(keys[j - 1], keys[j]) > 0; j--) { const char *t = keys[j]; keys[j] = keys[j - 1]; keys[j - 1] = t; }
  const uint64_t now = nowMs();
  for (uint8_t i = 0; i < n; i++) {
    const char *key = keys[i];
    if (strlen(key) >= sizeof(Slot::key) || strspn(key, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_") != strlen(key)) continue;
    JsonObjectConst e = doc[key].as<JsonObjectConst>();
    drop(String("console/inbox/") + key);            // read once, never again
    const uint64_t at = e["at"] | 0ULL;
    if (!now || !at || at + CLOUD_MAX_AGE_MS < now || at > now + 60000) {
      ackFor(key, e["by"] | "", e["cmd"] | (e["op"] | ""), e["id"] | -1, "EXPIRED");
      continue;
    }
    const char *kind = e["kind"] | "";
    if (!strcmp(kind, "command")) command(key, e, *current);
    else if (!strcmp(kind, "request")) request(key, e, *current);
  }
  // Wipe secrets (Wi-Fi passwords) from the parsed copy.
  for (JsonPair kv : doc.as<JsonObject>()) {
    JsonVariant p = kv.value()["password"];
    if (p.is<const char *>()) p.set("");
  }
}

/* ---- the card captured for a new player, or a chip nobody owns ---- */
inline void publishScan() {
  char want[40];
  if (players::scan.token && *players::scan.card)
    snprintf(want, sizeof(want), "%s:%lu", players::scan.card, (unsigned long)players::scan.token);
  else if (players::scan.token && players::scan.duplicate) snprintf(want, sizeof(want), "dup:%lu", (unsigned long)players::scan.token);
  else if (*players::unknown.card) snprintf(want, sizeof(want), "new:%s:%lu", players::unknown.card, (unsigned long)players::unknown.taps);
  else strcpy(want, "");
  if (!strcmp(want, publishedScan)) return;
  strlcpy(publishedScan, want, sizeof(publishedScan));
  if (!*want) { drop("console/scan"); return; }
  JsonDocument d;
  if (players::scan.token) {
    d["token"] = players::scan.token;
    d["by"] = (const char *)players::scan.actor;
    d["duplicate"] = players::scan.duplicate;
    if (*players::scan.card) d["card"] = (const char *)players::scan.card;
  } else {
    d["unknown"] = true;
    d["card"] = (const char *)players::unknown.card;
  }
  serverTime(d.as<JsonObject>(), "at");
  put("console/scan", d.as<JsonVariantConst>());
}

inline void addState(const ConsoleState &s) {
  if (perfInputMarkUs && !perfInputPatchUs) perfInputPatchUs = perfInputMarkUs;   // this state carries it
  perfInputMarkUs = 0;
  JsonDocument d;
  ws_link_detail::fillState(d, s);
  d.remove("type");
  d["revision"] = players::cache.dir.revision;
  d["settingsVersion"] = players::settings.version;
  if (eventSeq) {
    JsonObject ev = d["lastEvent"].to<JsonObject>();
    ev["seq"] = eventSeq; ev["event"] = (const char *)lastEvent;
    if (*lastEventKey) ev[(const char *)lastEventKey] = (const char *)lastEventValue;
  }
  serverTime(d.as<JsonObject>(), "updatedAt");
  put("console/state", d.as<JsonVariantConst>());
  stateDirty = false;
  lastState = millis();
}

inline void onPatched(bool ok, const String &) {
  busy = false;
  if (!ok) return;                                     // `sending` stays: resent first next time
  sending = String();
#if DEBUG_MODE
  if (perfAckSendingUs) perfRecordSince(PERF_CLOUD_CMD_TO_ACK_SAVED, perfAckSendingUs);
  if (perfInputSendingUs) perfRecordSince(PERF_CLOUD_INPUT_TO_STATE_SAVED, perfInputSendingUs);
#endif
  perfAckSendingUs = perfInputSendingUs = 0;
  if (auditSending) { offlineAuditSaved(auditSending); auditSending = 0; }
}

inline void loop(const ConsoleState &s) {
  current = &s;
  players::expire(online() && s.state == GameState::IDLE);
  players::expireUnknown(s.state == GameState::IDLE);
  publishScan();
  if (busy || !firebaseCanSend()) return;
  const uint32_t now = millis();
  // 1. A failed update is resent before anything new.
  if (sending.length()) {
    if (firebaseUpdate("/", sending, onPatched)) busy = true;
    return;
  }
  // 2. State: when it changed (rate-limited), or as a heartbeat.
  const bool running = s.state == GameState::RUNNING;
  if ((stateDirty && now - lastState >= CLOUD_STATE_MIN_MS) || now - lastState >= CLOUD_HEARTBEAT_MS ||
      (running && now - lastState >= 1000)) addState(s);
  // 3. Acks, replies, deletions, state, scan and audit in one update.
  if (patchHas) {
    serializeJson(patch, sending);
    patch.clear(); patchHas = false;
    perfAckSendingUs = perfAckMarkUs; perfAckMarkUs = 0;
    perfInputSendingUs = perfInputPatchUs; perfInputPatchUs = 0;
    auditSending = auditInPatch; auditInPatch = 0;
    if (firebaseUpdate("/", sending, onPatched)) busy = true;
    return;
  }
  // 4. New commands.
  if (now - lastPoll >= (running ? CLOUD_POLL_RUNNING_MS : CLOUD_POLL_IDLE_MS)) {
    lastPoll = now;
    if (firebaseGet("/console/inbox", onInbox)) busy = true;
  }
}
}  // namespace cloud

/* ---------- the transport API used by the game (same as ws_link / gateway) ---------- */
inline bool offlineAuditEmit(JsonDocument &d) {
  const String uid = firebaseUid();
  if (!uid.length() || !cloud::online() || cloud::auditInPatch || cloud::auditSending) return false;
  uint8_t n = 0;
  for (JsonObjectConst e : d["entries"].as<JsonArrayConst>()) {
    JsonDocument a;
    a["uid"] = uid;
    a["op"] = String("offline.") + (e["kind"] | "event");
    a["target"] = e["cmd"] | "";
    a["status"] = (e["ok"] | true) ? "applied" : "denied";
    a["source"] = "offline";
    if (e["at"].is<uint64_t>()) a["eventAt"] = e["at"].as<uint64_t>();
    cloud::serverTime(a.as<JsonObject>(), "at");
    static uint32_t counter = 0;
    char key[40];
    snprintf(key, sizeof(key), "audit/D%08lX-%08lX-%08lu", (unsigned long)sessionInstallId(),
             (unsigned long)esp_random(), (unsigned long)++counter);
    cloud::put(key, a.as<JsonVariantConst>());
    n++;
  }
  cloud::auditInPatch = n;
  return n > 0;
}

inline void wsSendAck(const WsCommand &c, const char *reason = nullptr) {
  if (c.clientId & offline::LOCAL_FLAG) { offlineSendAck(c, reason); PERF_RECORD_SINCE(PERF_WS_CMD_RX_TO_ACK, c.rxUs); return; }
  if (!(c.clientId & cloud::CLOUD_FLAG)) return;
  const cloud::Slot &slot = cloud::slots[c.clientId & 0xFF];
  cloud::ackFor(slot.key, slot.by, wsCmdName(c.cmd), c.id, reason);
  PERF_RECORD_SINCE(PERF_WS_CMD_RX_TO_ACK, c.rxUs);
  if (c.rxUs > 0 && !cloud::perfAckMarkUs) cloud::perfAckMarkUs = c.rxUs;
}
inline void wsSendEvent(const char *event, const char *key = nullptr, const char *value = nullptr) {
  offlineSendEvent(event, key, value);
  if (!strcmp(event, "CARD_UNKNOWN")) key = value = nullptr;   // card numbers never leave the console
  cloud::eventSeq++;
  strlcpy(cloud::lastEvent, event, sizeof(cloud::lastEvent));
  strlcpy(cloud::lastEventKey, key && value ? key : "", sizeof(cloud::lastEventKey));
  strlcpy(cloud::lastEventValue, key && value ? value : "", sizeof(cloud::lastEventValue));
  cloud::stateDirty = true;
}
inline void wsSendState(const ConsoleState &s) {
  offlineSendState(s);
  cloud::current = &s;
  cloud::stateDirty = true;
}
/** Touchscreen settings (cloud_panel.h): an audit entry written by the console
 *  (device account). target = the admin's uid, so the website's audit log shows
 *  who changed the network on the console itself. */
inline void cloudTouchAudit(const char *op, const char *target, bool ok) {
  const String uid = firebaseUid();
  if (!uid.length()) return;
  JsonDocument a;
  a["uid"] = uid;
  a["op"] = op;
  a["target"] = target;
  a["status"] = ok ? "applied" : "denied";
  a["source"] = "touch";
  cloud::serverTime(a.as<JsonObject>(), "at");
  static uint32_t counter = 0;
  char key[48];
  snprintf(key, sizeof(key), "audit/T%08lX-%08lX-%08lu", (unsigned long)sessionInstallId(),
           (unsigned long)esp_random(), (unsigned long)++counter);
  cloud::put(key, a.as<JsonVariantConst>());
}

inline bool wsNextCommand(WsCommand &out, const ConsoleState &) {
  if (offlineNextCommand(out)) return true;            // local dashboard (offline mode only)
  if (!cloud::queued) return false;
  out = cloud::queue[0];
  for (uint8_t i = 1; i < cloud::queued; i++) cloud::queue[i - 1] = cloud::queue[i];
  cloud::queued--;
  return true;
}
inline bool startWebSocket() { return true; }
inline size_t wsClientCount() { return offlineDashboards(); }
inline void webSocketLoop(const ConsoleState &s) { cloud::loop(s); }
/** True while the console can reach Firebase (website commands work). */
inline bool cloudOnline() { return cloud::online(); }
