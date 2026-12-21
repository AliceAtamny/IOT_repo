#include "HandLinkSender.h"

#include <WiFi.h>
#include <esp_idf_version.h>
#include <esp_now.h>
#include <esp_random.h>
#include <esp_wifi.h>
#if DEBUG_MODE
#include <esp_timer.h>
#include "perf_metrics.h"   // copied from ESP32/ by tools/build_website.py
#endif

// The send callback runs in the Wi-Fi task: it only sets these flags.
static volatile bool s_cbDone = false;
static volatile bool s_cbOk = false;
#if DEBUG_MODE
static volatile int64_t s_cbAtUs = 0;   // when the radio reported the result (µs, this board)
static inline int64_t nowUs() { return esp_timer_get_time(); }
#else
static inline int64_t nowUs() { return 0; }
#endif

#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 5, 0)
static void onSent(const esp_now_send_info_t*, esp_now_send_status_t status) {
#else
static void onSent(const uint8_t*, esp_now_send_status_t status) {
#endif
#if DEBUG_MODE
  s_cbAtUs = esp_timer_get_time();
#endif
  s_cbOk = (status == ESP_NOW_SEND_SUCCESS);
  s_cbDone = true;
}

bool HandLinkSender::begin(const uint8_t consoleMac[6], uint8_t channel) {
  memcpy(mac_, consoleMac, 6);
  broadcast_ = true;
  for (int i = 0; i < 6; i++) if (mac_[i] != 0xFF) broadcast_ = false;
  channel_ = (channel >= 1 && channel <= 13) ? channel : 1;
  bootId_ = esp_random() | 1;   // never 0
  beginMs_ = millis();

  WiFi.mode(WIFI_STA);
  WiFi.disconnect();            // the hand unit never joins a network
  esp_wifi_set_ps(WIFI_PS_NONE);
  esp_wifi_set_channel(channel_, WIFI_SECOND_CHAN_NONE);

  if (esp_now_init() != ESP_OK) {
    Serial.println("[link] esp_now_init FAILED");
    return false;
  }
  esp_now_register_send_cb(onSent);

  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, mac_, 6);
  peer.channel = 0;             // 0 = "the current channel", so hopping needs no re-add
  peer.encrypt = false;
  peer.ifidx = WIFI_IF_STA;
  if (esp_now_add_peer(&peer) != ESP_OK) {
    Serial.println("[link] esp_now_add_peer FAILED");
    return false;
  }
  Serial.printf("[link] hand MAC %s, console %02X:%02X:%02X:%02X:%02X:%02X (%s), channel %u\n",
                WiFi.macAddress().c_str(), mac_[0], mac_[1], mac_[2], mac_[3], mac_[4], mac_[5],
                broadcast_ ? "BROADCAST, no delivery check" : "unicast", channel_);
  return true;
}

void HandLinkSender::setChannel(uint8_t ch) {
  if (ch < 1 || ch > 13) return;
  channel_ = ch;
  esp_wifi_set_channel(channel_, WIFI_SECOND_CHAN_NONE);
}

void HandLinkSender::hopChannel() {
  setChannel(channel_ % 13 + 1);
  stats_.channelHops++;
}

bool HandLinkSender::linked(uint32_t nowMs) const {
  if (broadcast_) return true;   // we cannot know: assume yes
  return lastAckMs_ != 0 && nowMs - lastAckMs_ < LINK_LOST_MS;
}

bool HandLinkSender::sendEvent(HandMsgType type, HandDir dir, uint32_t nowMs) {
  if (qCount_ >= kQueue) {
    stats_.queueFull++;
    return false;
  }
  q_[(qHead_ + qCount_) % kQueue] = Pending{type, dir, nowMs, nowUs()};
  qCount_++;
  return true;
}

void HandLinkSender::transmit(uint32_t nowMs) {
  // Fresh values in every (re)send, so the console always sees the latest tilt.
  msg_.channel = channel_;
  msg_.status = snap_.status;
  msg_.buttonDown = snap_.buttonDown ? 1 : 0;
  msg_.pitchCdeg = (int16_t)constrain(snap_.pitchDeg * 100.0f, -32000.0f, 32000.0f);
  msg_.rollCdeg = (int16_t)constrain(snap_.rollDeg * 100.0f, -32000.0f, 32000.0f);
  msg_.txFailures = txFailures_;

  s_cbDone = false;
  txAtUs_ = nowUs();
#if DEBUG_MODE
  // first attempt of a step/press: tilt or button decided -> handed to the radio
  if (inFlightIsEvent_ && msg_.retry == 0) perfRecordSince(PERF_HAND_DETECT_TO_SEND, q_[qHead_].createdUs);
#endif
  esp_err_t err = esp_now_send(mac_, (const uint8_t*)&msg_, sizeof(msg_));
  stats_.sent++;
  if (msg_.retry > 0) stats_.resends++;
  inFlight_ = true;
  waitingRetry_ = false;
  txAtMs_ = nowMs;
  lastTxMs_ = nowMs;
  if (err != ESP_OK) {          // not even queued by the driver: count as a failure now
    s_cbDone = true;
    s_cbOk = false;
  }
}

void HandLinkSender::finishInFlight(bool success) {
  inFlight_ = false;
  if (inFlightIsEvent_) {
    // the event at the head of the queue is the one in flight
    qHead_ = (qHead_ + 1) % kQueue;
    qCount_--;
    if (success) stats_.eventsDelivered++;
    else { stats_.eventsGivenUp++; txFailures_++; }
  }
  inFlightIsEvent_ = false;
}

