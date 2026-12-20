#include "HandLinkTracker.h"

InputEvent HandLinkTracker::toInputEvent(const HandMsg& m) {
  if (m.type == HAND_MSG_PRESS) return InputEvent::Confirm;
  if (m.type != HAND_MSG_STEP) return InputEvent::None;
  switch (m.dir) {
    case HAND_DIR_UP:    return InputEvent::NavUp;
    case HAND_DIR_DOWN:  return InputEvent::NavDown;
    case HAND_DIR_LEFT:  return InputEvent::NavLeft;
    case HAND_DIR_RIGHT: return InputEvent::NavRight;
    default:             return InputEvent::None;
  }
}

InputEvent HandLinkTracker::onMessage(const HandMsg& m, uint32_t nowMs) {
  const bool wasUp = connected_ && nowMs - lastRxMs_ < timeoutMs_;

  if (!everHeard_ || m.bootId != bootId_) {
    if (everHeard_) stats_.handRestarts++;   // seq starts again at 1
    bootId_ = m.bootId;
    lastSeq_ = 0;
  } else if (m.seq <= lastSeq_) {
    stats_.duplicates++;                     // a resend we already have (or very late)
    lastRxMs_ = nowMs;                       // still proves the link is alive
    return InputEvent::None;
  }

  if (lastSeq_ != 0 && m.seq > lastSeq_ + 1) {
    const uint32_t gap = m.seq - lastSeq_ - 1;
    stats_.missing += gap;
    if (wasUp) stats_.missingWhileUp += gap;
  }
  lastSeq_ = m.seq;
  lastRxMs_ = nowMs;
  last_ = m;
  stats_.received++;

  if (!connected_) {
    connected_ = true;
    if (everHeard_) stats_.reconnects++;
    change_ = LinkChange::Connected;
  }
  everHeard_ = true;

  switch (m.type) {
    case HAND_MSG_STEP:      stats_.steps++; break;
    case HAND_MSG_PRESS:     stats_.presses++; break;
    case HAND_MSG_HEARTBEAT: stats_.heartbeats++; break;
  }
  return toInputEvent(m);
}

void HandLinkTracker::update(uint32_t nowMs) {
  if (connected_ && nowMs - lastRxMs_ >= timeoutMs_) {
    connected_ = false;
    stats_.linkLosses++;
    change_ = LinkChange::Lost;
  }
}
