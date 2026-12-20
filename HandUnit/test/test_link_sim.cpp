// PC simulation of the ESP-NOW link: the REAL HandLinkSender (hand unit) and the
// REAL HandLinkTracker (console) talk through a fake radio that loses packets,
// loses ACKs (so the hand resends a message that did arrive), sits on another
// channel, blacks out, and a console loop() that blocks on "cloud writes".
//   ./run_tests.sh
#include <cstdlib>
#include <deque>
#include <random>
#include <vector>

#include "minitest.h"

#include "../HandUnit/HandLinkSender.cpp"
#include "../../ESP32/HandReceiverTest/HandLinkTracker.cpp"

uint32_t g_simMillis = 1000;
bool g_simQuiet = true;
SimSerial Serial;
SimWiFi WiFi;

// ------------------------------------------------------------ fake radio ----
struct Radio {
  std::mt19937 rng{1};
  double packetLoss = 0, ackLoss = 0;
  uint8_t handChannel = 1, consoleChannel = 1;
  bool blackout = false;
  esp_now_send_cb_t cb = nullptr;
  // pending callbacks (time, status)
  std::deque<std::pair<uint32_t, esp_now_send_status_t>> cbs;
  // console radio queue (like the FreeRTOS queue in HandReceiver.cpp)
  std::deque<HandMsg> rxQueue;
  size_t rxQueueMax = 32;
  uint32_t rxOverflow = 0, airPackets = 0;
  bool broadcastMode = false;
  double u() { return std::uniform_real_distribution<double>(0, 1)(rng); }
} R;

uint32_t esp_random() { return 0x12345678u; }
esp_err_t esp_wifi_set_channel(uint8_t ch, wifi_second_chan_t) { R.handChannel = ch; return ESP_OK; }
esp_err_t esp_now_init() { return ESP_OK; }
esp_err_t esp_now_register_send_cb(esp_now_send_cb_t cb) { R.cb = cb; return ESP_OK; }
esp_err_t esp_now_add_peer(const esp_now_peer_info_t*) { return ESP_OK; }
esp_err_t esp_now_send(const uint8_t*, const uint8_t* data, size_t len) {
  R.airPackets++;
  const bool arrives = !R.blackout && R.handChannel == R.consoleChannel && R.u() >= R.packetLoss;
  if (arrives) {
    HandMsg m;
    memcpy(&m, data, len);
    if (R.rxQueue.size() < R.rxQueueMax) R.rxQueue.push_back(m); else R.rxOverflow++;
  }
  // Broadcast: the driver always says "sent". Unicast: success only with the ACK.
  bool ok = R.broadcastMode ? true : (arrives && R.u() >= R.ackLoss);
  if (R.u() < 0.02) return ESP_OK;                     // 2%: callback never comes (timeout path)
  R.cbs.push_back({g_simMillis + 2, ok ? ESP_NOW_SEND_SUCCESS : ESP_NOW_SEND_FAIL});
  return ESP_OK;
}

// ----------------------------------------------------------- simulation -----
struct Sim {
  HandLinkSender tx;
  HandLinkTracker rx{1000};
  std::vector<InputEvent> sentOrder;    // what the hand produced
  std::vector<InputEvent> gotOrder;     // what the game received
  uint32_t consoleBusyUntil = 0;        // console loop() blocked (cloud write)
  uint32_t lostEvents = 0;
  std::vector<std::pair<uint32_t, HandLinkTracker::LinkChange>> changes;

  void begin(bool broadcast, uint8_t handCh, uint8_t consoleCh) {
    R = Radio();
    R.broadcastMode = broadcast;
    R.consoleChannel = consoleCh;
    uint8_t mac[6] = {0x24, 0x6F, 0x28, 0xAA, 0xBB, 0xCC};
    if (broadcast) memset(mac, 0xFF, 6);
    tx.begin(mac, handCh);
  }

