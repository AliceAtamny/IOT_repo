/* secrets_local.example.h · template for secrets_local.h
 * Copy this file to ESP32/secrets_local.h and fill in the values.
 * secrets_local.h is git-ignored: never commit real credentials.
 * tools/build_website.py copies it into each sketch folder. */
#ifndef SECRETS_LOCAL_H
#define SECRETS_LOCAL_H

// Managed console: provision an initial reachable 2.4 GHz network.
// Later changes use the authenticated gateway or paired touchscreen.
const char* WIFI_SSID = "YOUR_WIFI_NAME";
const char* WIFI_PASSWORD = "YOUR_WIFI_PASSWORD";


// Dedicated console account only. Never assign it a human role.
#define FIREBASE_API_KEY       "YOUR_WEB_API_KEY"
#define FIREBASE_USER_EMAIL    "YOUR_DEVICE_EMAIL"
#define FIREBASE_USER_PASSWORD "YOUR_DEVICE_PASSWORD"
#define FIREBASE_DATABASE_URL  "https://YOUR_DATABASE.REGION.firebasedatabase.app"

#endif
