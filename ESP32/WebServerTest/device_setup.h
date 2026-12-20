#pragma once
// Only on an unprovisioned console. Connect a trusted machine by physical USB
// before exposing the console to users. No runtime credential-writing endpoint.
#include <ArduinoJson.h>
#include <Preferences.h>

namespace deviceSetup {
struct Identity {
  char email[255],password[129],ssid[33],psk[64];
};
static Identity identity{};
static Preferences nvs;
static bool ready=false;
inline bool begin() {
  if (!nvs.begin("box_device",false)) return false;
  if (nvs.getBytesLength("identity")==sizeof(identity) &&
      nvs.getBytes("identity",&identity,sizeof(identity))==sizeof(identity)) {
    ready=true;
    nvs.end();
  }
  return ready;
}
inline void poll() {
  static uint32_t last;
  if (millis()-last>=1500) { last=millis(); Serial.println("Waiting for USB provisioning"); }
  static char line[1024];
  static size_t size=0;
  while (Serial.available()) {
    char c=Serial.read();
    if (c!='\n') {
      if (size<sizeof(line)-1) line[size++]=c;
      continue;
    }
    JsonDocument doc;
    bool parsed=!deserializeJson(doc,line,size);
    memset(line,0,sizeof(line));
    size=0;
    if (!parsed || !doc["enrollDevice"].is<bool>() || doc["enrollDevice"]!=true) continue;
    const char *email=doc["email"] | "", *password=doc["password"] | "";
    const char *ssid=doc["ssid"] | "", *psk=doc["psk"] | "";
    if (!strchr(email,'@') || strlen(email)>254 || strlen(password)<16 || strlen(password)>128 ||
        !*ssid || strlen(ssid)>32 || strlen(psk)<8 || strlen(psk)>63 || nvs.isKey("identity")) {
      Serial.println("Enrollment declined");
      continue;
    }
    strlcpy(identity.email,email,sizeof(identity.email));
    strlcpy(identity.password,password,sizeof(identity.password));
    strlcpy(identity.ssid,ssid,sizeof(identity.ssid));
    strlcpy(identity.psk,psk,sizeof(identity.psk));
    if (nvs.putBytes("identity",&identity,sizeof(identity))==sizeof(identity)) {
      Serial.println("Device provisioned");
      Serial.flush();
      ESP.restart();
    } else Serial.println("Storage unavailable");
  }
}
}