  void step() {   // 1 ms of time
    g_simMillis++;
    while (!R.cbs.empty() && R.cbs.front().first <= g_simMillis) {
      auto c = R.cbs.front(); R.cbs.pop_front();
      if (R.cb) R.cb(nullptr, c.second);
    }
    HandSnapshot snap;
    tx.update(g_simMillis, snap);
    if (g_simMillis >= consoleBusyUntil) {      // console loop() runs
      while (!R.rxQueue.empty()) {
        HandMsg m = R.rxQueue.front(); R.rxQueue.pop_front();
        if (!handMsgValid((const uint8_t*)&m, sizeof m)) { rx.onInvalid(); continue; }
        InputEvent e = rx.onMessage(m, g_simMillis);
        if (e != InputEvent::None) gotOrder.push_back(e);
      }
      rx.update(g_simMillis);
      auto c = rx.takeLinkChange();
      if (c != HandLinkTracker::LinkChange::None) changes.push_back({g_simMillis, c});
    }
  }
  void run(uint32_t ms) { for (uint32_t i = 0; i < ms; i++) step(); }

  void event(HandMsgType t, HandDir d) {
    tx.sendEvent(t, d, g_simMillis);
    HandMsg m{}; m.type = t; m.dir = d;
    sentOrder.push_back(HandLinkTracker::toInputEvent(m));
  }
  void randomEvents(int n, uint32_t gapMs, uint32_t seed) {
    std::mt19937 g(seed);
    for (int i = 0; i < n; i++) {
      int k = g() % 5;
      if (k == 4) event(HAND_MSG_PRESS, HAND_DIR_NONE);
      else event(HAND_MSG_STEP, (HandDir)(HAND_DIR_UP + k));
      run(gapMs);
    }
    run(1000);
  }
};

// Every received event must be a sent event, in the same order, never twice:
// "got" is a subsequence of "sent".
static bool isOrderedSubsequence(const std::vector<InputEvent>& got,
                                 const std::vector<InputEvent>& sent) {
  size_t j = 0;
  for (size_t i = 0; i < sent.size() && j < got.size(); i++)
    if (sent[i] == got[j]) j++;
  return j == got.size();
}

// --------------------------------------------------------------- tests ------
static void test_clean_link_exactly_once_in_order() {
  Sim s; s.begin(false, 1, 1);
  s.run(500);
  s.randomEvents(200, 150, 1);   // a tilt every 150 ms: faster than any player
  CHECK(s.gotOrder == s.sentOrder);
  CHECK(s.rx.connected());
  // a few of the 2% "no callback" cases cause a resend: dropped by seq
  CHECK_EQ(s.rx.stats().missingWhileUp, 0);
  std::printf("    200 events, %u duplicates dropped, %u heartbeats\n",
              (unsigned)s.rx.stats().duplicates, (unsigned)s.rx.stats().heartbeats);
}

static void test_lossy_link_no_double_steps() {
  Sim s; s.begin(false, 1, 1);
  R.packetLoss = 0.20; R.ackLoss = 0.20;   // very bad: 1 in 5 packets and 1 in 5 ACKs lost
  s.run(500);
  s.randomEvents(500, 150, 2);
  CHECK(isOrderedSubsequence(s.gotOrder, s.sentOrder));     // no double step, no reordering
  CHECK(s.gotOrder.size() >= s.sentOrder.size() * 97 / 100); // resends recover almost all
  CHECK(s.rx.stats().duplicates > 0);                         // ACK losses DID cause resends
  std::printf("    sent %zu, delivered %zu (%.1f%%), duplicates dropped %u, given up %u\n",
              s.sentOrder.size(), s.gotOrder.size(), 100.0 * s.gotOrder.size() / s.sentOrder.size(),
              (unsigned)s.rx.stats().duplicates, (unsigned)s.tx.stats().eventsGivenUp);
}

