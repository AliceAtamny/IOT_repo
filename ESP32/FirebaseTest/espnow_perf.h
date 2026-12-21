/* =====================================================================
 * espnow_perf.h · IoT Escape Box · ESP-NOW latency and packet loss (DEVELOPERS ONLY)
 * Group 6 · used with perf_metrics.h · needs DEBUG_MODE 1, otherwise empty
 *
 * WHY A PING/PONG: the hand module and the console have separate clocks, so a
 * one-way time "hand sent at t1, console got it at t2" cannot be computed
 * honestly. Instead the SENDING board stamps a ping with its own clock, the
 * other board echoes the stamp back unchanged, and the sender computes
 * RTT = (its clock at pong) - (its stamp). Both times come from the same
 * crystal. One-way latency is NOT measured; RTT/2 is only an estimate (radio
 * conditions are not always symmetric), and reports say so.
 *
 * Perf packets have their own magic number ("PRF1"), so they can never be
 * mistaken for game packets, whatever format the hand-module packets get.
 *
 * ROLES
 *   Console (responder): answers pings. A board has ONE ESP-NOW receive
 *     callback, and on the console it belongs to the hand receiver
 *     (HandReceiver.cpp). EscapeBoxConsole.ino therefore calls
 *     HandReceiver::setRawFilter(espNowPerfHandleRx) and then
 *     espNowPerfBeginResponder(false): the receiver passes every packet to
 *     espNowPerfHandleRx() first, which answers pings and returns true for perf
 *     packets (the game never sees them). Registering a second callback would
 *     silently replace the hand receiver's and lose every move (the old bug).
 *     Stand-alone sketches without a hand receiver use espNowPerfBeginResponder(true).
 *   Pinger (hand module, or ESP32/EspNowPerfTest for now): espNowPerfPingerBegin(),
 *     then espNowPerfPingerLoop() in loop(). Measures, on its own clock:
 *       espnow.rtt               ping sent -> pong received
 *       espnow.send->mac_report  esp_now_send() -> send callback
 *     and counts: sent, MAC-acked, MAC-failed, pongs, lost (no pong within
 *     ESPNOW_PERF_TIMEOUT_MS), late pongs, duplicates.
 *
 * REAL GAME PACKETS (for Jawad, when the hand-module format exists)
 *   - Loss: add an increasing sequence number to the hand packet and call
 *     espNowPerfTrackSeq(seq) in the console's receive callback.
 *   - Console response time: take int64_t t = perfNowUs() FIRST in the receive
 *     callback, pass t through the queue to loop(), and after tilt()/pressButton()
 *     call PERF_RECORD_SINCE(PERF_INPUT_ESPNOW_TO_STATE, t).
 *   - Hand module: PERF_START(PERF_HAND_DETECT_TO_SEND) when the IMU decision is
 *     made, PERF_STOP(PERF_HAND_DETECT_TO_SEND) right after esp_now_send().
 *
 * The ping RATE (ESPNOW_PERF_INTERVAL_MS) is a configured setting, not a
 * latency, and is never reported as one.
 * ===================================================================== */
#ifndef ESPNOW_PERF_H
#define ESPNOW_PERF_H

#include "perf_metrics.h"

#if DEBUG_MODE
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <esp_idf_version.h>

#ifndef ESPNOW_PERF_OWN_CALLBACK
#define ESPNOW_PERF_OWN_CALLBACK 1    // console: register a receive callback (no other ESP-NOW code yet)
#endif
#ifndef ESPNOW_PERF_INTERVAL_MS
#define ESPNOW_PERF_INTERVAL_MS 100   // pinger: one ping every 100 ms (a setting, not a measurement)
#endif
#ifndef ESPNOW_PERF_TIMEOUT_MS
#define ESPNOW_PERF_TIMEOUT_MS 500    // pinger: no pong after this long = lost
#endif

