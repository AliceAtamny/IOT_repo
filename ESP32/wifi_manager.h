#ifndef WIFI_MANAGER_H
#define WIFI_MANAGER_H

#include <WiFi.h>
#include "secrets_local.h"

// Lists the networks the ESP32 can see (2.4 GHz only: the ESP32 has no 5 GHz radio).
// Printed when the connection fails, to check the name in secrets_local.h.
inline void printVisibleNetworks() {
    Serial.printf("Looking for \"%s\". Networks the ESP32 can see (2.4 GHz only):\n", WIFI_SSID);
    WiFi.disconnect();                      // a scan fails while a connection attempt is running
    const int n = WiFi.scanNetworks();
    if (n <= 0) Serial.println("  (none found)");
    for (int i = 0; i < n; i++) {
        Serial.printf("  %-32s signal %d dBm%s\n", WiFi.SSID(i).c_str(), WiFi.RSSI(i),
                      WiFi.SSID(i) == WIFI_SSID ? "  <-- this one" : "");
    }
    WiFi.scanDelete();
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);   // keep trying in the background
}

// Connect ESP32 to WiFi
inline bool connectToWiFi() {
    Serial.println("Connecting to WiFi...");

    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(true);
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

    unsigned long startTime = millis();

    // Wait up to 15 seconds
    while (WiFi.status() != WL_CONNECTED &&
           millis() - startTime < 15000) {
        delay(500);
        Serial.print(".");
    }

    if (WiFi.status() == WL_CONNECTED) {
        Serial.println("\nWiFi connected successfully!");

        Serial.print("IP Address: ");
        Serial.println(WiFi.localIP());

        Serial.print("WiFi Channel: ");
        Serial.println(WiFi.channel());

        return true;
    }

    Serial.println("\nWiFi connection failed!");
    printVisibleNetworks();
    return false;
}

// Check WiFi connection status
inline bool isWiFiConnected() {
    return WiFi.status() == WL_CONNECTED;
}

#endif