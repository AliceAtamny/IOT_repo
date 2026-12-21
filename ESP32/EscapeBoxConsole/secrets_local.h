#ifndef SECRETS_LOCAL_H
#define SECRETS_LOCAL_H

// WiFi credentials
#if __has_include("wifi_local.h")
#include "wifi_local.h"
const char* WIFI_SSID = LOCAL_WIFI_SSID;
const char* WIFI_PASSWORD = LOCAL_WIFI_PASSWORD;
#else
const char* WIFI_SSID = "ICST";
const char* WIFI_PASSWORD = "arduino123";
#endif

// Firebase (test user from Unit Tests/firebase_test.ino). Used by firebase_link.h
#define FIREBASE_API_KEY       "AIzaSyBhxwD1pcNrJVVPHFolfwrbl6Mi1SCLU7s"
#define FIREBASE_USER_EMAIL    "a.f.e1.warezmi.123@gmail.com"
#define FIREBASE_USER_PASSWORD "escape123"
#define FIREBASE_DATABASE_URL  "https://escaperoomgroup6-default-rtdb.europe-west1.firebasedatabase.app"


// Gateway (written by tools/local_gateway.py)
#define ADMIN_HOST "132.68.34.87"
#define ADMIN_PORT 8443
#define ADMIN_ORIGIN "https://132.68.34.87:8443"
#define ADMIN_CA_PEM "-----BEGIN CERTIFICATE-----\nMIIC4jCCAcqgAwIBAgIJAPkk8BcIenS2MA0GCSqGSIb3DQEBCwUAMB4xHDAaBgNV\nBAMME0VzY2FwZSBCb3ggbG9jYWwgQ0EwHhcNMjYxMjIwMjI0MjExWhcNMzYxMjE3\nMjI0MjExWjAeMRwwGgYDVQQDDBNFc2NhcGUgQm94IGxvY2FsIENBMIIBIjANBgkq\nhkiG9w0BAQEFAAOCAQ8AMIIBCgKCAQEAtgMC51ntfHwptodq+UuEmVevwBVrymsI\ni4gfXq+p4PNhRaE1oVGtYgsOLmxiaFv00T+6q1/0+kC7yVctS/91Ex8Tu5bhEya1\n2/p88QzXmAazmsScq40J4fz8rW5aQ6ktW7EVKtB2bIbz4s0D68KsqHsESA8znxpO\nzQDWrpm4JYrFH3usrqmfhaYr4aQddUmQ3FZjwieilUD77YB/T6S0BUQoY6F3nK1j\nyw3tt9QWuX4jH1lq+NUsNX2Rpl4n1tFdaXi8P6zFGwx5J7kYpcAONWotA0muIRja\nptt5DrTG5oCnS4ZurzoTUQsvaYGML3gZVTRKPZGYDUTvYb1WAT9DdwIDAQABoyMw\nITAPBgNVHRMBAf8EBTADAQH/MA4GA1UdDwEB/wQEAwIBBjANBgkqhkiG9w0BAQsF\nAAOCAQEAnhCC8jEVukTtJ5tuAqTlkQGFRmKKUsZrOL5fI9DPJj3dIExySPlnE9kY\nEZB2GZc+vXgobF7eFVkHSJKo7j46pPDAdm6Ky+1mqrU5uPVdIR0PpZxBcGbUWm1w\nt/KZjS9X9Ywoi9EQwEtowWlm36WJSxunzV+Jg3qVpgJ9WLHlmSYoN8WJwq3+beL6\nIZZwZ0GNRP2BeTBjuoATi4UTiUFkvhYRpEQaFmkGQDutjwLIidzVItiuCemNFi98\nvh+vFtXugswkJRw7R3EXHE9tVJE2X0TtcxVvihQdyyJhrUjEaFGrFf4Nb0+BhpFd\neWwkX3OSyzhbTHzPWngaVS5m3sh7kw==\n-----END CERTIFICATE-----\n"

#endif
