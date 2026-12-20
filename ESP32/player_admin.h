#pragma once
#include "player_store.h"
#ifndef PLAYER_STORE_HOST_TEST
#include "wifi_settings_web.h"
#endif

namespace players {
struct Request {
  char op[10], id[23], name[19];
  uint32_t version, token, ticket;
  int level;
};
struct Scan {
  uint32_t token, since;
  char card[15], target[23];
  bool duplicate;
};
static Scan scan{};
static const char *apply(const Request &r) {
  if (!strcmp(r.op,"cancel")) {
    if (scan.token==r.token) scan={};
    return nullptr;
  }
  if (!storageOk) return "Storage unavailable";
  if (!idle) return "Reset game to IDLE first";
  if (r.version!=generation) return "Directory changed. Reload players";
  if (uploading) return "Sync in progress. Retry shortly";
  static Cache candidate; // loop task only, keep the snapshot off the stack
  candidate=cache;
  if (cache.conflict) {
    if (!remoteReady) return "Reconnect to resolve conflict";
    if (!strcmp(r.op,"cloud")) candidate={remote,false,false};
    else if (!strcmp(r.op,"local")) {
      candidate.dir.revision=remoteRev;
      candidate.conflict=false;
      candidate.dirty=true;
    } else return "Resolve directory conflict first";
  } else {
    if (!strcmp(r.op,"scan")) {
      if (!reader) return "PN532 unavailable";
      if (!r.token || (scan.token && scan.token!=r.token)) return "Scanner busy. Retry in 45 seconds";
      scan={r.token,millis(),{},{},false};
      strcpy(scan.target,r.id);
      return nullptr;
    }
    if (r.token && (r.token!=scan.token || strcmp(scan.target,r.id) || !*scan.card)) return "Scan required or expired";
    char id[23];
    snprintf(id,sizeof(id),"P-%08X%08X%04X",unsigned(esp_random()),unsigned(esp_random()),unsigned(esp_random()&65535));
    const char *err=edit(candidate.dir,r.op,r.id,r.name,r.level,r.token ? scan.card : "",id);
    if (err) return err;
    candidate.dirty=true;
  }
  if (!commit(candidate)) return "Storage full. Changes not saved";
  scan={};
  remoteReady=false;
  return nullptr;
}
inline bool capture(const char *uid) {
  if (!scan.token) return false;
  if (!*scan.card && validCard(uid)) {
    scan.duplicate=cache.dir.owner(uid)>=0;
    if (!scan.duplicate) strcpy(scan.card,uid);
  }
  return true;
}
inline const char *scanText() {
  if (!scan.token) return "Scan expired";
  if (*scan.card) return "Card captured. Confirm to save";
  return scan.duplicate ? "Already assigned. Scan another card" : "Tap a card on the PN532";
}

#ifndef PLAYER_STORE_HOST_TEST
// AsyncTCP only posts commands and reads a snapshot. The loop owns NVS and scan state.
struct Snapshot {
  Directory dir;
  uint32_t version, ticket;
  Scan scan;
  const char *error, *sync;
  bool conflict;
};
static Snapshot view{};
static Request pending{};
static portMUX_TYPE guard=portMUX_INITIALIZER_UNLOCKED;
inline void process(bool isIdle) {
  idle=isIdle;
  if (scan.token && (!idle || millis()-scan.since>=45000)) scan={};
  portENTER_CRITICAL(&guard);
  Request r=pending;
  portEXIT_CRITICAL(&guard);
  const char *err=r.ticket ? apply(r) : nullptr;
  const char *syncStatus=summary();
  if (view.version==generation && !r.ticket && view.sync==syncStatus &&
      view.scan.token==scan.token && view.scan.duplicate==scan.duplicate && !strcmp(view.scan.card,scan.card)) return;
  portENTER_CRITICAL(&guard);
  if (r.ticket) {
    view.ticket=r.ticket;
    view.error=err;
    pending={};
  }
  view.dir=cache.dir;
  view.version=generation;
  view.sync=syncStatus;
  view.conflict=cache.conflict;
  view.scan=scan;
  portEXIT_CRITICAL(&guard);
}
inline void startWeb() {
  using namespace wifi_web_detail;
  getWebServer().on("/api/players",HTTP_GET,[](AsyncWebServerRequest *r) {
    if (!authorized(r)) return;
    portENTER_CRITICAL(&guard);
    Snapshot s=view;
    portEXIT_CRITICAL(&guard);
    JsonDocument d;
    d["version"]=s.version;
    d["ticket"]=s.ticket;
    d["error"]=s.error ? s.error : "";
    d["sync"]=s.sync;
    d["conflict"]=s.conflict;
    const AsyncWebParameter *token=r->getParam("token");
    d["mine"]=token && s.scan.token && token->value()==String(s.scan.token);
    d["captured"]=bool(*s.scan.card);
    d["duplicate"]=s.scan.duplicate;
    JsonArray list=d["players"].to<JsonArray>();
    for (int i=0;i<s.dir.count;i++) {
      const Profile &p=s.dir.rows[i];
      JsonObject o=list.add<JsonObject>();
      o["id"]=p.id; o["name"]=p.name; o["level"]=p.level;
      o["active"]=bool(p.active); o["assigned"]=bool(*p.card);
    }
    sendJson(r,200,d);
  });
  getWebServer().on("/api/players",HTTP_POST,[](AsyncWebServerRequest *r) {
    if (!authorized(r)) return;
    Request q{};
    String op=formValue(r,"op"), id=formValue(r,"id"), name=formValue(r,"name");
    String level=formValue(r,"level"), version=formValue(r,"version"), token=formValue(r,"token");
    if (op.length()!=strlen(op.c_str()) || id.length()!=strlen(id.c_str()) ||
        op.length()>=sizeof(q.op) || id.length()>=sizeof(q.id) || name.length()>=sizeof(q.name) ||
        name.length()!=strlen(name.c_str()) || level.length()!=1 || !isdigit(level[0]) ||
        version.length()>10 || token.length()>10 || !version.length() ||
        strspn(version.c_str(),"0123456789")!=version.length() ||
        strspn(token.c_str(),"0123456789")!=token.length()) {
      sendSimple(r,400,"error","Invalid request or name too long"); return;
    }
    strcpy(q.op,op.c_str()); strcpy(q.id,id.c_str()); strcpy(q.name,name.c_str());
    q.level=level[0]-'0';
    q.version=strtoul(version.c_str(),nullptr,10);
    q.token=strtoul(token.c_str(),nullptr,10);
    q.ticket=esp_random() | 1;
    portENTER_CRITICAL(&guard);
    bool busy=pending.ticket;
    if (!busy) pending=q;
    portEXIT_CRITICAL(&guard);
    if (busy) { sendSimple(r,409,"error","Busy. Retry"); return; }
    JsonDocument d; d["ticket"]=q.ticket;
    sendJson(r,202,d);
  });
}
#endif
}
