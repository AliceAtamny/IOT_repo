// =============================================================================
//  HandLinkTracker.h  -  console side: hand unit messages -> game input
//
//  Pure logic, no radio: unit tested on the PC (HandUnit/test/).
//  HandReceiver feeds it the messages that came over ESP-NOW.
//
//   - Duplicates (a resend whose first copy did arrive) are dropped by seq,
//     so a resend can never become a double step.
//   - Gaps in seq = lost messages. Counted, and split into "lost while the
//     link was up" (the number to report) and "lost during a dropout".
//   - A new bootId = the hand unit restarted: its seq starts again at 1.
//   - No message for linkTimeoutMs = link lost (story 15: the game should
//     pause). The next message = link back (counted as a reconnection).
//   - Step -> NavUp / NavDown / NavLeft / NavRight, Press -> Confirm.
// =============================================================================
#pragma once
#include <stdint.h>

#include "common_types.h"
#include "hand_link_protocol.h"

struct HandRxStats {
  uint32_t received = 0;        // valid messages from our hand unit
  uint32_t duplicates = 0;      // same seq again (resends): dropped
  uint32_t missing = 0;         // seq numbers never seen
  uint32_t missingWhileUp = 0;  // ... of which while the link was up
  uint32_t steps = 0;
  uint32_t presses = 0;
  uint32_t heartbeats = 0;
  uint32_t handRestarts = 0;
  uint32_t linkLosses = 0;
  uint32_t reconnects = 0;
  uint32_t invalid = 0;         // wrong size / magic / group / version
  uint32_t wrongSender = 0;     // filtered out by MAC
  uint32_t queueOverflow = 0;   // radio queue was full (loop() too slow)
};

class HandLinkTracker {
 public:
  enum class LinkChange : uint8_t { None, Connected, Lost };

  explicit HandLinkTracker(uint32_t linkTimeoutMs = 1000) : timeoutMs_(linkTimeoutMs) {}

  // A message that passed handMsgValid(). Returns the game event it carries
  // (InputEvent::None for heartbeats and duplicates).
  InputEvent onMessage(const HandMsg& m, uint32_t nowMs);
  void onInvalid() { stats_.invalid++; }
  void onWrongSender() { stats_.wrongSender++; }
  void onQueueOverflow(uint32_t n) { stats_.queueOverflow += n; }

  // Call every loop(): notices a lost link.
  void update(uint32_t nowMs);
  // Returns Connected / Lost once per change, otherwise None.
  LinkChange takeLinkChange() { LinkChange c = change_; change_ = LinkChange::None; return c; }

  bool connected() const { return connected_; }
  uint32_t msSinceLastMessage(uint32_t nowMs) const { return everHeard_ ? nowMs - lastRxMs_ : 0xFFFFFFFF; }
  const HandMsg& last() const { return last_; }   // latest tilt, status, channel (technician mode)
  const HandRxStats& stats() const { return stats_; }
  void resetStats() { stats_ = HandRxStats(); }

  static InputEvent toInputEvent(const HandMsg& m);

 private:
  uint32_t timeoutMs_;
  bool everHeard_ = false, connected_ = false;
  uint32_t bootId_ = 0, lastSeq_ = 0, lastRxMs_ = 0;
  HandMsg last_{};
  HandRxStats stats_;
  LinkChange change_ = LinkChange::None;
};
