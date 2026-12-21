/* =====================================================================
 * web_server.h · IoT Escape Box console · HTTP server for the dashboard
 * Group 6 · Owner: Alice · Task 3 (HTTP server) · protocol v1.1 §1
 *
 * Serves the facilitator dashboard (Website/ folder) from flash at
 *     http://<console-ip>/      and      http://escapebox.local/  (mDNS)
 * on port 80. The files are stored gzip-compressed in website_data.h,
 * which tools/build_website.py generates. Never edit that file by hand.
 *
 * Built on ESPAsyncWebServer so the WebSocket of protocol v1.1 can be added
 * later on the SAME port at ws://<console-ip>/ws (Task 4), via getWebServer().
 * Requests are handled in the background (AsyncTCP task): nothing here blocks
 * loop(), and the website stays in flash (no RAM copy).
 *
 * Arduino libraries (Library Manager):
 *   - "ESP Async WebServer" by ESP32Async  (3.x)
 *   - "Async TCP"           by ESP32Async  (3.x)
 *
 * Usage (header-only, include it in ONE .ino/.cpp file):
 *   #include "wifi_manager.h"
 *   #include "web_server.h"
 *   void setup() { Serial.begin(115200); connectToWiFi(); startWebServer(); }
 *   void loop()  { webServerLoop(); }                 // non-blocking
 *
 * Optional settings (define BEFORE including this file):
 *   #define WEB_SERVER_HOSTNAME "escapebox"   // mDNS name → http://escapebox.local/
 *   #define WEB_SERVER_LOG_REQUESTS 1         // print every request to Serial
 * ===================================================================== */
#ifndef WEB_SERVER_H
#define WEB_SERVER_H

#include <Arduino.h>
#include <atomic>
#include <WiFi.h>
#include <ESPmDNS.h>
#include <ESPAsyncWebServer.h>
#include "website_data.h"

#ifndef ASYNCWEBSERVER_FORK_ESP32Async
#error "web_server.h needs the library 'ESP Async WebServer' by ESP32Async (3.x). Remove the old me-no-dev version if it is installed."
#endif

#ifndef WEB_SERVER_PORT
#define WEB_SERVER_PORT 80            // protocol v1.1 §1: HTTP and WebSocket share port 80
#endif
#ifndef WEB_SERVER_HOSTNAME
#define WEB_SERVER_HOSTNAME "escapebox"
#endif
#ifndef WEB_SERVER_LOG_REQUESTS
#define WEB_SERVER_LOG_REQUESTS 0
#endif

/* ---------- internals (not for direct use) ---------- */
namespace web_server_detail {

struct State {
  bool started = false;
  bool mdnsStarted = false;
  bool wasConnected = false;
  std::atomic<uint32_t> requests{0};     // updated from the AsyncTCP task
  std::atomic<uint32_t> notModified{0};
  std::atomic<uint32_t> notFound{0};
};

// Function-local statics: one instance even if the header is seen twice.
inline AsyncWebServer &server() { static AsyncWebServer instance(WEB_SERVER_PORT); return instance; }
inline State &state() { static State instance; return instance; }

inline void logRequest(AsyncWebServerRequest *request, int code, size_t bytes) {
#if WEB_SERVER_LOG_REQUESTS
  AsyncClient *client = request->client();
  Serial.printf("[WEB] %d %s (%u bytes) -> %s\n", code, request->url().c_str(), (unsigned)bytes,
                client ? client->remoteIP().toString().c_str() : "?");
#else
  (void)request; (void)code; (void)bytes;
#endif
}

/* Send one gzip file from flash. The ETag lets the browser reuse its cached
 * copy (304) until a new website build is uploaded. */
inline void sendAsset(AsyncWebServerRequest *request, const WebAsset &asset) {
  state().requests.fetch_add(1);
  const AsyncWebHeader *ifNoneMatch = request->getHeader("If-None-Match");
  if (ifNoneMatch && ifNoneMatch->value() == asset.etag) {
    state().notModified.fetch_add(1);
    AsyncWebServerResponse *response = request->beginResponse(304);
    response->addHeader("ETag", asset.etag);
    response->addHeader("Cache-Control", "no-cache");
    request->send(response);
    logRequest(request, 304, 0);
    return;
  }
  AsyncWebServerResponse *response = request->beginResponse(200, asset.mime, asset.data, asset.length);
  response->addHeader("Content-Encoding", "gzip");
  response->addHeader("Cache-Control", "no-cache");    // always revalidate: new uploads show at once
  response->addHeader("ETag", asset.etag);
  response->addHeader("X-Content-Type-Options", "nosniff");
  request->send(response);
  logRequest(request, 200, asset.length);
}

inline void startMdns() {
  State &s = state();
  if (s.mdnsStarted || WiFi.status() != WL_CONNECTED) return;
  if (MDNS.begin(WEB_SERVER_HOSTNAME)) {
    MDNS.addService("http", "tcp", WEB_SERVER_PORT);
    s.mdnsStarted = true;
  } else {
    Serial.println("[WEB] mDNS could not start (use the IP address instead).");
  }
}

}  // namespace web_server_detail

