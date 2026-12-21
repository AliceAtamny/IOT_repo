#include "HandReceiver.h"

#include <WiFi.h>
#include <esp_idf_version.h>
#include <esp_now.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

// What the radio callback hands over to loop().
struct RxItem {
  uint8_t data[sizeof(HandMsg)];
  int16_t len;          // -1 = wrong sender
  int8_t rssi;
  int64_t rxUs;         // esp_timer_get_time() when the radio delivered it
};

static QueueHandle_t s_queue = nullptr;
static uint32_t s_overflow = 0;   // touched with atomics: the callback runs on the other core
static uint32_t s_hbSkipped = 0;  // heartbeats skipped to keep room for steps and presses
static uint8_t s_allowed[6];
static bool s_filter = false;
static volatile HandRawFilter s_rawFilter = nullptr;

void HandReceiver::setRawFilter(HandRawFilter f) { s_rawFilter = f; }

// Runs in the Wi-Fi task: copy and leave. No Serial, no game logic here.
#if ESP_IDF_VERSION_MAJOR >= 5
static void onRecv(const esp_now_recv_info_t* info, const uint8_t* data, int len) {
  const uint8_t* mac = info->src_addr;
  const int8_t rssi = info->rx_ctrl ? (int8_t)info->rx_ctrl->rssi : 0;
#else
static void onRecv(const uint8_t* mac, const uint8_t* data, int len) {
  const int8_t rssi = 0;
#endif
  const int64_t rxUs = esp_timer_get_time();
  const HandRawFilter raw = s_rawFilter;
  if (raw && raw(mac, data, len)) return;    // e.g. a developer ping: not a hand message
  if (!s_queue) return;
  RxItem it;
  it.rssi = rssi;
  it.rxUs = rxUs;
  if (s_filter && memcmp(mac, s_allowed, 6) != 0) {
    it.len = -1;
  } else {
    it.len = (int16_t)len;
    memcpy(it.data, data, len < (int)sizeof(HandMsg) ? len : sizeof(HandMsg));
  }
  // Byte 3 of a HandMsg is its type. Skip a heartbeat when the queue is nearly
  // full, so the free places are kept for Steps and Presses.
  if (it.len == (int16_t)sizeof(HandMsg) && it.data[3] == HAND_MSG_HEARTBEAT &&
      uxQueueSpacesAvailable(s_queue) <= HAND_RX_RESERVE) {
    __atomic_fetch_add(&s_hbSkipped, 1, __ATOMIC_RELAXED);
    return;
  }
  if (xQueueSend(s_queue, &it, 0) != pdTRUE) __atomic_fetch_add(&s_overflow, 1, __ATOMIC_RELAXED);
}

bool HandReceiver::begin(const uint8_t* allowedMac) {
  if (allowedMac) {
    memcpy(s_allowed, allowedMac, 6);
    s_filter = true;
  }
  if (!s_queue) s_queue = xQueueCreate(HAND_RX_QUEUE_LEN, sizeof(RxItem));

  // ESP-NOW needs the Wi-Fi radio on. Keep whatever mode the sketch chose
  // (STA for Firebase, AP+STA for the local page); only turn it on if off.
  if (WiFi.getMode() == WIFI_OFF) WiFi.mode(WIFI_STA);
  if (WiFi.status() != WL_CONNECTED) {
    esp_wifi_set_channel(HAND_ESPNOW_CHANNEL, WIFI_SECOND_CHAN_NONE);
  }
  WiFi.setSleep(false);   // modem sleep makes the console miss messages

  if (esp_now_init() != ESP_OK) {
    Serial.println("[hand] esp_now_init FAILED");
    return false;
  }
  esp_now_register_recv_cb(onRecv);
  Serial.printf("[hand] console MAC %s  <- type 'mac %s' on the hand unit\n",
                WiFi.macAddress().c_str(), WiFi.macAddress().c_str());
  Serial.printf("[hand] listening on channel %u%s\n", channel(),
                WiFi.status() == WL_CONNECTED ? " (the router's channel)" : "");
  return true;
}

uint8_t HandReceiver::channel() const {
  uint8_t ch = 0;
  wifi_second_chan_t second;
  esp_wifi_get_channel(&ch, &second);
  return ch;
}

InputEvent HandReceiver::poll(uint32_t nowMs) {
  const uint32_t n = __atomic_exchange_n(&s_overflow, 0, __ATOMIC_RELAXED);
  if (n) tracker_.onQueueOverflow(n);
  RxItem it;
  while (s_queue && xQueueReceive(s_queue, &it, 0) == pdTRUE) {
    if (it.len < 0) { tracker_.onWrongSender(); continue; }
    if (!handMsgValid(it.data, it.len)) { tracker_.onInvalid(); continue; }
    HandMsg m;
    memcpy(&m, it.data, sizeof(m));
    lastRssi_ = it.rssi;
    lastRxUs_ = it.rxUs;
    if (it.rssi != 0 && (worstRssi_ == 0 || it.rssi < worstRssi_)) worstRssi_ = it.rssi;
    const InputEvent e = tracker_.onMessage(m, nowMs);
    if (e != InputEvent::None) {
#if HAND_LOG_EVENTS
      Serial.printf("[hand] %s %s  seq=%lu%s rssi=%d\n", handMsgTypeName(m.type),
                    handDirName(m.dir), (unsigned long)m.seq, m.retry ? " (resend)" : "", it.rssi);
#endif
      return e;   // one event per call, in arrival order
    }
  }
  tracker_.update(nowMs);
  return InputEvent::None;
}

void HandReceiver::printStatus(uint32_t nowMs) const {
  const HandRxStats& s = tracker_.stats();
  const HandMsg& m = tracker_.last();
  Serial.printf("[hand] link %s, last message %lu ms ago, channel %u, rssi %d dBm (worst %d)\n",
                tracker_.connected() ? "UP" : "DOWN",
                (unsigned long)tracker_.msSinceLastMessage(nowMs), channel(), lastRssi_, worstRssi_);
  Serial.printf("[hand] received %lu (steps %lu, presses %lu, heartbeats %lu)\n",
                (unsigned long)s.received, (unsigned long)s.steps, (unsigned long)s.presses,
                (unsigned long)s.heartbeats);
  Serial.printf("[hand] duplicates dropped %lu, missing seq %lu (while link up %lu), hand restarts %lu\n",
                (unsigned long)s.duplicates, (unsigned long)s.missing, (unsigned long)s.missingWhileUp,
                (unsigned long)s.handRestarts);
  Serial.printf("[hand] link losses %lu, reconnects %lu, invalid %lu, other sender %lu, queue overflow %lu\n",
                (unsigned long)s.linkLosses, (unsigned long)s.reconnects, (unsigned long)s.invalid,
                (unsigned long)s.wrongSender, (unsigned long)s.queueOverflow);
  Serial.printf("[hand] heartbeats skipped to keep room for steps/presses %lu (counted in missing seq)\n",
                (unsigned long)__atomic_load_n(&s_hbSkipped, __ATOMIC_RELAXED));
  if (s.received) {
    Serial.printf("[hand] hand says: pitch %+.1f roll %+.1f, sensor %s, calibrated %s, button %s, "
                  "its channel %u, gave up on %u messages\n",
                  m.pitchCdeg / 100.0f, m.rollCdeg / 100.0f,
                  (m.status & HAND_STATUS_SENSOR_OK) ? "ok" : "MISSING",
                  (m.status & HAND_STATUS_CALIBRATED) ? "yes" : "no", m.buttonDown ? "down" : "up",
                  m.channel, m.txFailures);
  }
}
