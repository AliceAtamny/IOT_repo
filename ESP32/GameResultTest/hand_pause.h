#pragma once
/* =====================================================================
 * hand_pause.h · IoT Escape Box console · what a lost hand-unit link does
 * to the game (protocol §4). Pure logic, no Arduino: PC-tested
 * (Unit Tests/hand_pause_test.cpp). Used by EscapeBoxConsole.ino.
 *
 *  - Link lost while RUNNING -> PAUSED at once (timer and robot freeze).
 *    Lost while WAIT_READY -> stays WAIT_READY (its button cannot confirm now).
 *  - Link back -> an auto-paused game moves to WAIT_READY: play continues only
 *    after a NEW press of the hand-unit button (the existing RESUME path).
 *    A facilitator's own PAUSE is never resumed by the link coming back.
 *  - Stale input: a press made before the link came back (a radio resend, or
 *    one queued during the outage) is ignored. Every hand message carries the
 *    hand unit's bootId and the uptime when it was created, so "before" is
 *    decided on the hand unit's own clock, never compared with the console's.
 *  - Steps move the robot only while RUNNING, so they need no extra rule;
 *    duplicates are already dropped by sequence number (HandLinkTracker).
 * State: any enum class with IDLE, RUNNING, PAUSED, WAIT_READY, ENDED.
 * ===================================================================== */
#include <stdint.h>

template <class State>
struct HandPause {
  bool paused = false;        // the current pause was caused by the lost link
  bool gate = false;          // presses must be newer than the reconnecting message
  uint32_t boot = 0, uptime = 0;

  /** The link was lost. Returns true when a running game was paused now. */
  bool lost(State &s) {
    if (s == State::RUNNING) { s = State::PAUSED; paused = true; return true; }
    if (s == State::WAIT_READY) paused = true;
    return false;
  }
  /** The link is back; bootId/uptimeMs of the message that brought it back.
   *  Returns true when the game moved to WAIT_READY. */
  bool up(State &s, uint32_t bootId, uint32_t uptimeMs) {
    gate = true; boot = bootId; uptime = uptimeMs;
    if (paused && s == State::PAUSED) { s = State::WAIT_READY; return true; }
    return false;
  }
  /** A press from the hand unit: true when it was made after the reconnection. */
  bool pressFresh(uint32_t bootId, uint32_t uptimeMs) {
    if (!gate) return true;
    if (bootId == boot && (int32_t)(uptimeMs - uptime) <= 0) return false;
    gate = false;
    return true;
  }
  /** The game started, continued (RUNNING), ended or was reset. */
  void clear() { paused = false; }
};
