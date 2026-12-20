#include "ButtonGesture.h"

ButtonGesture::Gesture ButtonGesture::update(bool pressed, uint32_t nowMs) {
  if (pressed != lastRaw_) {          // raw level moved: restart the debounce timer
    lastRaw_ = pressed;
    rawChangedAt_ = nowMs;
  }

  if (lastRaw_ != stable_ && nowMs - rawChangedAt_ >= debounceMs_) {
    stable_ = lastRaw_;
    if (stable_) {                    // press edge
      pressedAt_ = nowMs;
      recalFired_ = false;
    } else {                          // release edge
      const uint32_t held = nowMs - pressedAt_;
      if (!recalFired_ && held <= confirmMaxMs_) return Gesture::Confirm;
    }
  }

  if (stable_ && !recalFired_ && nowMs - pressedAt_ >= recalHoldMs_) {
    recalFired_ = true;
    return Gesture::Recalibrate;
  }
  return Gesture::None;
}
