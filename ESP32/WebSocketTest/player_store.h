#pragma once
#include "player_model.h"
#ifndef PLAYER_STORE_HOST_TEST
#include "firebase_link.h"
#include <Preferences.h>
#endif

// One writer (the gateway). The device has read-only directory/settings rules.
// NVS retains identification and timer data only, never administrative grants.
namespace players {
struct Cache {
  Directory dir;
  bool dirty, conflict;
};
struct Settings {
  uint32_t version=0;
  uint16_t seconds[3]={600,480,360};   // level 1 Easy 7x7, 2 Medium 9x9, 3 Hard 11x11
};
static Cache cache{};
static Settings settings;
static Preferences flash;
static bool storageOk, reader, fetchSettings, refreshPending;
static uint32_t generation, nextSync;
static Directory remote;
static bool directoryConfirmed;

inline const Profile *identifyCard(const char *uid) {
  if (!storageOk || cache.dirty || cache.conflict || !validCard(uid)) return nullptr;
  return cache.dir.identify(uid);
}

// A cached card can start an offline game. Rewriting history also requires
// a successful directory read this boot and agreement with the recorded name.
inline const Profile *legacyOwner(const char *uid,const char *name) {
  if (!directoryConfirmed) return nullptr;
  const Profile *p=identifyCard(uid);
  const Profile *confirmed=remote.identify(uid);
  return p && confirmed && !strcmp(p->id,confirmed->id) &&
         !strcmp(name,confirmed->name) ? confirmed : nullptr;
}

inline bool validSettings(const Settings &s) {
  for (auto n:s.seconds) if (n<30 || n>3600) return false;
  return true;
}
inline void begin(bool nfc) {
  directoryConfirmed=false;
  reader=nfc;
  storageOk=flash.begin("players",false);
  if (!storageOk) return;
  if (flash.isKey("v1")) {
    storageOk=flash.getBytesLength("v1")==sizeof(cache) &&
      flash.getBytes("v1",&cache,sizeof(cache))==sizeof(cache) && valid(cache.dir);
    // Preserve any pre-upgrade edits for manual reconciliation. Never upload
    // an unverified local snapshot with the new device identity.
    if (storageOk && (cache.dirty || cache.conflict)) {
      if (!flash.isKey("legacy")) storageOk=flash.putBytes("legacy",&cache,sizeof(cache))==sizeof(cache);
      cache.conflict=true;
    }
  }
  if (flash.isKey("timers")) {
    Settings saved;
    if (flash.getBytes("timers",&saved,sizeof(saved))==sizeof(saved) && validSettings(saved)) settings=saved;
  }
}
inline void refresh() { directoryConfirmed=false; refreshPending=true; nextSync=0; }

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

inline void received(bool ok,const String &body) {
  fetchSettings=true;
  directoryConfirmed=false;
  if (!ok || !storageOk || !decode(body,remote) || remote.revision<cache.dir.revision) return;
  directoryConfirmed=true;
  if (remote.revision==cache.dir.revision && !cache.conflict) return;
  static Cache candidate;
  candidate={remote,false,false};
  ++generation;
  if (flash.putBytes("v1",&candidate,sizeof(candidate))==sizeof(candidate)) cache=candidate;
  else storageOk=false;
}
inline void receivedSettings(bool ok,const String &body) {
  if (!ok || body=="null") return;
  JsonDocument doc;
  if (deserializeJson(doc,body) || !doc["version"].is<uint32_t>()) return;
  Settings next;
  next.version=doc["version"].as<uint32_t>();
  if (next.version<=settings.version) return;
  const char *keys[]={"standard","advanced","expert"};
  for (int i=0;i<3;i++) {
    if (!doc[keys[i]].is<uint16_t>()) return;
    next.seconds[i]=doc[keys[i]].as<uint16_t>();
  }
  if (!validSettings(next) || flash.putBytes("timers",&next,sizeof(next))!=sizeof(next)) return;
  settings=next;
  ++generation;
}
inline void sync() {
  if (!storageOk || !firebaseCanSend()) return;
  if (fetchSettings) {
    if (firebaseGet("/gameSettings",receivedSettings)) fetchSettings=false;
  } else if (refreshPending || !nextSync || int32_t(millis()-nextSync)>=0) {
    if (firebaseGet("/playerDirectory",received)) {
      refreshPending=false;
      nextSync=millis()+30000;
    }
  }
}
}
