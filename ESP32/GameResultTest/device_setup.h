#pragma once
// USB provisioning. Physical USB access only; there is no network endpoint
// that writes credentials.
//  - Unprovisioned board: poll() accepts one {"enrollDevice":true,...} line with
//    the device account and a recovery Wi-Fi network, then restarts.
//  - Provisioned board: feed() accepts {"updateWifi":true,...} lines that change
//    ONLY the recovery Wi-Fi network, and only when the line also carries the
//    board's current device password (proves the operator holds the device
//    secret, not just a cable). Used when the box moves to a new site and the
//    gateway cannot be reached (Documentation/admin_management.md).
#include <ArduinoJson.h>
#include <Preferences.h>

inline bool wifiRequestConnect(const char *ssid, const char *pass);   // wifi_manager.h: try, keep only if it connects

namespace deviceSetup {
struct Identity {
  char email[255],password[129],ssid[33],psk[64];
};
static Identity identity{};
static Preferences nvs;
static bool ready=false;
static uint8_t wifiFailures=0;
static uint32_t wifiLockedUntil=0;

inline bool begin() {
  if (!nvs.begin("box_device",false)) return false;
  if (nvs.getBytesLength("identity")==sizeof(identity) &&
      nvs.getBytes("identity",&identity,sizeof(identity))==sizeof(identity)) {
    ready=true;
    nvs.end();
  }
  return ready;
}

// Constant-time comparison of two NUL-terminated strings of at most n bytes.
inline bool sameSecret(const char *a,const char *b,size_t n) {
  uint8_t diff=strlen(a)!=strlen(b);
  for (size_t i=0;i<n;i++) {
    const char x=i<strlen(a)?a[i]:0, y=i<strlen(b)?b[i]:0;
    diff|=(uint8_t)(x^y);
  }
  return !diff;
}

inline bool validNetwork(const char *ssid,const char *psk) {
  return *ssid && strlen(ssid)<=32 && strlen(psk)>=8 && strlen(psk)<=63;
}

inline void enroll(JsonDocument &doc) {
  const char *email=doc["email"] | "", *password=doc["password"] | "";
  const char *ssid=doc["ssid"] | "", *psk=doc["psk"] | "";
  if (!strchr(email,'@') || strlen(email)>254 || strlen(password)<16 || strlen(password)>128 ||
      !validNetwork(ssid,psk) || nvs.isKey("identity")) {
    Serial.println("Enrollment declined");
    return;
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

// Provisioned board: change only the recovery network, then join it.
inline void updateWifi(JsonDocument &doc,bool allowed) {
  const char *password=doc["password"] | "", *ssid=doc["ssid"] | "", *psk=doc["psk"] | "";
  if (!allowed) { Serial.println("Wi-Fi update declined: finish the game first"); return; }
  if ((int32_t)(wifiLockedUntil-millis())>0) { Serial.println("Wi-Fi update locked: wait and retry"); return; }
  if (!sameSecret(password,identity.password,sizeof(identity.password))) {
    if (++wifiFailures>=3) { wifiFailures=0; wifiLockedUntil=millis()+60000; }
    Serial.println("Wi-Fi update declined: wrong device password");
    return;
  }
  wifiFailures=0;
  if (!validNetwork(ssid,psk)) { Serial.println("Wi-Fi update declined: check network name and password"); return; }
  Identity next=identity;
  strlcpy(next.ssid,ssid,sizeof(next.ssid));
  strlcpy(next.psk,psk,sizeof(next.psk));
  bool saved=nvs.begin("box_device",false) && nvs.putBytes("identity",&next,sizeof(next))==sizeof(next);
  nvs.end();
  if (!saved) { Serial.println("Storage unavailable"); return; }
  identity=next;
  wifiRequestConnect(identity.ssid,identity.psk);      // tried first; the old network stays if it fails
  Serial.println("Recovery Wi-Fi updated");
}

inline void handleLine(char *line,size_t size,bool allowed) {
  JsonDocument doc;
  bool parsed=!deserializeJson(doc,line,size);
  memset(line,0,size);
  if (!parsed) return;
  if (!ready && doc["enrollDevice"].is<bool>() && doc["enrollDevice"]==true) enroll(doc);
  else if (ready && doc["updateWifi"].is<bool>() && doc["updateWifi"]==true) updateWifi(doc,allowed);
}

// Unprovisioned board: every Serial line is a provisioning attempt.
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
    handleLine(line,size,true);
    size=0;
  }
}

// Provisioned board: a line that starts with '{' is collected here; any other
// character is returned to the caller (Serial keys). Returns true if consumed.
inline bool feed(char c,bool allowed) {
  static char line[1024];
  static size_t size=0;
  static bool collecting=false;
  if (!collecting && c!='{') return false;
  collecting=true;
  if (c=='\n') {
    handleLine(line,size,allowed);
    size=0; collecting=false;
  } else if (size<sizeof(line)-1) line[size++]=c;
  return true;
}
}
