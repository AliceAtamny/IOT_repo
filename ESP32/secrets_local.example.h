/* secrets_local.example.h · template for secrets_local.h
 * Copy this file to ESP32/secrets_local.h and fill in the values.
 * secrets_local.h is git-ignored: never commit real credentials.
 * tools/build_website.py copies it into each sketch folder. */
#ifndef SECRETS_LOCAL_H
#define SECRETS_LOCAL_H

// WiFi (2.4 GHz). Used by wifi_manager.h
const char* WIFI_SSID = "YOUR_WIFI_NAME";
const char* WIFI_PASSWORD = "YOUR_WIFI_PASSWORD";

// Firebase (the test user from the Firebase unit test). Used by firebase_link.h
#define FIREBASE_API_KEY       "YOUR_WEB_API_KEY"
#define FIREBASE_USER_EMAIL    "YOUR_TEST_USER_EMAIL"
#define FIREBASE_USER_PASSWORD "YOUR_TEST_USER_PASSWORD"
#define FIREBASE_DATABASE_URL  "https://escaperoomgroup6-default-rtdb.europe-west1.firebasedatabase.app"

#endif
