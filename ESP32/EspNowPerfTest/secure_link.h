#pragma once
#include <atomic>
#include <WebSocketsClient.h>
#include "firebase_link.h"

// The browser never connects directly to the board. One outbound TLS socket
// carries game messages, scoped grants, and short-lived touchscreen sessions.
// Configure the hostname and its public CA certificate at deployment.
#ifndef ADMIN_HOST
#define ADMIN_HOST ""
#endif
#ifndef ADMIN_ORIGIN
#define ADMIN_ORIGIN "https://" ADMIN_HOST
#endif
#ifndef ADMIN_PORT
#define ADMIN_PORT 443
#endif
#ifndef ADMIN_CA_PEM
#define ADMIN_CA_PEM ""
#endif

namespace gateway {
struct Frame {
  uint32_t epoch,created;
  size_t len;
  char text[1];
};
inline Frame *allocate(size_t n,uint32_t epoch) {
  if (!n || n>8192) return nullptr;
  Frame *f=(Frame*)malloc(sizeof(Frame)+n);
  if (f) { f->len=n; f->created=millis(); f->epoch=epoch; f->text[n]=0; }
  return f;
}
inline void destroy(Frame *f) {
  if (!f) return;
  volatile char *s=f->text;
  for (size_t i=0;i<f->len;i++) s[i]=0;
  free(f);
}
static QueueHandle_t incoming,outgoing,credentials;
static std::atomic<uint32_t> connected{0};
static std::atomic<bool> resetLink{false};
static uint32_t active=0, generation=0;
static WebSocketsClient socket;
static Frame *token=nullptr;
static bool authenticating=false;
inline bool open() { return active && connected.load()==active && WiFi.status()==WL_CONNECTED; }
inline bool emit(JsonDocument &d) {
  if (!open() || d.overflowed()) return false;
  Frame *f=allocate(measureJson(d),active);
  if (!f) return false;
  if (serializeJson(d,f->text,f->len+1)!=f->len || xQueueSend(outgoing,&f,0)!=pdTRUE) {
    destroy(f); return false;
  }
  return true;
}
inline void event(WStype_t type,uint8_t *data,size_t len) {
  if (type==WStype_DISCONNECTED) {
    connected.store(0); authenticating=false;
  } else if (type==WStype_CONNECTED) {
    authenticating=token && socket.sendTXT(token->text,token->len);
    if (!authenticating) resetLink.store(true);
  } else if (type==WStype_TEXT) {
    if (authenticating) {
      if (len==16 && !memcmp(data,"{\"type\":\"ready\"}",16)) {
        connected.store(++generation); authenticating=false;
      } else resetLink.store(true);
      return;
    }
    Frame *f=allocate(len,connected.load());
    if (!f) { resetLink.store(true); return; }
    memcpy(f->text,data,len);
    memset(data,0,len);
    if (xQueueSend(incoming,&f,0)!=pdTRUE) { destroy(f); resetLink.store(true); }
  }
}
// TLS handshakes, socket timeouts and reconnect attempts never run in loop().
inline void worker(void*) {
  socket.beginSslWithCA(ADMIN_HOST,ADMIN_PORT,"/device",ADMIN_CA_PEM,"");
  socket.onEvent(event);
  socket.enableHeartbeat(10000,4000,2);
  socket.setReconnectInterval(5000);
  for (;;) {
    Frame *f;
    if (xQueueReceive(credentials,&f,0)==pdTRUE) { destroy(token); token=f; }
    if (resetLink.exchange(false) || WiFi.status()!=WL_CONNECTED) {
      connected.store(0); socket.disconnect();
    } else if (token) socket.loop();
    while (xQueueReceive(outgoing,&f,0)==pdTRUE) {
      if (f->epoch==connected.load() && millis()-f->created<4000 &&
          !socket.sendTXT(f->text,f->len)) resetLink.store(true);
      destroy(f);
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}
inline bool begin() {
  if (!strlen(ADMIN_HOST) || !strstr(ADMIN_CA_PEM,"BEGIN CERTIFICATE")) {
    Serial.println("[AUTH] Gateway unavailable: configure host and CA");
    return false;
  }
  incoming=xQueueCreate(6,sizeof(Frame*));
  outgoing=xQueueCreate(8,sizeof(Frame*));
  credentials=xQueueCreate(1,sizeof(Frame*));
  return incoming && outgoing && credentials &&
    xTaskCreate(worker,"gateway",10240,nullptr,1,nullptr)==pdPASS;
}
static uint32_t reportedInstall=0;
inline void updateToken() {
  static uint32_t last;
  if (!credentials || millis()-last<10000) return;
  last=millis();
  if (firebase_link_detail::state().phase!=firebase_link_detail::Phase::READY) return;
  String t=firebase_link_detail::app().getToken();
  if (!t.length() || t.length()>4096) return;
  const uint32_t install=sessionInstallId();
  if (!install) return;
  // A new install ID (after a session-ID conflict) must be registered by the
  // gateway before Firebase accepts results under it: reconnect once.
  if (reportedInstall && install!=reportedInstall) resetLink.store(true);
  reportedInstall=install;
  char hex[9];
  snprintf(hex,sizeof(hex),"%08lX",(unsigned long)install);
  JsonDocument d;
  d["type"]="auth"; d["token"]=t; d["install"]=hex;
  Frame *f=allocate(measureJson(d),0);
  if (f && (serializeJson(d,f->text,f->len+1)!=f->len || xQueueSend(credentials,&f,0)!=pdTRUE)) destroy(f);
}
}

#if !defined(ESCAPE_CLOUD)
namespace panel {
static uint32_t nextId=0, pending=0, since=0;
static JsonDocument result;
static bool hasResult=false, locked=false;
inline bool online() { return gateway::open() && !locked; }
inline bool busy() { return pending!=0; }
inline void invalidate() {
  locked=true; pending=0; result.clear(); hasResult=false;
}
inline bool request(JsonDocument &body,bool wait) {
  JsonDocument d;
  d["type"]="touch";
  d["id"]=++nextId;
  d["body"]=body.as<JsonObject>();
  if (!gateway::emit(d)) return false;
  if (wait) { pending=nextId; since=millis(); }
  return true;
}
inline bool send(JsonDocument &body) {
  return online() && !busy() && !body.overflowed() && request(body,true);
}
inline void logout() {
  if (gateway::open()) {
    JsonDocument d; d["op"]="logout";
    if (!request(d,false)) gateway::resetLink.store(true);
  }
  pending=0; hasResult=false; locked=false; result.clear();
}
inline void deliver(JsonDocument &d) {
  if (!pending || d["id"].as<uint32_t>()!=pending) return;
  pending=0;
  result.set(d["body"].as<JsonObject>());
  if (!result.is<JsonObject>() || result.overflowed()) { invalidate(); return; }
  hasResult=true;
}
inline bool take(JsonDocument &out) {
  if (!hasResult) return false;
  out=static_cast<JsonDocument&&>(result);
  hasResult=false; result.clear();
  if (out.overflowed()) { out.clear();out["error"]="Memory full";out["expired"]=true; }
  return true;
}
}
#else
#include "cloud_panel.h"   // touchscreen settings without a gateway (Firebase sign-in / physical setup)
#endif
