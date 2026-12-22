/* =====================================================================
 * perf_metrics.h · IoT Escape Box · developer-only performance measurements
 * Group 6 · mentor feedback: measure real response times for the POC
 *
 * DEVELOPERS AND TESTING ONLY. Nothing here is shown on the display or the
 * website, and nothing is sent over the WebSocket protocol. Results go to the
 * Arduino Serial Monitor only.
 *
 * ON / OFF:  #define DEBUG_MODE 1   BEFORE including any project header
 *            (EscapeBoxConsole.ino does this at the top). With DEBUG_MODE 0
 *            (the default) every PERF_* macro compiles to nothing: no code, no
 *            RAM, no timing calls.
 *
 * HOW TIMES ARE TAKEN
 *   - esp_timer_get_time(): 64-bit microseconds since boot, on the board's own
 *     crystal. A start and its stop are ALWAYS taken on the same board, so the
 *     different clocks of the console, the hand module and the browser never
 *     get subtracted from each other. Anything that crosses two devices is
 *     measured as a round trip on one device (see espnow_perf.h).
 *   - A sample is recorded at once and printed later, at the end of loop()
 *     (perfLoop), so Serial printing never sits inside a measured interval.
 *     Recording is safe from any task (spinlock, a few microseconds).
 *
 * STATISTICS per metric (reported in milliseconds):
 *   n = all samples since boot/reset; avg, min, max over all samples;
 *   P95 = nearest-rank 95th percentile over the last PERF_WINDOW samples
 *   (the report says how many it used). With fewer than 20 samples the P95 is
 *   printed but marked "(few)": it is just one of the highest values.
 *
 * PACKET LOSS is a count, not a time: perfLossLine() prints it next to the
 *   report (received, lost, loss %) and as a "PERFLOSS," CSV line.
 *
 * CSV: every report ends with "PERFCSV,metric,n,avg_ms,min_ms,max_ms,p95_ms"
 *   and "PERFLOSS,name,received,lost,loss_pct" lines. Copy them from the Serial
 *   Monitor (or: arduino-cli monitor ... | grep -E "^PERF(CSV|LOSS)," > perf.csv).
 *
 * SERIAL KEYS (EscapeBoxConsole.ino):  p = print the report,  x = reset all
 * ===================================================================== */
#ifndef PERF_METRICS_H
#define PERF_METRICS_H

#include <Arduino.h>

#ifndef DEBUG_MODE
#define DEBUG_MODE 0
#endif
#ifndef PERF_WINDOW
#define PERF_WINDOW 100           // samples kept per metric for the P95
#endif
#ifndef PERF_LOG_SAMPLES
#define PERF_LOG_SAMPLES 1        // print every sample as "[PERF] name = x ms"
#endif
#ifndef PERF_REPORT_EVERY_MS
#define PERF_REPORT_EVERY_MS 0    // 0 = report only on the 'p' key
#endif