/* ---------- public API ---------- */

/** Prints the dashboard address(es) to Serial. */
inline void printWebsiteUrl() {
  using namespace web_server_detail;
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("[WEB] Waiting for WiFi... the address is printed when it connects.");
    return;
  }
  const String ip = WiFi.localIP().toString();
  Serial.println();
  Serial.println("[WEB] ==============================================");
  Serial.printf("[WEB] Dashboard:  http://%s/\n", ip.c_str());
  if (state().mdnsStarted) Serial.printf("[WEB] Also try:   http://%s.local/\n", WEB_SERVER_HOSTNAME);
  Serial.printf("[WEB] Website build %s: %u files, %u bytes in flash (gzip)\n",
                WEB_BUILD_ID, (unsigned)WEB_ASSET_COUNT, (unsigned)WEB_TOTAL_GZIP_BYTES);
  Serial.println("[WEB] Open it from a computer or phone on the same WiFi network.");
  Serial.println("[WEB] ==============================================");
}

/** Registers the website routes and starts listening on port 80.
 *  Call once in setup(), after connectToWiFi() (even if it failed:
 *  the address is printed as soon as WiFi connects). */
inline bool startWebServer() {
  using namespace web_server_detail;
  State &s = state();
  if (s.started) return true;
  if (WiFi.getMode() == WIFI_OFF) {
    Serial.println("[WEB] ERROR: start WiFi (connectToWiFi) before startWebServer().");
    return false;
  }

  AsyncWebServer &srv = server();
#ifndef MANAGED_BOX
  for (size_t i = 0; i < WEB_ASSET_COUNT; i++) {
    const WebAsset *asset = &WEB_ASSETS[i];
    srv.on(asset->path, HTTP_GET, [asset](AsyncWebServerRequest *request) { sendAsset(request, *asset); });
  }
  srv.on("/", HTTP_GET, [](AsyncWebServerRequest *request) { sendAsset(request, WEB_ASSETS[WEB_INDEX]); });
#endif
  srv.onNotFound([](AsyncWebServerRequest *request) {
    state().notFound.fetch_add(1);
    request->send(404, "text/plain", "Not found. The dashboard is at /");
    logRequest(request, 404, 0);
  });
  srv.begin();
  s.started = true;
  Serial.printf("[WEB] HTTP server started on port %d\n", WEB_SERVER_PORT);

  startMdns();
  s.wasConnected = (WiFi.status() == WL_CONNECTED);
  printWebsiteUrl();
  return true;
}

/** Call every loop(). Non-blocking: reprints the address after WiFi reconnects
 *  (the IP address may change) and reports when WiFi is lost. */
inline void webServerLoop() {
  using namespace web_server_detail;
  State &s = state();
  if (!s.started) return;
  const bool connected = (WiFi.status() == WL_CONNECTED);
  if (connected && !s.wasConnected) {
    Serial.println("[WEB] WiFi connected.");
    startMdns();
    printWebsiteUrl();
  } else if (!connected && s.wasConnected) {
    Serial.println("[WEB] WiFi lost: the dashboard is unreachable until WiFi reconnects.");
  }
  s.wasConnected = connected;
}

/** The underlying server, for Task 4. Example:
 *    static AsyncWebSocket ws("/ws");
 *    getWebServer().addHandler(&ws);      // ws://<console-ip>/ws on the same port */
inline AsyncWebServer &getWebServer() { return web_server_detail::server(); }

/** Counters for tests and diagnostics. */
inline uint32_t webServerRequestCount() { return web_server_detail::state().requests.load(); }
inline uint32_t webServerNotFoundCount() { return web_server_detail::state().notFound.load(); }
inline uint32_t webServerNotModifiedCount() { return web_server_detail::state().notModified.load(); }

#endif  // WEB_SERVER_H
