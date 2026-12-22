// =============================================================================
//  HandReceiver.h  -  console side ESP-NOW receiver for the hand unit
//
//  FOR NUR: copy these 6 files into the game sketch folder:
//     HandReceiver.h/.cpp, HandLinkTracker.h/.cpp, hand_link_protocol.h
//     (common_types.h is already there)
//  then:
//     HandReceiver hand;
//     setup():  ...Wi-Fi setup first (if any)...   hand.begin();
//     loop():   for (InputEvent e; (e = hand.poll(millis())) != InputEvent::None;)
//                 maze.handleInput(e, millis());      // NavUp/Down/Left/Right, Confirm
//               switch (hand.takeLinkChange()) { case Lost: pause...; case Connected: ... }
//
//  Wi-Fi + ESP-NOW together (Alice's page and Firebase run on this board):
//   - ESP-NOW uses the channel of the router the console is connected to. The
//     hand unit finds that channel by itself (unicast mode).
//   - Call WiFi.setSleep(false) after WiFi.begin(): with modem sleep on, the
//     console misses ESP-NOW messages while connected.
//   - Call hand.begin() AFTER WiFi.mode()/WiFi.begin(). Never call
//     WiFi.mode(WIFI_OFF) later, it stops ESP-NOW too.
//   - The radio callback only copies the message into a queue; all the work
//     happens in poll(), in loop(). A blocking Firebase call just lets the
//     queue fill up (32 messages = 6 s of heartbeats) and nothing is lost.
// =============================================================================
#pragma once
#include <Arduino.h>

#include "HandLinkTracker.h"
#include "common_types.h"
#include "hand_link_protocol.h"

// These may be set in config_parameters.h (include it before this file).
#ifndef HAND_ESPNOW_CHANNEL
#define HAND_ESPNOW_CHANNEL     1      // used only while the console is NOT on Wi-Fi
#endif
#ifndef HAND_LINK_TIMEOUT_MS
#define HAND_LINK_TIMEOUT_MS    1000   // no message this long = hand unit lost (story 15)
#endif
#ifndef HAND_RX_QUEUE_LEN
#define HAND_RX_QUEUE_LEN       64
#endif
// Places kept free for Steps and Presses: when fewer than this are left,
// heartbeats are skipped (they only say "alive"), so a long blocking cloud
// call can never push a real move or Confirm out of the queue.
#ifndef HAND_RX_RESERVE
#define HAND_RX_RESERVE         24
#endif
#ifndef HAND_LOG_EVENTS
#define HAND_LOG_EVENTS         1      // 1 = print every step / press on Serial
#endif

// A packet filter that runs FIRST in the radio callback (Wi-Fi task: copy-only,
// no Serial). Return true when the packet was handled and is not a hand message,
// e.g. espNowPerfHandleRx() for the developer-only ESP-NOW ping (DEBUG_MODE).
// One receive callback per board: this is how other ESP-NOW users share it.
typedef bool (*HandRawFilter)(const uint8_t* mac, const uint8_t* data, int len);

class HandReceiver {
 public:
  // Install before or after begin(); nullptr removes it.
  static void setRawFilter(HandRawFilter f);
  // allowedMac = only accept this hand unit (nullptr = any board of group 6).
  bool begin(const uint8_t* allowedMac = nullptr);

  // Call every loop(), repeatedly until it returns InputEvent::None.
  InputEvent poll(uint32_t nowMs);

  HandLinkTracker::LinkChange takeLinkChange() { return tracker_.takeLinkChange(); }
  bool connected() const { return tracker_.connected(); }
  const HandLinkTracker& tracker() const { return tracker_; }
  HandLinkTracker& tracker() { return tracker_; }
  int8_t lastRssi() const { return lastRssi_; }   // signal strength, dBm (range test)
  // When the radio delivered the message whose event poll() just returned:
  // esp_timer_get_time() microseconds, this board's clock (developer timing).
  int64_t lastRxUs() const { return lastRxUs_; }
  int8_t worstRssi() const { return worstRssi_; }
  uint8_t channel() const;
  void printStatus(uint32_t nowMs) const;          // technician mode / 's' key

 private:
  HandLinkTracker tracker_{HAND_LINK_TIMEOUT_MS};
  int8_t lastRssi_ = 0, worstRssi_ = 0;
  int64_t lastRxUs_ = 0;
};
