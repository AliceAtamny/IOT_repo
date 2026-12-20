#pragma once
#include "wifi_manager.h"
#include <ArduinoJson.h>

// Invoked after the device grant check, on the loop task. No raw HTTP API.
inline void wifiAction(JsonDocument &req, JsonObject d) {
  const char *op=req["op"] | "";
  bool confirm=req["confirm"].is<bool>() && req["confirm"].as<bool>();
  if (!strcmp(op,"wifiStatus")) {
    WifiStatus st; wifiGetStatus(st);
    d["state"] = wifiStateName(st.state);
    d["connected"] = st.connected;
    d["ssid"] = (const char *)st.ssid;
    d["savedSsid"] = (const char *)st.savedSsid;
    d["ip"] = st.connected ? st.ip.toString() : String();
    d["rssi"] = st.rssi;
    d["channel"] = st.channel;
    d["change"] = wifiChangeName(st.change);
    d["changeSsid"] = (const char *)st.changeSsid;
    d["networkError"] = wifiErrorText(st.lastError);
    d["retryInSec"] = st.retryInMs / 1000;
    d["quiet"] = st.quiet;
    d["hotspot"] = st.apActive;
    d["hotspotSsid"] = WIFI_AP_SSID;
    d["hotspotClients"] = st.apClients;
    d["hotspotSecondsLeft"] = st.apSecondsLeft;
    d["hotspotIp"] = st.apActive ? st.apIp.toString() : String();
    d["hostname"] = WIFI_HOSTNAME;
  } else if (!strcmp(op,"wifiNetworks")) {
    WifiStatus st; wifiGetStatus(st);
    static WifiNetwork nets[WIFI_SCAN_MAX];
    const uint8_t n = wifiGetNetworks(nets, WIFI_SCAN_MAX);
    d["scanning"] = st.scanning;
    if (st.scanAgeMs == UINT32_MAX) d["ageSec"] = nullptr; else d["ageSec"] = st.scanAgeMs / 1000;
    JsonArray a = d["networks"].to<JsonArray>();
    for (uint8_t i = 0; i < n; i++) {
      JsonObject o = a.add<JsonObject>();
      o["ssid"] = (const char *)nets[i].ssid; o["rssi"] = nets[i].rssi;
      o["channel"] = nets[i].channel; o["secure"] = nets[i].secure;
    }
  } else if (!strcmp(op,"wifiScan")) wifiRequestScan();
  else if (!strcmp(op,"wifiCancel")) wifiRequestCancel();
  else if (confirm && !strcmp(op,"wifiConnect")) {
    if (!wifiRequestConnect(req["ssid"] | "",req["password"] | "")) {
      d["error"]="Invalid network or password"; return;
    }
  } else if (confirm && !strcmp(op,"wifiForget")) wifiRequestForget();
  else if (confirm && !strcmp(op,"wifiHotspot") && req["on"].is<bool>())
    wifiRequestSetupAp(req["on"].as<bool>());
  else { d["error"]="Denied"; return; }
  d["ok"]=true;
}
