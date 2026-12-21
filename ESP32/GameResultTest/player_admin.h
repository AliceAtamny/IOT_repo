#pragma once
#include "player_store.h"
#include "admin_auth.h"

namespace players {
struct Scan {
  uint32_t token,since;
  char card[15],target[23],actor[129];
  bool duplicate;
};
static Scan scan{};
inline bool capture(const char *uid) {
  if (!scan.token) return false;
  if (!*scan.card && validCard(uid)) {
    scan.duplicate=cache.dir.owner(uid)>=0;
    if (!scan.duplicate) strcpy(scan.card,uid);
  }
  return true;
}
inline bool ownsScan(const char *actor,uint32_t token) {
  return token && scan.token==token && !strcmp(actor,scan.actor);
}
inline void expire(bool available) {
  if (scan.token && (!available || millis()-scan.since>=45000)) scan={};
}
/* A chip tapped before a game that belongs to no player. The website offers it
 * to a signed-in facilitator or admin (cloud_commands.h); nobody can register
 * it at the console. Kept for 5 minutes, as in the Firebase rules. */
struct Unknown { char card[15]; uint32_t since,taps; };
static Unknown unknown{};
inline void noteUnknown(const char *uid) {
  if (!storageOk || cache.conflict || !validCard(uid) || cache.dir.owner(uid)>=0) return;
  strcpy(unknown.card,uid);
  unknown.since=millis();
  ++unknown.taps;
}
inline void expireUnknown(bool idle) {
  if (*unknown.card && (!idle || scan.token || millis()-unknown.since>=300000 ||
      cache.dir.owner(unknown.card)>=0)) *unknown.card=0;
}
#ifndef PLAYER_STORE_HOST_TEST
inline void scanner(JsonDocument &req,JsonObject d,bool idle) {
  const char *op=req["op"] | "", *actor=req["actor"] | "", *role=req["role"] | "";
  uint32_t token=req["token"] | 0U;
  const char *target=req["id"] | "";
  bool mine=ownsScan(actor,token);
  if (!strcmp(op,"cancelScan") && mine) { scan={}; d["ok"]=true; return; }
  if (!idle || !token || !reader || !storageOk || cache.conflict) {
    d["error"]="Check IDLE, storage and reader"; return;
  }
  if (!strcmp(op,"scanStatus") && mine && grants::controls(actor,role,req["scope"],scan.target)) {
    d["card"]=(const char*)scan.card;
    d["duplicate"]=scan.duplicate;
  } else if (!strcmp(op,"scan") && grants::controls(actor,role,req["scope"],target)
             && (!*target || cache.dir.find(target)>=0)) {
    if (scan.token && strcmp(actor,scan.actor)) { d["error"]="Scanner busy"; return; }
    scan={};
    scan.token=token;
    scan.since=millis();
    strlcpy(scan.actor,actor,sizeof(scan.actor));
    strlcpy(scan.target,target,sizeof(scan.target));
    d["ok"]=true;
  } else d["error"]="Scan expired or denied";
}
#endif
}
