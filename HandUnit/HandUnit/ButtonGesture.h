// =============================================================================
//  ButtonGesture.h  -  the hand unit's single button, debounced
//
//  Pure logic (raw level in, gesture out), unit tested on the PC.
//    short press (released before confirmMaxMs) -> Confirm, exactly once
//    long hold (recalHoldMs)                    -> Recalibrate, exactly once,
//                                                  and no Confirm on release
//    anything in between                        -> nothing (an unclear press
//                                                  is ignored, never guessed)
//  Confirm fires on RELEASE so a long hold can never also count as a Confirm.
// =============================================================================
#pragma once
#include <stdint.h>

class ButtonGesture {
 public:
  enum class Gesture : uint8_t { None, Confirm, Recalibrate };

  ButtonGesture(uint32_t debounceMs = 30, uint32_t confirmMaxMs = 1000,
                uint32_t recalHoldMs = 3000)
      : debounceMs_(debounceMs), confirmMaxMs_(confirmMaxMs), recalHoldMs_(recalHoldMs) {}

  // pressed = true while the button is physically down (after INPUT_PULLUP
  // inversion). Call often (every loop).
  Gesture update(bool pressed, uint32_t nowMs);

  bool isDown() const { return stable_; }

 private:
  uint32_t debounceMs_, confirmMaxMs_, recalHoldMs_;
  bool lastRaw_ = false, stable_ = false, recalFired_ = false;
  uint32_t rawChangedAt_ = 0, pressedAt_ = 0;
};