namespace espnow_perf_detail {
const uint32_t MAGIC = 0x31465250;    // "PRF1" little-endian
enum : uint8_t { KIND_PING = 1, KIND_PONG = 2 };
struct __attribute__((packed)) Packet {
  uint32_t magic;
  uint8_t kind;
  uint32_t seq;
  int64_t t0Us;                        // the PINGER's clock; echoed back unchanged
};
const uint8_t SLOTS = 16;              // pings waiting for a pong
struct Outstanding { uint32_t seq; int64_t sentUs; bool used; };
struct Stats {
  // pinger
  uint32_t sent = 0, sendErr = 0, macOk = 0, macFail = 0, pongs = 0, lost = 0, late = 0, dup = 0;
  // responder
  uint32_t pingsAnswered = 0, pongSendErr = 0;
  // real game packets
  uint32_t seqRx = 0, seqMissing = 0, seqDupOrOld = 0; int64_t lastSeq = -1;
};
struct State {
  bool pinger = false, responder = false;
  uint8_t peer[6] = {0};
  uint32_t nextSeq = 1;
  uint32_t lastPingMs = 0;
  Outstanding out[SLOTS];
  int64_t macSentUs[8]; uint8_t macHead = 0, macTail = 0;   // FIFO: send callbacks come in send order
  Stats s;
  portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
};
inline State &st() { static State x; return x; }

inline bool ensurePeer(const uint8_t *mac) {
  if (esp_now_is_peer_exist(mac)) return true;
  esp_now_peer_info_t p = {};
  memcpy(p.peer_addr, mac, 6);
  p.channel = 0;                       // 0 = the channel the radio is on now
  p.ifidx = WIFI_IF_STA;
  p.encrypt = false;
  return esp_now_add_peer(&p) == ESP_OK;
}

inline void onPong(const Packet &p, int64_t rxUs) {
  State &x = st();
  bool found = false;
  portENTER_CRITICAL(&x.lock);
  for (Outstanding &o : x.out) {
    if (o.used && o.seq == p.seq) { o.used = false; found = true; break; }
  }
  if (found) x.s.pongs++;
  else if (p.seq < x.nextSeq) x.s.late++;     // timed out already (counted as lost) or a repeat
  else x.s.dup++;
  portEXIT_CRITICAL(&x.lock);
  if (found) perfRecordUs(PERF_ESPNOW_RTT, rxUs - p.t0Us);   // both values: this board's clock
}
}  // namespace espnow_perf_detail

/** Call FIRST in any ESP-NOW receive callback. Returns true when the packet was
 *  a perf packet (handled here, the game must ignore it). */
inline bool espNowPerfHandleRx(const uint8_t *mac, const uint8_t *data, int len) {
  using namespace espnow_perf_detail;
  const int64_t rxUs = perfNowUs();
  if (len != (int)sizeof(Packet)) return false;
  Packet p;
  memcpy(&p, data, sizeof(p));
  if (p.magic != MAGIC) return false;
  State &x = st();
  if (p.kind == KIND_PING) {                 // responder: echo at once, from the callback, so the
    p.kind = KIND_PONG;                      // RTT is the radio path and not the console's loop()
    if (ensurePeer(mac) && esp_now_send(mac, (const uint8_t *)&p, sizeof(p)) == ESP_OK) x.s.pingsAnswered++;
    else x.s.pongSendErr++;
  } else if (p.kind == KIND_PONG && x.pinger) {
    onPong(p, rxUs);
  }
  return true;
}

/** Real game packets: call with the packet's sequence number (see header). */
inline void espNowPerfTrackSeq(uint32_t seq) {
  using namespace espnow_perf_detail;
  State &x = st();
  portENTER_CRITICAL(&x.lock);
  x.s.seqRx++;
  if (x.s.lastSeq >= 0) {
    if ((int64_t)seq > x.s.lastSeq + 1) x.s.seqMissing += seq - (uint32_t)x.s.lastSeq - 1;
    else if ((int64_t)seq <= x.s.lastSeq) x.s.seqDupOrOld++;
  }
  if ((int64_t)seq > x.s.lastSeq) x.s.lastSeq = seq;
  portEXIT_CRITICAL(&x.lock);
}

