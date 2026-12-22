// =============================================================================
//  HandLinkSender.h  -  ESP-NOW transmitter of the hand unit
//
//  - One message in the air at a time, so the console gets them IN ORDER.
//  - Step / Press: up to TX_MAX_RETRIES resends with the SAME seq until the
//    console's radio confirms it (ESP-NOW unicast ACK). The console drops the
//    duplicates, so a resend can never become a double step.
//  - A step that could not be delivered within EVENT_MAX_AGE_MS is dropped:
//    a late step is worse than a lost one (the player already moved on).
//  - Heartbeat every HEARTBEAT_MS when idle (link check, story 15).
//  - Channel hunt (unicast only): when nothing was confirmed for
//    CHANNEL_HUNT_MS, every heartbeat tries the next channel 1..13 until the
//    console answers. Needed because the console's channel is the channel of
//    the router it is connected to, and that can change.
//  - Broadcast mode (console MAC = FF:FF:FF:FF:FF:FF): no setup needed, but
//    no confirmation: each event is sent BROADCAST_REPEATS times instead.
// =============================================================================
#pragma once
#include <Arduino.h>

#include "hand_config.h"
#include "hand_link_protocol.h"

// What the sketch tells the sender about the hand, copied into every message.
struct HandSnapshot {
  float pitchDeg = 0, rollDeg = 0;
  uint8_t status = 0;        // HAND_STATUS_* bits
  bool buttonDown = false;
};

struct HandLinkStats {
  uint32_t sent = 0;          // radio transmissions (including resends)
  uint32_t acked = 0;         // confirmed by the console (unicast)
  uint32_t resends = 0;
  uint32_t eventsDelivered = 0;
  uint32_t eventsGivenUp = 0; // retries used up
  uint32_t eventsTooOld = 0;  // dropped because older than EVENT_MAX_AGE_MS
  uint32_t queueFull = 0;
  uint32_t channelHops = 0;
};

class HandLinkSender {
 public:
  bool begin(const uint8_t consoleMac[6], uint8_t channel);
  void update(uint32_t nowMs, const HandSnapshot& snap);

  // Queue a Step or a Press. Returns false if the queue is full.
  bool sendEvent(HandMsgType type, HandDir dir, uint32_t nowMs);

  bool broadcastMode() const { return broadcast_; }
  bool linked(uint32_t nowMs) const;   // unicast: ACK seen recently
  uint8_t channel() const { return channel_; }
  // True once after the hunt found the console on a new channel (save it).
  bool takeChannelFound() { bool f = channelFound_; channelFound_ = false; return f; }
  void setChannel(uint8_t ch);         // manual change (Serial 'ch')
  const HandLinkStats& stats() const { return stats_; }
  uint32_t bootId() const { return bootId_; }
  uint32_t lastSeq() const { return seq_; }
  uint32_t msSinceAck(uint32_t nowMs) const { return lastAckMs_ ? nowMs - lastAckMs_ : 0xFFFFFFFF; }
  void printStatus(uint32_t nowMs) const;

 private:
  struct Pending { HandMsgType type; HandDir dir; uint32_t createdMs; int64_t createdUs; };
  static constexpr uint8_t kQueue = 8;

  void transmit(uint32_t nowMs);
  void finishInFlight(bool success);
  void hopChannel();

  uint8_t mac_[6] = {0};
  bool broadcast_ = true;
  uint8_t channel_ = 1;
  uint32_t bootId_ = 0, seq_ = 0;

  Pending q_[kQueue];
  uint8_t qHead_ = 0, qCount_ = 0;

  // in-flight message
  bool inFlight_ = false, waitingRetry_ = false;
  bool inFlightIsEvent_ = false;
  HandMsg msg_{};
  uint8_t maxRetries_ = 0;
  uint32_t txAtMs_ = 0;
  int64_t txAtUs_ = 0;          // DEBUG_MODE: this attempt's esp_now_send() (esp_timer, µs)

  HandSnapshot snap_;
  uint32_t lastTxMs_ = 0, lastAckMs_ = 0, lastFailHopMs_ = 0, beginMs_ = 0;
  bool channelFound_ = false, hunting_ = false;
  uint16_t txFailures_ = 0;
  HandLinkStats stats_;
};