void HandLinkSender::update(uint32_t nowMs, const HandSnapshot& snap) {
  snap_ = snap;

  // ---- 1. result of the message in the air ---------------------------------
  if (inFlight_ && !waitingRetry_) {
    bool done = s_cbDone;
    bool ok = s_cbOk;
    if (!done && nowMs - txAtMs_ >= TX_ACK_TIMEOUT_MS) { done = true; ok = false; }
    if (done) {
      if (broadcast_) {
        // No ACK in broadcast: repeat events a fixed number of times.
        if (inFlightIsEvent_ && msg_.retry + 1 < BROADCAST_REPEATS) {
          waitingRetry_ = true;
        } else {
          finishInFlight(true);
        }
      } else if (ok) {
#if DEBUG_MODE
        // the console's radio acknowledged this attempt (callback time, not loop time)
        const int64_t ackUs = s_cbAtUs;
        perfRecordUs(PERF_HAND_TX_TO_ACK, ackUs - txAtUs_);
        if (inFlightIsEvent_) perfRecordUs(PERF_HAND_EVENT_TO_ACK, ackUs - q_[qHead_].createdUs);
#endif
        stats_.acked++;
        lastAckMs_ = nowMs;
        if (hunting_) {
          hunting_ = false;
          channelFound_ = true;
          Serial.printf("[link] console found on channel %u\n", channel_);
        }
        finishInFlight(true);
      } else if (msg_.retry < maxRetries_ &&
                 nowMs - q_[qHead_].createdMs < EVENT_MAX_AGE_MS) {
        waitingRetry_ = true;    // resend the same seq after a short gap
      } else {
        finishInFlight(false);
        // Channel hunt: no confirmation for a long time -> try the next channel.
        if (!broadcast_ && nowMs - (lastAckMs_ ? lastAckMs_ : beginMs_) >= CHANNEL_HUNT_MS &&
            nowMs - lastFailHopMs_ >= HEARTBEAT_MS) {
          if (!hunting_) Serial.println("[link] console not answering: searching channels");
          hunting_ = true;
          lastFailHopMs_ = nowMs;
          hopChannel();
        }
      }
    }
  }
  if (inFlight_ && waitingRetry_) {
    if (nowMs - txAtMs_ >= TX_RETRY_GAP_MS) {
      msg_.retry++;
      transmit(nowMs);
    }
    return;
  }
  if (inFlight_) return;

  // ---- 2. next event, dropping the ones that are too old -------------------
  while (qCount_ > 0 && nowMs - q_[qHead_].createdMs >= EVENT_MAX_AGE_MS) {
    Serial.printf("[link] dropped a %s %s: older than %u ms (link down?)\n",
                  handMsgTypeName(q_[qHead_].type), handDirName(q_[qHead_].dir), EVENT_MAX_AGE_MS);
    qHead_ = (qHead_ + 1) % kQueue;
    qCount_--;
    stats_.eventsTooOld++;
    txFailures_++;
  }

  if (qCount_ > 0) {
    const Pending& p = q_[qHead_];
    msg_ = HandMsg{};
    msg_.magic = HAND_PROTOCOL_MAGIC;
    msg_.version = HAND_PROTOCOL_VERSION;
    msg_.group = HAND_GROUP_ID;
    msg_.type = p.type;
    msg_.dir = p.dir;
    msg_.bootId = bootId_;
    msg_.seq = ++seq_;
    msg_.uptimeMs = p.createdMs;
    msg_.retry = 0;
    inFlightIsEvent_ = true;
    maxRetries_ = TX_MAX_RETRIES;
    transmit(nowMs);
    return;
  }

  // ---- 3. heartbeat when idle ----------------------------------------------
  if (nowMs - lastTxMs_ >= HEARTBEAT_MS) {
    msg_ = HandMsg{};
    msg_.magic = HAND_PROTOCOL_MAGIC;
    msg_.version = HAND_PROTOCOL_VERSION;
    msg_.group = HAND_GROUP_ID;
    msg_.type = HAND_MSG_HEARTBEAT;
    msg_.dir = HAND_DIR_NONE;
    msg_.bootId = bootId_;
    msg_.seq = ++seq_;
    msg_.uptimeMs = nowMs;
    inFlightIsEvent_ = false;
    maxRetries_ = 0;             // a lost heartbeat is simply replaced by the next one
    transmit(nowMs);
  }
}

void HandLinkSender::printStatus(uint32_t nowMs) const {
  Serial.printf("[link] mode=%s channel=%u %s seq=%lu boot=%08lX\n",
                broadcast_ ? "broadcast" : "unicast", channel_,
                broadcast_ ? "(no ACK in broadcast)"
                           : (linked(nowMs) ? "LINK OK" : (hunting_ ? "SEARCHING" : "NO LINK")),
                (unsigned long)seq_, (unsigned long)bootId_);
  Serial.printf("[link] sent=%lu acked=%lu resends=%lu delivered=%lu gaveUp=%lu tooOld=%lu queueFull=%lu hops=%lu\n",
                (unsigned long)stats_.sent, (unsigned long)stats_.acked, (unsigned long)stats_.resends,
                (unsigned long)stats_.eventsDelivered, (unsigned long)stats_.eventsGivenUp,
                (unsigned long)stats_.eventsTooOld, (unsigned long)stats_.queueFull,
                (unsigned long)stats_.channelHops);
}
