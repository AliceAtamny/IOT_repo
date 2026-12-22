#pragma once
#include "secure_link.h"
#include "player_admin.h"
#include "wifi_settings_web.h"
inline bool offlineAuditEmit(JsonDocument &d) { return gateway::emit(d); }   // offline events -> gateway -> /audit
#include "offline_mode.h"      // local dashboard, only while the gateway is unreachable

namespace gateway {
static uint32_t lastSeq=0, sentAt=0;
static ConsoleState const *current=nullptr;
static WsCommand authorized{};
static bool available=false;
inline void outgoingGame(JsonDocument &d) {
  if (!current) return;
  d["scope"]=(const char*)current->playerId;
  emit(d);
}
}
inline void wsSendAck(const WsCommand &c,const char *reason=nullptr) {
  if (c.clientId & offline::LOCAL_FLAG) { offlineSendAck(c,reason); PERF_RECORD_SINCE(PERF_WS_CMD_RX_TO_ACK,c.rxUs); return; }
  JsonDocument d;
  d["type"]="ack"; d["id"]=c.id; d["route"]=c.clientId;
  d["cmd"]=wsCmdName(c.cmd); d["ok"]=reason==nullptr;
  if (reason) d["reason"]=reason;
  gateway::outgoingGame(d);
  PERF_RECORD_SINCE(PERF_WS_CMD_RX_TO_ACK,c.rxUs);
}
inline void wsSendEvent(const char *event,const char *key=nullptr,const char *value=nullptr) {
  offlineSendEvent(event,key,value);
  JsonDocument d;
  d["type"]="event"; d["event"]=event;
  if (key && value) d[key]=value;
  gateway::outgoingGame(d);
}
inline void wsSendState(const ConsoleState &s) {
  offlineSendState(s);
  if (!gateway::open()) return;
  JsonDocument d;
  ws_link_detail::fillState(d,s);
  d["revision"]=players::cache.dir.revision;
  d["settingsVersion"]=players::settings.version;
  if (gateway::emit(d)) gateway::sentAt=millis();
}
namespace gateway {
inline void handle(JsonDocument &d,const ConsoleState &s) {
  const char *kind=d["type"] | "";
  if (!strcmp(kind,"touchResult")) { panel::deliver(d); return; }
  if (!strcmp(kind,"auditSaved")) { offlineAuditSaved(d["n"] | 0U); return; }
  if (!strcmp(kind,"lock")) { panel::invalidate(); return; }
  if (!grants::sequence(d["seq"] | 0U,lastSeq)) return;
  if (!strcmp(kind,"refresh")) { players::refresh(); return; }
  const char *role=d["role"] | "", *actor=d["actor"] | "";
  if (!*actor || strlen(actor)>128) return;
  if (!strcmp(kind,"request")) {
    JsonDocument reply;
    reply["type"]="reply"; reply["seq"]=lastSeq;
    JsonObject body=reply["body"].to<JsonObject>();
    const char *op=d["op"] | "";
    if (!strncmp(op,"wifi",4)) {
      if (!grants::role(role,"admin")) body["error"]="Admin required";
      else if (s.state!=GameState::IDLE && s.state!=GameState::ENDED &&
               strcmp(op,"wifiStatus") && strcmp(op,"wifiNetworks")) body["error"]="Finish game first";
      else wifiAction(d,body);
    } else players::scanner(d,body,s.state==GameState::IDLE);
    emit(reply);
  } else if (!strcmp(kind,"command")) {
    WsCommand c{};
    if (!ws_link_detail::parseCmd(d["cmd"] | "",c.cmd)) return;
    c.id=d["id"] | -1; c.clientId=d["route"] | 0U; c.rxUs=PERF_NOW();
    const bool idleOrEnded=s.state==GameState::IDLE || s.state==GameState::ENDED;
    const bool resetIdle=c.cmd==WsCmd::RESET && d["anyScope"]==true && grants::resetsIdle(actor,role,idleOrEnded);
    const int level=d["level"] | 0;
    const bool levelOk=c.cmd==WsCmd::LEVEL && grants::setsLevel(actor,role,level);
    if (levelOk) c.level=(uint8_t)level;
    // Like LEVEL: any facilitator may choose the next game's time, only while IDLE.
    const bool timeOk=c.cmd==WsCmd::SET_TIME && d["anyScope"]==true && grants::resetsIdle(actor,role,s.state==GameState::IDLE);
    c.seconds=d["seconds"] | (uint16_t)0;
    if (!c.clientId || c.id<0 || !(resetIdle || levelOk || timeOk || grants::controls(actor,role,d["scope"],s.playerId)) ||
        strcmp(d["session"] | "",s.sessionId) ||
        (c.cmd==WsCmd::RESET && d["confirm"]!=true) ||
        (c.cmd==WsCmd::START && (!players::storageOk || players::cache.conflict ||
          d["revision"]!=players::cache.dir.revision || d["settingsVersion"]!=players::settings.version))) {
      wsSendAck(c,"ACCESS_DENIED"); return;
    }
    authorized=c; available=true;
  }
}
}
inline bool startWebSocket() {return gateway::begin();}
inline size_t wsClientCount() {return gateway::open()?1:0;}
inline void gatewayLoop(const ConsoleState &s) {
  using namespace gateway;
  current=&s;
  available=false;
  updateToken();
  uint32_t epoch=connected.load();
  if (active!=epoch) {
    panel::invalidate();
    panel::locked=false;
    active=epoch; lastSeq=0;
    players::scan={};
    if (open()) {players::refresh(); wsSendState(s);}
  }
  players::expire(open() && s.state==GameState::IDLE);
  if (open()) offlineAuditUpload();                  // events from offline mode -> /audit
  if (panel::busy() && millis()-panel::since>20000) {panel::invalidate(); resetLink.store(true);}
  Frame *f=nullptr;
  if (incoming && xQueueReceive(incoming,&f,0)==pdTRUE) {
    if (open() && active==f->epoch && millis()-f->created<4000) {
      JsonDocument d;
      if (!deserializeJson(d,(const char*)f->text,f->len)) handle(d,s);
    }
    destroy(f);
  }
}
inline bool wsNextCommand(WsCommand &out,const ConsoleState &) {
  if (offlineNextCommand(out)) return true;          // local dashboard (offline mode only)
  if (!gateway::available || !gateway::open()) return false;
  gateway::available=false;
  out=gateway::authorized;
  return true;
}
inline void webSocketLoop(const ConsoleState &s) {
  if (millis()-gateway::sentAt>=(s.state==GameState::RUNNING ? WS_STATE_RUNNING_MS : WS_STATE_IDLE_MS)) wsSendState(s);
}