/* Every measured interval. The text says exactly where it starts and stops. */
enum PerfId : uint8_t {
  // console: game input
  PERF_INPUT_SERIAL_TO_STATE,   // Serial tilt/button key read in loop() -> game updated, `state` queued
  PERF_INPUT_ESPNOW_TO_STATE,   // ESP-NOW packet received (callback) -> game updated, `state` queued
  // console: website commands
  PERF_WS_CMD_RX_TO_ACK,        // command frame received (AsyncTCP task) -> `ack` queued
  PERF_WS_CMD_RX_TO_STATE,      // command frame received -> new `state` queued
  // console: NFC
  PERF_NFC_READ_CARD,           // readPassiveTargetID() call that returned a card
  PERF_NFC_POLL_EMPTY,          // readPassiveTargetID() call that found no card (loop blocked this long)
  PERF_NFC_UID_TO_IDENTIFIED,   // UID returned -> player identified, event + `state` queued
  // console: Firebase
  PERF_FB_REQUEST_OK,           // one Firebase request (SET or GET) started -> confirmed answer
  PERF_FB_REQUEST_FAILED,       // one Firebase request started -> error / refusal / timeout
  PERF_FB_END_TO_WRITE_OK,      // game ended (result queued) -> Firebase confirmed the write
  PERF_FB_END_TO_SAVED,         // game ended -> write confirmed AND read-back matched (RESULT_SAVED)
  PERF_FB_CLOCK_SYNC,           // WiFi up -> valid clock (NTP or HTTP Date)
  PERF_FB_SIGN_IN,              // sign-in started -> signed in
  PERF_FB_RECONNECT,            // firebaseConnected true -> false -> true again (outage length)
  // console: WiFi
  PERF_WIFI_FIRST_CONNECT,      // WiFi.begin() at boot -> got an IP
  PERF_WIFI_RECONNECT,          // WiFi disconnected -> got an IP again (outage length)
  // console: main loop
  PERF_LOOP_ITERATION,          // one pass of loop() (how long inputs can wait)
  // console: display (TFT, SPI)
  PERF_INPUT_ESPNOW_TO_TFT,     // ESP-NOW packet received (callback) -> robot redrawn on the TFT
  PERF_TFT_FULL_REDRAW,         // drawScreen(): a whole new screen
  PERF_TFT_MOVE_REDRAW,         // a robot move: two maze cells redrawn
  // console: hand unit link and cloud transport
  PERF_HAND_RECONNECT,          // hand link declared lost -> first message back (add the 1 s detection timeout for the full outage)
  PERF_CLOUD_CMD_TO_ACK_SAVED,  // cloud command read from /console/inbox -> its ack confirmed written to RTDB
  PERF_CLOUD_INPUT_TO_STATE_SAVED, // hand/serial input changed the game -> that state confirmed written to RTDB
  // ESP-NOW (espnow_perf.h, measured on the board that sends the ping)
  PERF_ESPNOW_RTT,              // ping sent -> pong received, same board's clock
  PERF_ESPNOW_SEND_TO_MAC,      // esp_now_send() -> send callback (MAC-layer delivery report)
  PERF_HAND_DETECT_TO_SEND,     // hand module: tilt decided from the IMU -> packet handed to esp_now_send()
  PERF_HAND_EVENT_TO_ACK,       // hand module: step/press queued -> console's radio confirmed it (incl. resends)
  PERF_HAND_TX_TO_ACK,          // hand module: one esp_now_send() -> send callback with success (one radio attempt)
  PERF_COUNT_
};

inline const char *perfName(uint8_t id) {
  static const char *const NAMES[PERF_COUNT_] = {
    "input.serial->state_queued", "input.espnow_rx->state_queued",
    "ws.cmd_rx->ack_queued", "ws.cmd_rx->state_queued",
    "nfc.read_call(card)", "nfc.read_call(no card)", "nfc.uid->player_identified",
    "fb.request_ok", "fb.request_failed", "fb.game_end->write_confirmed", "fb.game_end->saved_verified",
    "fb.clock_sync", "fb.sign_in", "fb.reconnect_outage",
    "wifi.first_connect", "wifi.reconnect_outage",
    "loop.iteration",
    "input.espnow_rx->tft_drawn", "tft.full_redraw", "tft.move_redraw",
    "hand.link_lost->back", "cloud.cmd_rx->ack_saved", "cloud.input->state_saved",
    "espnow.rtt", "espnow.send->mac_report", "hand.detect->send", "hand.event->acked", "hand.tx->acked",
  };
  return id < PERF_COUNT_ ? NAMES[id] : "?";
}

/** Microseconds since boot (64-bit, never wraps in practice). */
inline int64_t perfNowUs() { return esp_timer_get_time(); }

#if DEBUG_MODE

