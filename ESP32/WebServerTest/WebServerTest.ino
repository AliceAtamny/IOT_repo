/* =====================================================================
 * WebServerTest.ino · Task 3.6 · Alice · Group 6
 * Tests WiFi (wifi_manager.h) + the HTTP server (web_server.h) that serves
 * the facilitator dashboard from flash. The dashboard runs in simulation mode.
 *
 * BEFORE COMPILING (from the repo root, after every website change):
 *     python3 tools/build_website.py
 * It copies web_server.h, website_data.h, wifi_manager.h and
 * secrets_local.h into this folder (git-ignored copies).
 *
 * Libraries: "ESP Async WebServer" + "Async TCP" (both by ESP32Async).
 * Board: ESP32 Dev Module · Serial Monitor: 115200 baud.
 * ===================================================================== */
#define WEB_SERVER_LOG_REQUESTS 1     // print every request (useful while testing)

#include "wifi_manager.h"
#include "web_server.h"

const unsigned long STATUS_INTERVAL_MS = 30000;   // status line every 30 s
unsigned long lastStatus = 0;

void setup() {
  Serial.begin(115200);
  delay(500);                                      // give the Serial Monitor time to attach
  Serial.println();
  Serial.println("=== Escape Box · WebServerTest (Task 3) ===");
  Serial.printf("Free heap at start: %u bytes\n", (unsigned)ESP.getFreeHeap());

  if (!connectToWiFi()) {
    Serial.println("[TEST] Still waiting for WiFi. Check the SSID and hotspot if this persists.");
  }
  startWebServer();                                // prints the dashboard address
  Serial.printf("Free heap after start: %u bytes\n", (unsigned)ESP.getFreeHeap());
}

void loop() {
  webServerLoop();                                 // non-blocking
  const unsigned long now = millis();

  // wifi_manager.h enables automatic reconnection. Avoid overlapping retries here.
  if (now - lastStatus >= STATUS_INTERVAL_MS) {
    lastStatus = now;
    Serial.printf("[TEST] uptime %lu s | WiFi %s | RSSI %d dBm | requests %u (304: %u, 404: %u) | free heap %u bytes\n",
                  now / 1000, isWiFiConnected() ? "OK" : "DOWN", isWiFiConnected() ? WiFi.RSSI() : 0,
                  (unsigned)webServerRequestCount(), (unsigned)webServerNotModifiedCount(),
                  (unsigned)webServerNotFoundCount(), (unsigned)ESP.getFreeHeap());
  }
}