/** Call from the ESP-NOW send callback (or let the pinger register its own). */
inline void espNowPerfOnSendStatus(bool delivered) {
  using namespace espnow_perf_detail;
  State &x = st();
  const int64_t now = perfNowUs();
  int64_t sentUs = 0;
  portENTER_CRITICAL(&x.lock);
  if (delivered) x.s.macOk++; else x.s.macFail++;
  if (x.macTail != x.macHead) { sentUs = x.macSentUs[x.macTail]; x.macTail = (x.macTail + 1) % 8; }
  portEXIT_CRITICAL(&x.lock);
  if (sentUs) perfRecordUs(PERF_ESPNOW_SEND_TO_MAC, now - sentUs);
}

namespace espnow_perf_detail {
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 5, 0)
inline void sendCb(const wifi_tx_info_t *, esp_now_send_status_t s) { espNowPerfOnSendStatus(s == ESP_NOW_SEND_SUCCESS); }
#else
inline void sendCb(const uint8_t *, esp_now_send_status_t s) { espNowPerfOnSendStatus(s == ESP_NOW_SEND_SUCCESS); }
#endif
#if ESP_IDF_VERSION_MAJOR >= 5
inline void recvCb(const esp_now_recv_info_t *info, const uint8_t *data, int len) { espNowPerfHandleRx(info->src_addr, data, len); }
#else
inline void recvCb(const uint8_t *mac, const uint8_t *data, int len) { espNowPerfHandleRx(mac, data, len); }
#endif
}  // namespace espnow_perf_detail

/** Console: start answering pings. Call after WiFi is started (ESP-NOW then
 *  works on the access point's channel). ownCallback = false: another module
 *  (the hand receiver) already started ESP-NOW and passes packets to
 *  espNowPerfHandleRx() from its own callback, so nothing is registered here. */
inline bool espNowPerfBeginResponder(bool ownCallback = ESPNOW_PERF_OWN_CALLBACK) {
  using namespace espnow_perf_detail;
  if (ownCallback) {
    if (esp_now_init() != ESP_OK) { Serial.println("[PERF] ESP-NOW init failed: no ESP-NOW measurements"); return false; }
    esp_now_register_recv_cb(recvCb);
  }
  st().responder = true;
  Serial.printf("[PERF] ESP-NOW ping responder ready. Console MAC %s, WiFi channel %d\n",
                WiFi.macAddress().c_str(), WiFi.channel());
  Serial.println("[PERF]   -> put this MAC in ESP32/EspNowPerfTest/EspNowPerfTest.ino and flash it on a second ESP32");
  return true;
}

/** Pinger: ESP-NOW on `channel`, pings go to `peerMac`. Registers its own callbacks. */
inline bool espNowPerfPingerBegin(const uint8_t peerMac[6], uint8_t channel) {
  using namespace espnow_perf_detail;
  State &x = st();
  WiFi.mode(WIFI_STA);
  esp_wifi_set_channel(channel, WIFI_SECOND_CHAN_NONE);
  if (esp_now_init() != ESP_OK) { Serial.println("[PERF] ESP-NOW init failed"); return false; }
  esp_now_register_recv_cb(recvCb);
  esp_now_register_send_cb(sendCb);
  memcpy(x.peer, peerMac, 6);
  if (!ensurePeer(x.peer)) { Serial.println("[PERF] could not add the console as a peer"); return false; }
  x.pinger = true;
  return true;
}

/** Pinger: call every loop(). Sends one ping per ESPNOW_PERF_INTERVAL_MS and
 *  counts pings with no pong after ESPNOW_PERF_TIMEOUT_MS as lost. */
