#pragma once
#include "player_model.h"
#ifndef PLAYER_STORE_HOST_TEST
#include "firebase_link.h"
#include <Preferences.h>
#endif

namespace players {
struct Cache {
  Directory dir;
  bool dirty, conflict;
};
static Cache cache{};
static Preferences flash;
static uint32_t generation, nextSync;
static bool storageOk, writing, uploading, reader, idle;
static const char *status="Offline cache";
static const char *path="/playerDirectory";
static Directory remote;
static uint32_t remoteRev;
static bool remoteReady;
static const char *summary() {
  if (!storageOk) return "Storage unavailable";
  if (cache.conflict) return remoteReady ? "Conflict: choose which copy to keep" : "Conflict: reconnect to resolve";
  if (!firebaseCanSend() && !firebaseConnected()) return cache.dirty ? "Offline. Changes saved locally" : "Offline cache";
  return cache.dirty ? "Local changes pending sync" : status;
}
inline void begin(bool nfc) {
  reader=nfc;
  generation=esp_random() | 1;
  storageOk=flash.begin("players",false);
  if (storageOk && flash.isKey("v1"))
    storageOk=flash.getBytesLength("v1")==sizeof(cache) &&
      flash.getBytes("v1",&cache,sizeof(cache))==sizeof(cache) && valid(cache.dir);
}
inline bool commit(const Cache &candidate,bool changed=true) {
  if (!storageOk || flash.putBytes("v1",&candidate,sizeof(candidate))!=sizeof(candidate)) {
    status="NVS write failed";
    return false;
  }
  cache=candidate;
  if (changed) ++generation;
  nextSync=0;
  return true;
}
inline bool decode(const String &body,Directory &out) {
  out={};
  if (body=="null") return true;
  JsonDocument doc;
  if (body.length()>6000 || deserializeJson(doc,body) ||
      !doc["revision"].is<uint32_t>() || !(out.revision=doc["revision"].as<uint32_t>())) return false;
  if (!doc["profiles"].isNull() && !doc["profiles"].is<JsonObject>()) return false;
  if (!doc["cards"].isNull() && !doc["cards"].is<JsonObject>()) return false;
  for (JsonPair item : doc["profiles"].as<JsonObject>()) {
    if (out.count==capacity) return false;
    Profile &p=out.rows[out.count++];
    JsonVariant v=item.value();
    if (strlcpy(p.id,item.key().c_str(),sizeof(p.id))>=sizeof(p.id) ||
        !v["name"].is<const char*>() || !v["active"].is<bool>() || !v["difficulty"].is<uint8_t>() ||
        strlcpy(p.name,v["name"].as<const char*>(),sizeof(p.name))>=sizeof(p.name)) return false;
    p.active=v["active"].as<bool>();
    p.level=v["difficulty"].as<uint8_t>();
  }
  for (JsonPair item : doc["cards"].as<JsonObject>()) {
    int i=out.find(item.value() | "");
    if (i<0 || *out.rows[i].card || !validCard(item.key().c_str())) return false;
    strcpy(out.rows[i].card,item.key().c_str());
  }
  return valid(out);
}
inline String encode(const Directory &d) {
  JsonDocument doc;
  doc["revision"]=d.revision+1;
  for (int i=0;i<d.count;i++) {
    const Profile &p=d.rows[i];
    JsonObject v=doc["profiles"][p.id].to<JsonObject>();
    v["name"]=p.name;
    v["difficulty"]=p.level;
    v["active"]=bool(p.active);
    if (*p.card) doc["cards"][p.card]=p.id;
  }
  String s;
  if (doc.overflowed()) return s;
  size_t expected=measureJson(doc);
  s.reserve(expected+1);
  if (serializeJson(doc,s)!=expected) return String();
  return s;
}
inline bool same(const Directory &a,const Directory &b) {
  if (a.count!=b.count) return false;
  for (int i=0;i<a.count;i++) {
    const Profile &p=a.rows[i];
    int j=b.find(p.id);
    if (j<0) return false;
    const Profile &q=b.rows[j];
    if (strcmp(p.name,q.name) || strcmp(p.card,q.card) || p.active!=q.active || p.level!=q.level) return false;
  }
  return true;
}
inline void received(bool ok,const String &body) {
  uploading=false;
  nextSync=millis()+10000;
  if (!ok || !decode(body,remote)) {
    status=ok ? "Invalid cloud directory" : "Cloud unavailable. Retrying";
    remoteReady=false;
    return;
  }
  if (cache.conflict && remoteReady && remoteRev!=remote.revision) ++generation;
  remoteRev=remote.revision;
  if (remoteRev<cache.dir.revision) { remoteReady=false; status="Cloud revision behind local"; return; }
  if (remoteRev==cache.dir.revision && cache.dirty && !cache.conflict) {
    nextSync=0;
    writing=true; // rules require exactly current revision + 1
    return;
  }
  if (remoteRev!=cache.dir.revision || !same(remote,cache.dir)) {
    if ((cache.dirty || remoteRev==cache.dir.revision) && !same(remote,cache.dir)) {
      if (!cache.conflict) {
        Cache candidate=cache;
        candidate.conflict=true;
        if (!commit(candidate)) storageOk=false;
      }
      remoteReady=true;
      return;
    }
    bool unchanged=!cache.conflict && same(remote,cache.dir);
    // Verification alone must not invalidate open forms or the identified player.
    if (!commit({remote,false,false},!unchanged)) return;
  }
  status="Synced";
  nextSync=millis()+30000;
}
inline void sent(bool ok,const String &) {
  // Read back even after a timeout. An acknowledged write can outlive the connection.
  uploading=false;
  nextSync=ok ? 0 : millis()+10000;
}
inline void sync() {
  if (!storageOk || !firebaseCanSend() || (nextSync && int32_t(millis()-nextSync)<0)) return;
  if (writing) {
    if (cache.dir.revision==UINT32_MAX) { status="Directory revision exhausted"; return; }
    String json=encode(cache.dir);
    if (json.length() && firebaseSetJson(path,json,sent)) { uploading=true; writing=false; }
    else nextSync=millis()+10000;
  } else firebaseGet(path,received);
}
}
