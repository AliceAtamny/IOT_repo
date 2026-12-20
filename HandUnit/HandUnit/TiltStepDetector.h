// =============================================================================
//  TiltStepDetector.h  -  turns hand tilt into single maze steps
//
//  Pure logic, no hardware: it is unit tested on the PC (HandUnit/test/).
//
//  Rule (team plan, page 4): ONE step per tilt, and the next step only after
//  the hand came back to the centre.
//
//        centre zone       dead band        step zone
//    |----- EXIT ------|---------------|--- ENTER ---->  degrees from rest
//
//   ARMED     hand is in the centre. A tilt past ENTER on one axis that
//             stays tilted that way HOLD ms gives one step, then LATCHED.
//             (Short dips into the dead band are allowed, for tremor; a
//             return inside EXIT before HOLD cancels it: a bump, no step.)
//   LATCHED   no more steps, however long the hand stays tilted. When both
//             axes are back inside EXIT for CENTRE ms, it is ARMED again.
//
//  The gap between ENTER and EXIT (hysteresis) stops a hand that shakes
//  around the threshold from making several steps. HOLD ignores short bumps.
//  DOMINANCE rejects diagonals: the main axis must beat the other one.
//  After start() and after a recalibration the detector waits for the
//  centre first, so a hand that is already tilted makes no step.
// =============================================================================
#pragma once
#include <stdint.h>

#include "hand_link_protocol.h"   // HandDir

struct TiltParams {
  float enterDeg = 20.0f;
  float exitDeg = 10.0f;
  uint32_t holdMs = 80;
  uint32_t centreMs = 150;
  float dominanceDeg = 6.0f;
};

class TiltStepDetector {
 public:
  enum class State : uint8_t { WaitCentre, Armed, Candidate, Latched };

  void setParams(const TiltParams& p) { p_ = p; }
  const TiltParams& params() const { return p_; }

  // Forget everything and wait for the hand to be at the centre.
  void reset(uint32_t nowMs);

  // pitch: + = forward (UP), - = back (DOWN)
  // roll:  + = right (RIGHT), - = left (LEFT)
  // Both in degrees, already relative to the calibrated rest position.
  // Returns a direction exactly once per tilt, otherwise HAND_DIR_NONE.
  HandDir update(float pitchDeg, float rollDeg, uint32_t nowMs);

  State state() const { return state_; }
  bool atCentre() const { return inCentre_; }
  static const char* stateName(State s);

 private:
  HandDir classify(float pitch, float roll) const;
  bool leaning(float pitch, float roll, HandDir dir) const;

  TiltParams p_;
  State state_ = State::WaitCentre;
  HandDir candidate_ = HAND_DIR_NONE;
  uint32_t since_ = 0;        // when the current candidate / centre period began
  bool inCentre_ = false;
};