inline void espNowPerfPingerLoop() {
  using namespace espnow_perf_detail;
  State &x = st();
  if (!x.pinger) return;
  const int64_t now = perfNowUs();
  portENTER_CRITICAL(&x.lock);
  for (Outstanding &o : x.out) {
    if (o.used && now - o.sentUs > (int64_t)ESPNOW_PERF_TIMEOUT_MS * 1000) { o.used = false; x.s.lost++; }
  }
  portEXIT_CRITICAL(&x.lock);
  if (millis() - x.lastPingMs < ESPNOW_PERF_INTERVAL_MS) return;
  x.lastPingMs = millis();
  Packet p{MAGIC, KIND_PING, x.nextSeq++, 0};
  bool slot = false;
  portENTER_CRITICAL(&x.lock);
  for (Outstanding &o : x.out) if (!o.used) { o.used = true; o.seq = p.seq; slot = true; break; }
  portEXIT_CRITICAL(&x.lock);
  if (!slot) return;                        // too many pings in flight; wait
  p.t0Us = perfNowUs();
  portENTER_CRITICAL(&x.lock);
  for (Outstanding &o : x.out) if (o.used && o.seq == p.seq) o.sentUs = p.t0Us;
  x.macSentUs[x.macHead] = p.t0Us; x.macHead = (x.macHead + 1) % 8;
  x.s.sent++;
  portEXIT_CRITICAL(&x.lock);
  if (esp_now_send(x.peer, (const uint8_t *)&p, sizeof(p)) != ESP_OK) {
    portENTER_CRITICAL(&x.lock);
    x.s.sendErr++;
    for (Outstanding &o : x.out) if (o.used && o.seq == p.seq) o.used = false;
    x.macHead = (x.macHead + 7) % 8;        // no callback will come for it
    portEXIT_CRITICAL(&x.lock);
  }
}

/** Pongs received so far (the pinger uses it to notice a lost console and hunt channels). */
inline uint32_t espNowPerfPongs() { return espnow_perf_detail::st().s.pongs; }
/** Pinger: move to another Wi-Fi channel (peer channel 0 = "current", no re-add needed). */
inline void espNowPerfSetChannel(uint8_t ch) { esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE); }

/** Clears the ESP-NOW counters (pings in flight are kept). */
inline void espNowPerfReset() {
  using namespace espnow_perf_detail;
  State &x = st();
  portENTER_CRITICAL(&x.lock);
  x.s = Stats();
  portEXIT_CRITICAL(&x.lock);
}

/** Counts that go with the report (loss is a count, not a time). */
inline void espNowPerfReport() {
  using namespace espnow_perf_detail;
  State &x = st();
  portENTER_CRITICAL(&x.lock);
  Stats s = x.s;
  portEXIT_CRITICAL(&x.lock);
  if (x.pinger) {
    const uint32_t settled = s.pongs + s.lost;   // pings still in flight are not counted yet
    Serial.printf("[PERF] espnow pings: sent %lu, send errors %lu | MAC acked %lu, MAC failed %lu (%.2f%%) | pongs %lu, lost %lu (%.2f%% of %lu settled), late %lu, dup %lu\n",
                  (unsigned long)s.sent, (unsigned long)s.sendErr, (unsigned long)s.macOk, (unsigned long)s.macFail,
                  (s.macOk + s.macFail) ? 100.0 * s.macFail / (s.macOk + s.macFail) : 0.0,
                  (unsigned long)s.pongs, (unsigned long)s.lost, settled ? 100.0 * s.lost / settled : 0.0,
                  (unsigned long)settled, (unsigned long)s.late, (unsigned long)s.dup);
    perfLossLine("espnow.ping_no_pong", s.pongs, s.lost);
    perfLossLine("espnow.ping_mac_failed", s.macOk, s.macFail);
    Serial.println("[PERF] note: one-way latency is not measured; espnow.rtt/2 is only an estimate");
  }
  if (x.responder) Serial.printf("[PERF] espnow responder: pings answered %lu, pong send errors %lu\n",
                                 (unsigned long)s.pingsAnswered, (unsigned long)s.pongSendErr);
  if (s.seqRx) Serial.printf("[PERF] espnow game packets: received %lu, missing %lu (%.2f%%), duplicate/old %lu\n",
                             (unsigned long)s.seqRx, (unsigned long)s.seqMissing,
                             100.0 * s.seqMissing / (s.seqRx + s.seqMissing), (unsigned long)s.seqDupOrOld);
}

#else  // DEBUG_MODE == 0
inline bool espNowPerfHandleRx(const uint8_t *, const uint8_t *, int) { return false; }
inline void espNowPerfTrackSeq(uint32_t) {}
inline void espNowPerfOnSendStatus(bool) {}
inline bool espNowPerfBeginResponder(bool = true) { return false; }
inline void espNowPerfReport() {}
inline void espNowPerfReset() {}
#endif  // DEBUG_MODE
#endif  // ESPNOW_PERF_H
