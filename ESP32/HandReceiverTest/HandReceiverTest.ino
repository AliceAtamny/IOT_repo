// =============================================================================
//  HandReceiverTest.ino  -  stand-alone test of the hand unit link, run on
//  the CONSOLE board (or on any spare ESP32 until the console is free)
//
//  Shows every step / press from the hand unit, moves a dot on a 5x5 grid
//  (a stand-in for Nur's maze), and counts lost / duplicate messages.
//  The 'wifi' and 'load' commands repeat the real situation: the console is
//  on Wi-Fi and busy with cloud requests while the hand unit sends.
//
//  Serial Monitor 115200, line ending "Newline". Type ? for the commands.
// =============================================================================
#include <Arduino.h>
#include <HTTPClient.h>
#if __has_include("wifi_local.h")
#include "wifi_local.h"
#endif
#include <Preferences.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <esp_wifi.h>

#include "HandReceiver.h"

static HandReceiver hand;

// 5x5 stand-in maze: only the outer border blocks (Nur's maze adds walls)
static const int GRID = 5;
static int px = 0, py = 0;

static bool loadOn = false;
static uint32_t lastLoadMs = 0, loadOk = 0, loadFail = 0, loadMaxMs = 0;
static uint32_t lastAutoStatusMs = 0;
static char lineBuf[96];
static uint8_t lineLen = 0;

static void printGrid() {
  for (int y = 0; y < GRID; y++) {
    Serial.print("        ");
    for (int x = 0; x < GRID; x++) Serial.print(x == px && y == py ? "[@]" : " . ");
    Serial.println();
  }
}

static void moveDot(InputEvent e) {
  int nx = px, ny = py;
  if (e == InputEvent::NavUp) ny--;
  if (e == InputEvent::NavDown) ny++;
  if (e == InputEvent::NavLeft) nx--;
  if (e == InputEvent::NavRight) nx++;
  if (nx < 0 || ny < 0 || nx >= GRID || ny >= GRID) {
    Serial.println("        bump: edge of the grid, no move");
    return;
  }
  px = nx;
  py = ny;
  printGrid();
}

static void printHelp() {
  Serial.println(F(
      "\n=== Hand link test (console side) ===\n"
      " ?                  this help\n"
      " s                  link status and counters\n"
      " r                  reset counters, dot back to the corner\n"
      " wifi <ssid> <pass> join a Wi-Fi network (saved in flash, never in the code)\n"
      " wifi off           forget the network\n"
      " load               toggle a cloud request (HTTPS) every second, like Firebase\n"
      " ch <1-13>          ESP-NOW channel while NOT on Wi-Fi\n"
      "The hand unit must send to this board's MAC (shown below) or use broadcast."));
}

static void connectWifi() {
  Preferences p;
  p.begin("wifitest", false);
#ifdef LOCAL_WIFI_REVISION
  if (p.getUInt("localRev", 0) != LOCAL_WIFI_REVISION) {
    p.putString("ssid", LOCAL_WIFI_SSID);
    p.putString("pass", LOCAL_WIFI_PASSWORD);
    p.putUInt("localRev", LOCAL_WIFI_REVISION);
  }
#endif
  String ssid = p.getString("ssid", ""), pass = p.getString("pass", "");
  p.end();
  if (ssid.length() == 0) {
    Serial.println("[wifi] no network saved: ESP-NOW only (type 'wifi <ssid> <pass>' to add one)");
    return;
  }
  Serial.printf("[wifi] connecting to '%s'...\n", ssid.c_str());
  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid.c_str(), pass.c_str());
  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 15000) delay(100);
  if (WiFi.status() == WL_CONNECTED) {
    WiFi.setSleep(false);
    Serial.printf("[wifi] connected, IP %s, router channel %d, rssi %d\n",
                  WiFi.localIP().toString().c_str(), (int)WiFi.channel(), (int)WiFi.RSSI());
    Serial.println("[wifi] the hand unit will now search for this channel by itself (unicast mode)");
  } else {
    Serial.println("[wifi] could not connect (wrong password or out of range). Still listening for the hand.");
  }
}

static void doLoadRequest(uint32_t now) {
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("[load] not on Wi-Fi: type 'wifi <ssid> <pass>' first");
    loadOn = false;
    return;
  }
  WiFiClientSecure client;
  client.setInsecure();   // test only: we measure the radio load, not the server
  HTTPClient http;
  uint32_t t0 = millis();
  bool ok = false;
  if (http.begin(client, "https://www.google.com/generate_204")) {
    int code = http.GET();   // blocks, like a Firebase write
    ok = code > 0;
    http.end();
  }
  uint32_t took = millis() - t0;
  if (ok) loadOk++; else loadFail++;
  if (took > loadMaxMs) loadMaxMs = took;
  Serial.printf("[load] cloud request %s in %lu ms (ok %lu, failed %lu, slowest %lu ms)\n",
                ok ? "ok" : "FAILED", (unsigned long)took, (unsigned long)loadOk,
                (unsigned long)loadFail, (unsigned long)loadMaxMs);
}

