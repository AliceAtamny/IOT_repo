/* secrets_local.example.h · template for secrets_local.h
 * Copy this file to ESP32/secrets_local.h and fill in the values.
 * secrets_local.h is git-ignored: never commit real credentials.
 * tools/build_website.py copies it into each sketch folder. */
#ifndef SECRETS_LOCAL_H
#define SECRETS_LOCAL_H

// WiFi (2.4 GHz). Used by wifi_manager.h ONLY on a fresh install (nothing saved
// in NVS yet). After that, change networks from the console's Settings (touch
// screen or http://<console-ip>/settings.html): no code change, no reflash.
// May be left as "YOUR_WIFI_NAME": then the console starts with no network and
// you set it up with the EscapeBox-Setup hotspot (hold BOOT 3 s).
const char* WIFI_SSID = "YOUR_WIFI_NAME";
const char* WIFI_PASSWORD = "YOUR_WIFI_PASSWORD";

// Administrator PIN (4-8 digits) for the Wi-Fi settings, on the screen and the
// website. Used on a fresh install; change it later on the Settings page.
#define ADMIN_PIN "1234"

// Firebase (the test user from the Firebase unit test). Used by firebase_link.h
#define FIREBASE_API_KEY       "YOUR_WEB_API_KEY"
#define FIREBASE_USER_EMAIL    "YOUR_TEST_USER_EMAIL"
#define FIREBASE_USER_PASSWORD "YOUR_TEST_USER_PASSWORD"
#define FIREBASE_DATABASE_URL  "https://escaperoomgroup6-default-rtdb.europe-west1.firebasedatabase.app"

#endif
