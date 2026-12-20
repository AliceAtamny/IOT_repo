#include "TiltStepDetector.h"

#include <math.h>

void TiltStepDetector::reset(uint32_t nowMs) {
  state_ = State::WaitCentre;
  candidate_ = HAND_DIR_NONE;
  since_ = nowMs;
  inCentre_ = false;
}

const char* TiltStepDetector::stateName(State s) {
  switch (s) {
    case State::WaitCentre: return "WAIT_CENTRE";
    case State::Armed:      return "ARMED";
    case State::Candidate:  return "CANDIDATE";
    case State::Latched:    return "LATCHED";
  }
  return "?";
}

// Which direction (if any) the hand points to right now, past ENTER.
HandDir TiltStepDetector::classify(float pitch, float roll) const {
  const float ap = fabsf(pitch), ar = fabsf(roll);
  const float major = ap > ar ? ap : ar;
  const float minor = ap > ar ? ar : ap;
  if (major < p_.enterDeg) return HAND_DIR_NONE;
  if (major - minor < p_.dominanceDeg) return HAND_DIR_NONE;   // diagonal: ignore
  if (ap >= ar) return pitch > 0 ? HAND_DIR_UP : HAND_DIR_DOWN;
  return roll > 0 ? HAND_DIR_RIGHT : HAND_DIR_LEFT;
}

// Still tilted toward dir by more than EXIT (in the dead band or beyond)?
bool TiltStepDetector::leaning(float pitch, float roll, HandDir dir) const {
  switch (dir) {
    case HAND_DIR_UP:    return pitch > p_.exitDeg;
    case HAND_DIR_DOWN:  return pitch < -p_.exitDeg;
    case HAND_DIR_RIGHT: return roll > p_.exitDeg;
    case HAND_DIR_LEFT:  return roll < -p_.exitDeg;
    default:             return false;
  }
}

HandDir TiltStepDetector::update(float pitch, float roll, uint32_t nowMs) {
  // NaN from a broken reading: treat as "not centred, no direction".
  if (pitch != pitch || roll != roll) {
    inCentre_ = false;
    if (state_ == State::Candidate) state_ = State::Armed;
    return HAND_DIR_NONE;
  }

  const bool centreNow = fabsf(pitch) < p_.exitDeg && fabsf(roll) < p_.exitDeg;
  if (centreNow && !inCentre_) since_ = nowMs;   // just entered the centre
  inCentre_ = centreNow;

  switch (state_) {
    case State::WaitCentre:
    case State::Latched:
      if (centreNow && nowMs - since_ >= p_.centreMs) state_ = State::Armed;
      return HAND_DIR_NONE;

    case State::Armed: {
      const HandDir d = classify(pitch, roll);
      if (d != HAND_DIR_NONE) {
        candidate_ = d;
        since_ = nowMs;
        state_ = State::Candidate;
        if (p_.holdMs == 0) {          // no hold time: step at once
          state_ = State::Latched;
          return d;
        }
      }
      return HAND_DIR_NONE;
    }

    case State::Candidate: {
      const HandDir d = classify(pitch, roll);
      if (d != HAND_DIR_NONE && d != candidate_) {
        // Swung to another direction: it gets its own full HOLD time.
        candidate_ = d;
        since_ = nowMs;
        return HAND_DIR_NONE;
      }
      if (d == HAND_DIR_NONE && !leaning(pitch, roll, candidate_)) {
        state_ = State::Armed;         // gave up the tilt before HOLD: no step
        return HAND_DIR_NONE;
      }
      // Still past ENTER, or dipped into the dead band for a moment (tremor):
      // the step fires on the first sample past ENTER once HOLD has passed.
      if (d == candidate_ && nowMs - since_ >= p_.holdMs) {
        state_ = State::Latched;
        return d;
      }
      return HAND_DIR_NONE;
    }
  }
  return HAND_DIR_NONE;
}