namespace perf_detail {
struct Metric {
  uint32_t n = 0;
  uint64_t sumUs = 0;
  uint32_t minUs = UINT32_MAX, maxUs = 0;
  uint32_t ring[PERF_WINDOW];
  uint16_t head = 0, filled = 0;
  uint32_t lastUs = 0;
  bool pendingLog = false;
  int64_t startUs = 0;            // for perfStart / perfStop
};
struct State {
  Metric m[PERF_COUNT_];
  portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
  uint32_t lastReportMs = 0;
};
inline State &st() { static State s; return s; }

inline void printLine(uint8_t id, const Metric &c, uint32_t *sorted) {
  if (!c.n) { Serial.printf("[PERF] %-30s %6u        -        -        -        -\n", perfName(id), 0u); return; }
  // nearest-rank P95 over the retained window
  for (uint16_t i = 1; i < c.filled; i++) {               // insertion sort, <=100 values, only on 'p'
    uint32_t v = sorted[i]; int j = i - 1;
    while (j >= 0 && sorted[j] > v) { sorted[j + 1] = sorted[j]; j--; }
    sorted[j + 1] = v;
  }
  uint16_t rank = (uint16_t)ceil(0.95 * c.filled);
  if (rank < 1) rank = 1;
  const uint32_t p95 = sorted[rank - 1];
  Serial.printf("[PERF] %-30s %6lu %8.2f %8.2f %8.2f %8.2f  (p95 of %u%s)\n", perfName(id), (unsigned long)c.n,
                c.sumUs / 1000.0 / c.n, c.minUs / 1000.0, c.maxUs / 1000.0, p95 / 1000.0,
                c.filled, c.filled < 20 ? ", few" : "");
}
}  // namespace perf_detail

/** Records one measured interval (microseconds). Ignores negative values. */
inline void perfRecordUs(uint8_t id, int64_t us) {
  if (id >= PERF_COUNT_ || us < 0) return;
  using namespace perf_detail;
  State &s = st();
  const uint32_t v = us > (int64_t)UINT32_MAX ? UINT32_MAX : (uint32_t)us;
  portENTER_CRITICAL(&s.lock);
  Metric &c = s.m[id];
  c.n++; c.sumUs += v;
  if (v < c.minUs) c.minUs = v;
  if (v > c.maxUs) c.maxUs = v;
  c.ring[c.head] = v;
  c.head = (c.head + 1) % PERF_WINDOW;
  if (c.filled < PERF_WINDOW) c.filled++;
  c.lastUs = v; c.pendingLog = true;
  portEXIT_CRITICAL(&s.lock);
}
/** Interval from a start time taken earlier with perfNowUs(), on THIS board. */
inline void perfRecordSince(uint8_t id, int64_t startUs) { if (startUs > 0) perfRecordUs(id, perfNowUs() - startUs); }
/** Simple start/stop pair for intervals that never overlap themselves. */
inline void perfStart(uint8_t id) { if (id < PERF_COUNT_) perf_detail::st().m[id].startUs = perfNowUs(); }
inline void perfStop(uint8_t id) {
  if (id >= PERF_COUNT_) return;
  int64_t &t = perf_detail::st().m[id].startUs;
  if (t > 0) { perfRecordUs(id, perfNowUs() - t); t = 0; }
}
inline void perfCancel(uint8_t id) { if (id < PERF_COUNT_) perf_detail::st().m[id].startUs = 0; }
inline bool perfRunning(uint8_t id) { return id < PERF_COUNT_ && perf_detail::st().m[id].startUs > 0; }

inline void perfReset() {
  using namespace perf_detail;
  State &s = st();
  portENTER_CRITICAL(&s.lock);
  for (Metric &c : s.m) { const int64_t keep = c.startUs; c = Metric(); c.startUs = keep; }
  portEXIT_CRITICAL(&s.lock);
  Serial.println("[PERF] all statistics reset");
}

/** Prints the table (and CSV lines for a spreadsheet). Only metrics with samples,
 *  unless all = true. Extra lines (e.g. ESP-NOW loss) come from the caller. */
