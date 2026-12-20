#pragma once
#include "Arduino.h"
#define WIFI_STA 1
struct SimWiFi {
  void mode(int) {}
  void disconnect() {}
  String macAddress() { return String("24:6F:28:00:00:01"); }
};
extern SimWiFi WiFi;
