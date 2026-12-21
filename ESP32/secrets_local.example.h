#pragma once
// Production console: public deployment metadata only. Credentials are
// provisioned via tools/provision_device.py. Never enter an Admin password.
#define FIREBASE_API_KEY "YOUR_FIREBASE_WEB_API_KEY"
#define FIREBASE_DATABASE_URL "https://YOUR_DATABASE_HOST"
// The website on Firebase Hosting (shown to offline dashboards when the internet is back)
#define SITE_URL "https://YOUR_PROJECT.web.app"
#define ADMIN_HOST "YOUR_GATEWAY_HOST"
#define ADMIN_PORT 443
#define ADMIN_ORIGIN "https://" ADMIN_HOST
// Insert the public CA that signs the HTTPS gateway chain, including PEM markers.
// Use escaped newlines. Never put a private key in this file.
#define ADMIN_CA_PEM ""

// Standalone development sketches only. Use an isolated test Firebase project.
#if !defined(ESCAPE_GATEWAY) && !defined(ESCAPE_CLOUD)
const char* WIFI_SSID = "YOUR_WIFI_NAME";
const char* WIFI_PASSWORD = "";
#define FIREBASE_USER_EMAIL ""
#define FIREBASE_USER_PASSWORD ""
#endif