inline void perfReport(bool all = false) {
  using namespace perf_detail;
  State &s = st();
  static uint32_t sorted[PERF_WINDOW];
  static Metric copy;
  Serial.printf("[PERF] ===== performance report · uptime %lu s · times in ms =====\n", (unsigned long)(millis() / 1000));
  Serial.printf("[PERF] %-30s %6s %8s %8s %8s %8s\n", "metric", "n", "avg", "min", "max", "p95");
  for (uint8_t id = 0; id < PERF_COUNT_; id++) {
    portENTER_CRITICAL(&s.lock);
    copy = s.m[id];
    portEXIT_CRITICAL(&s.lock);
    if (!copy.n && !all) continue;
    memcpy(sorted, copy.ring, copy.filled * sizeof(uint32_t));
    printLine(id, copy, sorted);
  }
  Serial.println("[PERF] CSV: metric,n,avg_ms,min_ms,max_ms,p95_ms");
  for (uint8_t id = 0; id < PERF_COUNT_; id++) {
    portENTER_CRITICAL(&s.lock);
    copy = s.m[id];
    portEXIT_CRITICAL(&s.lock);
    if (!copy.n) continue;
    memcpy(sorted, copy.ring, copy.filled * sizeof(uint32_t));
    for (uint16_t i = 1; i < copy.filled; i++) { uint32_t v = sorted[i]; int j = i - 1; while (j >= 0 && sorted[j] > v) { sorted[j + 1] = sorted[j]; j--; } sorted[j + 1] = v; }
    uint16_t rank = (uint16_t)ceil(0.95 * copy.filled); if (rank < 1) rank = 1;
    Serial.printf("PERFCSV,%s,%lu,%.3f,%.3f,%.3f,%.3f\n", perfName(id), (unsigned long)copy.n, copy.sumUs / 1000.0 / copy.n,
                  copy.minUs / 1000.0, copy.maxUs / 1000.0, sorted[rank - 1] / 1000.0);
  }
}

/** Call at the END of loop(): prints the samples recorded since the last call
 *  (outside any measured interval) and the optional periodic report. */
inline void perfLoop() {
  using namespace perf_detail;
  State &s = st();
#if PERF_LOG_SAMPLES
  for (uint8_t id = 0; id < PERF_COUNT_; id++) {
    if (id == PERF_LOOP_ITERATION || id == PERF_NFC_POLL_EMPTY) continue;   // far too frequent to print
    portENTER_CRITICAL(&s.lock);
    const bool pending = s.m[id].pendingLog;
    const uint32_t v = s.m[id].lastUs;
    s.m[id].pendingLog = false;
    portEXIT_CRITICAL(&s.lock);
    if (pending) Serial.printf("[PERF] %s = %.2f ms\n", perfName(id), v / 1000.0);
  }
#endif
#if PERF_REPORT_EVERY_MS > 0
  if (millis() - s.lastReportMs >= PERF_REPORT_EVERY_MS) { s.lastReportMs = millis(); perfReport(); }
#endif
}

/** Packet loss next to the report: "received" arrived, "lost" never did. */
inline void perfLossLine(const char *name, uint32_t received, uint32_t lost) {
  const uint32_t total = received + lost;
  const double pct = total ? 100.0 * lost / total : 0.0;
  Serial.printf("[PERF] loss %-28s received %lu, lost %lu (%.2f%%)\n", name, (unsigned long)received, (unsigned long)lost, pct);
  Serial.printf("PERFLOSS,%s,%lu,%lu,%.3f\n", name, (unsigned long)received, (unsigned long)lost, pct);
}

// lwIP (ESP32 core, lwip/def.h) defines empty PERF_START / PERF_STOP for its own
// C sources, which are already compiled: ours replace them in the sketch only.
#undef PERF_START
#undef PERF_STOP
#define PERF_NOW() perfNowUs()
#define PERF_RECORD_SINCE(id, t0) perfRecordSince((id), (t0))
#define PERF_START(id) perfStart(id)
#define PERF_STOP(id) perfStop(id)
#define PERF_CANCEL(id) perfCancel(id)
#define PERF_START_IF_IDLE(id) do { if (!perfRunning(id)) perfStart(id); } while (0)

#else  // DEBUG_MODE == 0: everything disappears

#undef PERF_START                 // see above (lwIP's empty versions)
#undef PERF_STOP
#define PERF_NOW() ((int64_t)0)
#define PERF_RECORD_SINCE(id, t0) do { } while (0)
#define PERF_START(id) do { } while (0)
#define PERF_STOP(id) do { } while (0)
#define PERF_CANCEL(id) do { } while (0)
#define PERF_START_IF_IDLE(id) do { } while (0)
inline void perfLoop() {}
inline void perfReport(bool = false) {}
inline void perfReset() {}
inline void perfLossLine(const char *, uint32_t, uint32_t) {}
inline void perfRecordUs(uint8_t, int64_t) {}
inline void perfRecordSince(uint8_t, int64_t) {}

#endif  // DEBUG_MODE
#endif  // PERF_METRICS_H
