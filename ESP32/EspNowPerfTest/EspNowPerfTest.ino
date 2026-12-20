/* =====================================================================
 * EspNowPerfTest.ino · IoT Escape Box · DEVELOPERS ONLY
 * Measures the ESP-NOW link to the console: round-trip time and packet loss.
 * Flash it on a SECOND ESP32 (the hand-module board) while the console runs
 * EscapeBoxConsole with DEBUG_MODE 1 (its ping responder answers).
 *
 * Until the real hand-module firmware exists, this is the only way to get
 * real ESP-NOW numbers. It sends ESP-NOW packets of the same kind and size
 * class as tilt messages, through the same radio path, to the same console.
 *
 * SETUP
 *   1. Console Serial Monitor at boot prints:
 *        [PERF] ESP-NOW ping responder ready. Console MAC xx:xx:..., WiFi channel N
 *   2. Put that MAC in CONSOLE_MAC below. The channel is found by scanning for
 *      CONSOLE_WIFI_SSID (no password needed); CONSOLE_CHANNEL is the fallback.
 *   3. From the repo root: python3 tools/build_website.py  (copies the headers here)
 *   4. Upload, open the Serial Monitor at 115200.
 * SERIAL KEYS:  p = report,  x = reset statistics
 *
 * Every time here is taken on THIS board's clock (ping stamp and pong arrival).
 * ===================================================================== */
#define DEBUG_MODE 1
#define PERF_LOG_SAMPLES 0            // 10 pings/s: print only the reports
#define PERF_REPORT_EVERY_MS 10000    // a report every 10 s
// #define ESPNOW_PERF_INTERVAL_MS 100   // ping rate (a setting, not a measured value)

#include <WiFi.h>
#include "perf_metrics.h"
#include "espnow_perf.h"

uint8_t CONSOLE_MAC[6] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00};   // <-- from the console's boot log
const char *CONSOLE_WIFI_SSID = "ICST";                            // the network the console is on
const uint8_t CONSOLE_CHANNEL = 1;                                 // used if the scan does not find it

uint8_t findChannel() {
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  const int n = WiFi.scanNetworks();
  for (int i = 0; i < n; i++) {
    if (WiFi.SSID(i) == CONSOLE_WIFI_SSID) {
      const uint8_t ch = WiFi.channel(i);
      WiFi.scanDelete();
      return ch;
    }
  }
  WiFi.scanDelete();
  Serial.printf("\"%s\" not found by the scan, using channel %u\n", CONSOLE_WIFI_SSID, CONSOLE_CHANNEL);
  return CONSOLE_CHANNEL;
}

void setup() {
  Serial.setTxBufferSize(1024);
  Serial.begin(115200);
  delay(300);
  Serial.println("\n=== EspNowPerfTest · ESP-NOW RTT and loss to the console ===");
  bool zero = true;
  for (uint8_t b : CONSOLE_MAC) if (b) zero = false;
  if (zero) { Serial.println("Set CONSOLE_MAC first (printed by the console in DEBUG_MODE)."); while (true) delay(1000); }
  const uint8_t ch = findChannel();
  Serial.printf("This board %s · console %02X:%02X:%02X:%02X:%02X:%02X · channel %u · ping every %u ms (setting)\n",
                WiFi.macAddress().c_str(), CONSOLE_MAC[0], CONSOLE_MAC[1], CONSOLE_MAC[2], CONSOLE_MAC[3],
                CONSOLE_MAC[4], CONSOLE_MAC[5], ch, (unsigned)ESPNOW_PERF_INTERVAL_MS);
  if (!espNowPerfPingerBegin(CONSOLE_MAC, ch)) { while (true) delay(1000); }
  Serial.println("Running. Keys: p = report, x = reset. Move the board to test range and obstacles.");
}

void loop() {
  espNowPerfPingerLoop();
  while (Serial.available()) {
    const char k = (char)Serial.read();
    if (k == 'p') { perfReport(); espNowPerfReport(); }
    if (k == 'x') { perfReset(); espNowPerfReset(); }
  }
#if PERF_REPORT_EVERY_MS > 0
  static uint32_t last = 0;
  if (millis() - last >= PERF_REPORT_EVERY_MS) { last = millis(); espNowPerfReport(); }
#endif
  perfLoop();
}
