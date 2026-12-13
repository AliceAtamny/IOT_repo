#ifndef WIFI_MANAGER_H
#define WIFI_MANAGER_H

#include <WiFi.h>
#include "secrets_local.h"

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
    return false;
}

// Check WiFi connection status
inline bool isWiFiConnected() {
    return WiFi.status() == WL_CONNECTED;
}

#endif