static void handleCommand(char* cmd, uint32_t now) {
  char* arg = strchr(cmd, ' ');
  if (arg) { *arg++ = 0; } else { arg = cmd + strlen(cmd); }

  if (!strcmp(cmd, "?") || !strcmp(cmd, "help")) printHelp();
  else if (!strcmp(cmd, "s")) {
    hand.printStatus(now);
    if (loadOk + loadFail) Serial.printf("[load] ok %lu, failed %lu, slowest %lu ms\n",
                                         (unsigned long)loadOk, (unsigned long)loadFail,
                                         (unsigned long)loadMaxMs);
  } else if (!strcmp(cmd, "r")) {
    hand.tracker().resetStats();
    loadOk = loadFail = loadMaxMs = 0;
    px = py = 0;
    Serial.println("counters reset");
  } else if (!strcmp(cmd, "wifi")) {
    Preferences p;
    p.begin("wifitest", false);
    if (!strcmp(arg, "off")) {
      p.clear();
#ifdef LOCAL_WIFI_REVISION
      p.putUInt("localRev", LOCAL_WIFI_REVISION);
#endif
      p.end();
      Serial.println("[wifi] forgotten. Restarting...");
      delay(200);
      ESP.restart();
    }
    char* pass = strchr(arg, ' ');
    if (!pass || !*arg) { p.end(); Serial.println("usage: wifi <ssid> <password>"); return; }
    *pass++ = 0;
    p.putString("ssid", arg);
    p.putString("pass", pass);
    p.end();
    Serial.println("[wifi] saved. Restarting to connect...");
    delay(200);
    ESP.restart();
  } else if (!strcmp(cmd, "load")) {
    loadOn = !loadOn;
    Serial.printf("[load] cloud requests %s\n", loadOn ? "ON (every 1 s)" : "off");
  } else if (!strcmp(cmd, "ch")) {
    int ch = atoi(arg);
    if (WiFi.status() == WL_CONNECTED) { Serial.println("on Wi-Fi: the router decides the channel"); return; }
    if (ch < 1 || ch > 13) { Serial.println("usage: ch 1..13"); return; }
    esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE);
    Serial.printf("ESP-NOW channel = %d\n", ch);
  } else if (cmd[0]) {
    Serial.printf("unknown command '%s', type ?\n", cmd);
  }
}

static void pollSerial(uint32_t now) {
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\r') continue;
    if (c == '\n') {
      lineBuf[lineLen] = 0;
      handleCommand(lineBuf, now);
      lineLen = 0;
    } else if (lineLen < sizeof(lineBuf) - 1) {
      lineBuf[lineLen++] = c;   // keep case: Wi-Fi names and passwords
    }
  }
}

void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.println(F("\n=== IoT Escape Box - hand link test, CONSOLE side (Group 6) ==="));
  connectWifi();      // Wi-Fi first, then ESP-NOW (same order as the real console)
  hand.begin();       // prints this board's MAC for the hand unit
  printHelp();
  printGrid();
}

void loop() {
  const uint32_t now = millis();
  pollSerial(now);

  for (InputEvent e; (e = hand.poll(now)) != InputEvent::None;) {
    if (e == InputEvent::Confirm) Serial.println("        CONFIRM (button)");
    else moveDot(e);
  }

  switch (hand.takeLinkChange()) {
    case HandLinkTracker::LinkChange::Connected:
      Serial.printf("[hand] LINK UP (hand on channel %u)\n", hand.tracker().last().channel);
      break;
    case HandLinkTracker::LinkChange::Lost:
      Serial.println("[hand] LINK LOST: the game would pause here (story 15)");
      break;
    default:
      break;
  }

  if (loadOn && now - lastLoadMs >= 1000) {
    lastLoadMs = now;
    doLoadRequest(now);
  }
  if (now - lastAutoStatusMs >= 15000) {
    lastAutoStatusMs = now;
    const HandRxStats& s = hand.tracker().stats();
    Serial.printf("[auto] link %s | rx %lu steps %lu presses %lu | dup %lu missing %lu (while up %lu) | rssi %d\n",
                  hand.connected() ? "UP" : "DOWN", (unsigned long)s.received, (unsigned long)s.steps,
                  (unsigned long)s.presses, (unsigned long)s.duplicates, (unsigned long)s.missing,
                  (unsigned long)s.missingWhileUp, hand.lastRssi());
  }
}
