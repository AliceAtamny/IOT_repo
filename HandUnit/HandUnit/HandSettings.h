// =============================================================================
//  HandSettings.h  -  hand unit settings kept in flash (NVS, Preferences)
//
//  Everything you tune tonight from the Serial Monitor is saved at once, and
//  survives a power cycle and a re-flash of the same sketch. 'reset' goes
//  back to the defaults in hand_config.h.
// =============================================================================
#pragma once
#include <Arduino.h>
#include <Preferences.h>

#include "TiltFilter.h"
#include "TiltStepDetector.h"
#include "hand_config.h"

struct HandSettings {
  TiltParams tilt;
  Mounting mount;
  uint8_t consoleMac[6] = DEFAULT_CONSOLE_MAC;
  uint8_t channel = DEFAULT_CHANNEL;
  bool calibrated = false;
  float restPitch = 0, restRoll = 0, gyroBiasX = 0, gyroBiasY = 0;

  void setDefaults() {
    *this = HandSettings();
    tilt.enterDeg = DEFAULT_ENTER_DEG;
    tilt.exitDeg = DEFAULT_EXIT_DEG;
    tilt.holdMs = DEFAULT_HOLD_MS;
    tilt.centreMs = DEFAULT_CENTRE_MS;
    tilt.dominanceDeg = DEFAULT_DOMINANCE_DEG;
    mount.swapAxes = DEFAULT_SWAP_AXES;
    mount.invertPitch = DEFAULT_INVERT_PITCH;
    mount.invertRoll = DEFAULT_INVERT_ROLL;
  }

  void load() {
    setDefaults();
    Preferences p;
    if (!p.begin("hand", true)) return;   // nothing saved yet
    tilt.enterDeg = p.getFloat("enter", tilt.enterDeg);
    tilt.exitDeg = p.getFloat("exit", tilt.exitDeg);
    tilt.holdMs = p.getUInt("hold", tilt.holdMs);
    tilt.centreMs = p.getUInt("centre", tilt.centreMs);
    tilt.dominanceDeg = p.getFloat("dom", tilt.dominanceDeg);
    mount.swapAxes = p.getBool("swap", mount.swapAxes);
    mount.invertPitch = p.getBool("invp", mount.invertPitch);
    mount.invertRoll = p.getBool("invr", mount.invertRoll);
    if (p.getBytesLength("mac") == 6) p.getBytes("mac", consoleMac, 6);
    channel = p.getUChar("ch", channel);
    calibrated = p.getBool("cal", false);
    restPitch = p.getFloat("rp", 0);
    restRoll = p.getFloat("rr", 0);
    gyroBiasX = p.getFloat("gbx", 0);
    gyroBiasY = p.getFloat("gby", 0);
    p.end();
  }

  void save() const {
    Preferences p;
    if (!p.begin("hand", false)) {
      Serial.println("[nvs] could not open flash storage");
      return;
    }
    p.putFloat("enter", tilt.enterDeg);
    p.putFloat("exit", tilt.exitDeg);
    p.putUInt("hold", tilt.holdMs);
    p.putUInt("centre", tilt.centreMs);
    p.putFloat("dom", tilt.dominanceDeg);
    p.putBool("swap", mount.swapAxes);
    p.putBool("invp", mount.invertPitch);
    p.putBool("invr", mount.invertRoll);
    p.putBytes("mac", consoleMac, 6);
    p.putUChar("ch", channel);
    p.putBool("cal", calibrated);
    p.putFloat("rp", restPitch);
    p.putFloat("rr", restRoll);
    p.putFloat("gbx", gyroBiasX);
    p.putFloat("gby", gyroBiasY);
    p.end();
  }

  static void erase() {
    Preferences p;
    if (p.begin("hand", false)) { p.clear(); p.end(); }
  }
};