static void test_channel_hunt_finds_console() {
  Sim s; s.begin(false, 1, 11);            // router put the console on channel 11
  uint32_t t0 = g_simMillis;
  uint32_t upAt = 0;
  for (int i = 0; i < 10000 && !upAt; i++) { s.step(); if (s.rx.connected()) upAt = g_simMillis; }
  CHECK(upAt != 0);
  s.run(20);                               // let the ACK callback arrive
  CHECK_EQ(s.tx.channel(), 11);
  CHECK(s.tx.takeChannelFound());
  CHECK(upAt - t0 < 6000);
  std::printf("    found channel 11 after %u ms\n", (unsigned)(upAt - t0));
  s.randomEvents(20, 200, 3);
  CHECK(s.gotOrder == s.sentOrder);
}

static void test_router_changes_channel() {
  Sim s; s.begin(false, 6, 6);
  s.run(1000);
  R.consoleChannel = 3;                     // router restarted on channel 3
  s.run(6000);
  CHECK_EQ(s.tx.channel(), 3);
  CHECK(s.rx.connected());
  CHECK(s.rx.stats().reconnects >= 1);
}

static void test_blackout_drops_stale_steps_and_reconnects() {
  Sim s; s.begin(false, 1, 1);
  s.run(1000);
  R.blackout = true;                        // walked out of range / interference
  s.event(HAND_MSG_STEP, HAND_DIR_UP);      // tilted during the blackout
  s.run(3000);
  R.blackout = false;
  s.run(3000);
  CHECK(s.gotOrder.empty());                // the old step was NOT delivered 3 s late
  CHECK_EQ(s.tx.stats().eventsTooOld + s.tx.stats().eventsGivenUp, 1);
  CHECK(s.rx.connected());
  CHECK_EQ(s.rx.stats().linkLosses, 1);
  CHECK_EQ(s.rx.stats().reconnects, 1);
  bool sawLost = false, sawBack = false;
  for (auto& c : s.changes) {
    if (c.second == HandLinkTracker::LinkChange::Lost) sawLost = true;
    if (c.second == HandLinkTracker::LinkChange::Connected && sawLost) sawBack = true;
  }
  CHECK(sawLost && sawBack);
  s.event(HAND_MSG_STEP, HAND_DIR_LEFT);    // works again afterwards
  s.run(300);
  CHECK_EQ(s.gotOrder.size(), 1);
}

static void test_console_blocked_by_cloud_write() {
  Sim s; s.begin(false, 1, 1);
  s.run(1000);
  for (int k = 0; k < 10; k++) {            // ten 1.5 s blocking Firebase writes
    s.consoleBusyUntil = g_simMillis + 1500;
    s.event(HAND_MSG_STEP, HAND_DIR_RIGHT);
    s.run(700);
    s.event(HAND_MSG_PRESS, HAND_DIR_NONE);
    s.run(900);
  }
  s.run(1000);
  CHECK(s.gotOrder == s.sentOrder);         // all delivered, in order, once
  CHECK_EQ(s.rx.stats().linkLosses, 0);     // a slow loop() is not a lost hand
  CHECK_EQ(R.rxOverflow, 0);
}

static void test_broadcast_mode() {
  Sim s; s.begin(true, 1, 1);
  R.packetLoss = 0.10;
  s.run(500);
  s.randomEvents(100, 200, 4);
  CHECK(isOrderedSubsequence(s.gotOrder, s.sentOrder));
  CHECK(s.gotOrder.size() >= 97);           // 3 copies each: 1 - 0.1^3
  CHECK(s.rx.stats().duplicates >= 150);    // the extra copies were dropped
}

int main() {
  std::printf("== ESP-NOW link simulation (real sender + real tracker, fake radio) ==\n");
  RUN(test_clean_link_exactly_once_in_order);
  RUN(test_lossy_link_no_double_steps);
  RUN(test_channel_hunt_finds_console);
  RUN(test_router_changes_channel);
  RUN(test_blackout_drops_stale_steps_and_reconnects);
  RUN(test_console_blocked_by_cloud_write);
  RUN(test_broadcast_mode);
  return TEST_SUMMARY();
}
