// =============================================================================
//  HandUnit.ino  -  IoT Escape Box, HAND UNIT firmware (second ESP32), Group 6
//
//  MPU6500 tilt -> ONE maze step per tilt (next one only after the hand came
//  back to the centre), single button -> ONE Confirm per press, sent to the
//  console over ESP-NOW with a message number, plus a 5 Hz heartbeat.
//
//  Wiring, build and test steps: HandUnit/README.md
//  Type ? in the Serial Monitor (115200, "Newline") for the commands.
//
//  Modules (no pins outside hand_config.h):
//    MotionSensor      MPU6500 driver + TiltFilter (pitch/roll, calibration)
//    TiltStepDetector  tilt -> single steps (pure logic, PC tested)
//    ButtonGesture     debounce, short press / long hold (pure logic, PC tested)
//    HandLinkSender    ESP-NOW: order, resend, no stale steps, channel search
//    HandSettings      tuning values in flash
// =============================================================================
#include <Arduino.h>
#include <WiFi.h>

#include "ButtonGesture.h"
#include "HandLinkSender.h"
#include "HandSettings.h"
#include "MotionSensor.h"
#include "TiltStepDetector.h"
#include "hand_config.h"
#include "hand_link_protocol.h"
#if DEBUG_MODE
#include "perf_metrics.h"   // developer timings: Serial only (hand_config.h)
#pragma message "DEBUG_MODE build: hand unit timings on (Serial only)"
#endif

static MotionSensor imu;
static TiltStepDetector detector;
static ButtonGesture button(BUTTON_DEBOUNCE_MS, BUTTON_CONFIRM_MAX_MS, BUTTON_RECAL_HOLD_MS);
static HandLinkSender handLink;
static HandSettings settings;

// Serial output modes
enum class StreamMode : uint8_t { Off, Raw, Plot };
static StreamMode streamMode = StreamMode::Off;
static uint32_t lastStreamMs = 0;

// 'noise' measurement (rest noise -> suggested thresholds)
static bool noiseActive = false;
static uint32_t noiseStartMs = 0;
static uint32_t noiseN = 0;
static float nMinP, nMaxP, nMinR, nMaxR;
static double nSumP, nSumR, nSqP, nSqR;

// Per-direction peak while tilted (helps choose ENTER in the 'raw' log)
static float peakP = 0, peakR = 0;

static uint32_t ledFlickerUntil = 0;
static char lineBuf[64];
static uint8_t lineLen = 0;

// ------------------------------------------------------------- helpers -------
static void applySettings() {
  detector.setParams(settings.tilt);
  imu.filter().setMounting(settings.mount);
  if (settings.calibrated) {
    imu.filter().setRest(settings.restPitch, settings.restRoll);
    imu.filter().setGyroBias(settings.gyroBiasX, settings.gyroBiasY);
  }
}

static void printMac(const uint8_t* m) {
  Serial.printf("%02X:%02X:%02X:%02X:%02X:%02X", m[0], m[1], m[2], m[3], m[4], m[5]);
}

static bool parseMac(const char* s, uint8_t out[6]) {
  unsigned v[6];
  if (sscanf(s, "%x:%x:%x:%x:%x:%x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6) return false;
  for (int i = 0; i < 6; i++) {
    if (v[i] > 0xFF) return false;
    out[i] = (uint8_t)v[i];
  }
  return true;
}

static void printHelp() {
  Serial.println(F(
      "\n=== Hand unit commands (Serial Monitor 115200, line ending Newline) ===\n"
      " ?              this help\n"
      " info           settings, sensor and link status\n"
      " raw            toggle a 10 Hz log: pitch, roll, detector state, button\n"
      " plot           toggle output for the Arduino Serial Plotter\n"
      " noise          hold still 3 s: measures rest noise, suggests thresholds\n"
      " cal            measure the rest position (hold still 1.5 s)\n"
      "                (same as holding the button 3 s)\n"
      " enter <deg>    tilt needed for a step\n"
      " exit <deg>     back inside this = centre\n"
      " hold <ms>      tilt must last this long\n"
      " centre <ms>    centre must last this long\n"
      " dom <deg>      main axis must win by this\n"
      " swap | invp | invr   sensor mounting: swap axes / invert pitch / invert roll\n"
      " mac <AA:BB:CC:DD:EE:FF>  console MAC (printed by the console at boot)\n"
      " mac bcast      broadcast mode (no setup, no delivery check)\n"
      " ch <1-13>      Wi-Fi channel (unicast mode also finds it by itself)\n"
      " stats          link counters\n"
      " u d l r        send a fake step UP/DOWN/LEFT/RIGHT (link test, no tilt)\n"
      " p              send a fake button press\n"
      " perf           developer timings + CSV (only in a DEBUG_MODE 1 build)\n"
      " perfreset      clear the developer timings\n"
      " reset          back to the defaults in hand_config.h\n"
      "Every change is saved in flash at once."));
  Serial.printf("(now: enter %.1f, exit %.1f, hold %lu, centre %lu, dom %.1f)\n",
                settings.tilt.enterDeg, settings.tilt.exitDeg,
                (unsigned long)settings.tilt.holdMs, (unsigned long)settings.tilt.centreMs,
                settings.tilt.dominanceDeg);
}

static void printInfo(uint32_t now) {
  Serial.println(F("\n--- hand unit ---"));
  Serial.printf("hand MAC %s  (give this to the console only if it filters by MAC)\n",
                WiFi.macAddress().c_str());
  Serial.print("console MAC ");
  printMac(settings.consoleMac);
  Serial.printf("  channel %u (saved %u)\n", handLink.channel(), settings.channel);
  Serial.printf("sensor %s (id 0x%02X)  calibrated %s  rest p=%.1f r=%.1f\n",
                imu.ok() ? "OK" : "MISSING", imu.whoAmI(), settings.calibrated ? "yes" : "NO",
                settings.restPitch, settings.restRoll);
  Serial.printf("mounting swap=%d invp=%d invr=%d\n", settings.mount.swapAxes,
                settings.mount.invertPitch, settings.mount.invertRoll);
  Serial.printf("tilt enter=%.1f exit=%.1f hold=%lu centre=%lu dom=%.1f\n",
                settings.tilt.enterDeg, settings.tilt.exitDeg,
                (unsigned long)settings.tilt.holdMs, (unsigned long)settings.tilt.centreMs,
                settings.tilt.dominanceDeg);
  Serial.printf("now pitch=%+.1f roll=%+.1f state=%s button=%s\n", imu.pitch(), imu.roll(),
                TiltStepDetector::stateName(detector.state()), button.isDown() ? "DOWN" : "up");
  handLink.printStatus(now);
}

static void queueEvent(HandMsgType t, HandDir d, uint32_t now, const char* why) {
  bool ok = handLink.sendEvent(t, d, now);
  ledFlickerUntil = now + 40;
  if (t == HAND_MSG_STEP) {
    Serial.printf("[step] %-5s pitch=%+.1f roll=%+.1f %s%s\n", handDirName(d), imu.pitch(),
                  imu.roll(), why, ok ? "" : "  QUEUE FULL, dropped");
  } else {
    Serial.printf("[press] confirm %s%s\n", why, ok ? "" : "  QUEUE FULL, dropped");
  }
}

static void startCalibration(uint32_t now) {
  if (!imu.ok()) {
    Serial.println("[cal] no sensor: check the MPU6500 wiring first");
    return;
  }
  Serial.println("[cal] HOLD STILL in the rest position for 1.5 s...");
  imu.startCalibration(now);
}

static void setFloatParam(float& field, const char* arg, float lo, float hi, const char* name) {
  float v = atof(arg);
  if (v < lo || v > hi) {
    Serial.printf("%s must be between %.0f and %.0f\n", name, lo, hi);
    return;
  }
  field = v;
  if (settings.tilt.exitDeg >= settings.tilt.enterDeg) {
    Serial.println("warning: exit must be smaller than enter, or steps can repeat");
  }
  settings.save();
  applySettings();
  Serial.printf("%s = %.1f (saved)\n", name, v);
}

static void setUIntParam(uint32_t& field, const char* arg, uint32_t lo, uint32_t hi, const char* name) {
  long v = atol(arg);
  if (v < (long)lo || v > (long)hi) {
    Serial.printf("%s must be between %lu and %lu\n", name, (unsigned long)lo, (unsigned long)hi);
    return;
  }
  field = (uint32_t)v;
  settings.save();
  applySettings();
  Serial.printf("%s = %ld (saved)\n", name, v);
}

static void handleCommand(char* cmd, uint32_t now) {
  // split "word arg"
  char* arg = strchr(cmd, ' ');
  if (arg) { *arg++ = 0; while (*arg == ' ') arg++; } else { arg = cmd + strlen(cmd); }

  if (!strcmp(cmd, "?") || !strcmp(cmd, "help")) printHelp();
  else if (!strcmp(cmd, "info")) printInfo(now);
  else if (!strcmp(cmd, "stats")) handLink.printStatus(now);
  else if (!strcmp(cmd, "raw")) {
    streamMode = streamMode == StreamMode::Raw ? StreamMode::Off : StreamMode::Raw;
    peakP = peakR = 0;
    Serial.printf("raw log %s\n", streamMode == StreamMode::Raw ? "ON" : "off");
  } else if (!strcmp(cmd, "plot")) {
    streamMode = streamMode == StreamMode::Plot ? StreamMode::Off : StreamMode::Plot;
  } else if (!strcmp(cmd, "noise")) {
    noiseActive = true; noiseStartMs = now; noiseN = 0;
    nSumP = nSumR = nSqP = nSqR = 0;
    Serial.println("[noise] hold the hand still at rest for 3 s...");
  } else if (!strcmp(cmd, "cal")) startCalibration(now);
  else if (!strcmp(cmd, "enter")) setFloatParam(settings.tilt.enterDeg, arg, 5, 60, "enter");
  else if (!strcmp(cmd, "exit")) setFloatParam(settings.tilt.exitDeg, arg, 2, 50, "exit");
  else if (!strcmp(cmd, "dom")) setFloatParam(settings.tilt.dominanceDeg, arg, 0, 30, "dom");
  else if (!strcmp(cmd, "hold")) setUIntParam(settings.tilt.holdMs, arg, 0, 1000, "hold");
  else if (!strcmp(cmd, "centre") || !strcmp(cmd, "center"))
    setUIntParam(settings.tilt.centreMs, arg, 0, 2000, "centre");
  else if (!strcmp(cmd, "swap") || !strcmp(cmd, "invp") || !strcmp(cmd, "invr")) {
    if (!strcmp(cmd, "swap")) settings.mount.swapAxes = !settings.mount.swapAxes;
    if (!strcmp(cmd, "invp")) settings.mount.invertPitch = !settings.mount.invertPitch;
    if (!strcmp(cmd, "invr")) settings.mount.invertRoll = !settings.mount.invertRoll;
    // The rest position is stored in sensor axes, so it stays valid.
    settings.save();
    applySettings();
    detector.reset(now);
    Serial.printf("mounting swap=%d invp=%d invr=%d (saved)\n", settings.mount.swapAxes,
                  settings.mount.invertPitch, settings.mount.invertRoll);
  } else if (!strcmp(cmd, "mac")) {
    uint8_t m[6];
    if (!strcmp(arg, "bcast")) memset(m, 0xFF, 6);
    else if (!parseMac(arg, m)) { Serial.println("usage: mac AA:BB:CC:DD:EE:FF  or  mac bcast"); return; }
    memcpy(settings.consoleMac, m, 6);
    settings.save();
    Serial.println("console MAC saved. Restarting to apply...");
    delay(200);
    ESP.restart();
  } else if (!strcmp(cmd, "ch")) {
    int ch = atoi(arg);
    if (ch < 1 || ch > 13) { Serial.println("usage: ch 1..13"); return; }
    settings.channel = (uint8_t)ch;
    settings.save();
    handLink.setChannel((uint8_t)ch);
    Serial.printf("channel = %d (saved)\n", ch);
  } else if (!strcmp(cmd, "reset")) {
    HandSettings::erase();
    Serial.println("settings erased. Restarting...");
    delay(200);
    ESP.restart();
  } else if (strlen(cmd) == 1 && strchr("udlr", cmd[0])) {
    const HandDir d = cmd[0] == 'u' ? HAND_DIR_UP : cmd[0] == 'd' ? HAND_DIR_DOWN
                    : cmd[0] == 'l' ? HAND_DIR_LEFT : HAND_DIR_RIGHT;
    queueEvent(HAND_MSG_STEP, d, now, "(fake, from Serial)");
  } else if (!strcmp(cmd, "p")) {
    queueEvent(HAND_MSG_PRESS, HAND_DIR_NONE, now, "(fake, from Serial)");
  } else if (!strcmp(cmd, "perf")) {
#if DEBUG_MODE
    perfReport();                                 // n, avg, min, max, p95 + PERFCSV lines
    const HandLinkStats& s = handLink.stats();
    perfLossLine("hand.events_not_delivered", s.eventsDelivered, s.eventsGivenUp + s.eventsTooOld);
    perfLossLine("hand.radio_attempts_unacked", s.acked, s.sent > s.acked ? s.sent - s.acked : 0);
    Serial.println("[PERF] fake steps typed on Serial are queued like real ones: reset (perfreset) before a real test");
#else
    Serial.println("timings are off: build with DEBUG_MODE 1 (hand_config.h)");
#endif
  } else if (!strcmp(cmd, "perfreset")) {
#if DEBUG_MODE
    perfReset();
#endif
  } else if (cmd[0]) {
    Serial.printf("unknown command '%s', type ? for help\n", cmd);
  }
}

static void pollSerial(uint32_t now) {
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\r') continue;
    if (c == '\n') {
      lineBuf[lineLen] = 0;
      handleCommand(lineBuf, now);
      lineLen = 0;
    } else if (lineLen < sizeof(lineBuf) - 1) {
      lineBuf[lineLen++] = (char)tolower(c);
    }
  }
}

static void updateNoise(uint32_t now) {
  if (!noiseActive) return;
  const float p = imu.pitch(), r = imu.roll();
  if (noiseN == 0) { nMinP = nMaxP = p; nMinR = nMaxR = r; }
  nMinP = min(nMinP, p); nMaxP = max(nMaxP, p);
  nMinR = min(nMinR, r); nMaxR = max(nMaxR, r);
  nSumP += p; nSumR += r; nSqP += p * p; nSqR += r * r;
  noiseN++;
  if (now - noiseStartMs < 3000) return;
  noiseActive = false;
  const double mp = nSumP / noiseN, mr = nSumR / noiseN;
  const double sp = sqrt(max(0.0, nSqP / noiseN - mp * mp));
  const double sr = sqrt(max(0.0, nSqR / noiseN - mr * mr));
  const float spread = max(nMaxP - nMinP, nMaxR - nMinR);
  // Centre zone: at least 3x the rest wobble, and the step angle well above it.
  float exitS = max(8.0f, 3.0f * max(fabsf(nMinP), max(fabsf(nMaxP), max(fabsf(nMinR), fabsf(nMaxR)))));
  float enterS = max(exitS + 8.0f, 18.0f);
  Serial.printf("[noise] %lu samples. pitch mean %+.2f sd %.2f [%+.1f..%+.1f] | roll mean %+.2f sd %.2f [%+.1f..%+.1f]\n",
                (unsigned long)noiseN, mp, sp, nMinP, nMaxP, mr, sr, nMinR, nMaxR);
  Serial.printf("[noise] spread %.1f deg. Suggested: exit %.0f, enter %.0f  (type: exit %.0f  then  enter %.0f)\n",
                spread, exitS, enterS, exitS, enterS);
  if (fabsf(mp) > 3 || fabsf(mr) > 3) Serial.println("[noise] mean is far from 0: type cal first");
}

static void updateStream(uint32_t now) {
  if (streamMode == StreamMode::Off) return;
  const float p = imu.pitch(), r = imu.roll();
  if (fabsf(p) > fabsf(peakP)) peakP = p;
  if (fabsf(r) > fabsf(peakR)) peakR = r;
  if (now - lastStreamMs < 100) return;
  lastStreamMs = now;
  if (streamMode == StreamMode::Plot) {
    Serial.printf("pitch:%.1f roll:%.1f enter:%.1f -enter:%.1f exit:%.1f -exit:%.1f\n", p, r,
                  settings.tilt.enterDeg, -settings.tilt.enterDeg, settings.tilt.exitDeg,
                  -settings.tilt.exitDeg);
  } else {
    Serial.printf("pitch %+6.1f  roll %+6.1f  %-11s btn=%d  peak p%+.0f r%+.0f  link=%s ch%u\n", p, r,
                  TiltStepDetector::stateName(detector.state()), button.isDown() ? 1 : 0, peakP,
                  peakR, handLink.linked(now) ? "ok" : "--", handLink.channel());
    if (detector.atCentre()) peakP = peakR = 0;   // reset the peak at every return to centre
  }
}

static void updateLed(uint32_t now) {
  bool on;
  if (now < ledFlickerUntil) on = false;                       // flicker = message queued
  else if (!imu.ok()) on = (now / 100) % 2;                    // fast blink = no sensor
  else if (handLink.linked(now)) on = true;                        // steady = link OK
  else on = (now / 500) % 2;                                   // slow blink = searching
  digitalWrite(PIN_STATUS_LED, on ? HIGH : LOW);
}

// ---------------------------------------------------------------- setup ------
void setup() {
  Serial.begin(SERIAL_BAUD);
  delay(300);
  Serial.println(F("\n=== IoT Escape Box - HAND UNIT (Group 6) ==="));
  pinMode(PIN_BUTTON, INPUT_PULLUP);
  pinMode(PIN_STATUS_LED, OUTPUT);

  settings.load();
  imu.begin();
  applySettings();
  handLink.begin(settings.consoleMac, settings.channel);
  detector.reset(millis());

  if (!settings.calibrated) {
    Serial.println("[cal] no saved rest position yet");
    startCalibration(millis());
  } else {
    Serial.printf("[cal] using saved rest position (p=%.1f r=%.1f). Hold the button 3 s to redo it.\n",
                  settings.restPitch, settings.restRoll);
  }
  Serial.println("Type ? for commands.");
}

// ----------------------------------------------------------------- loop ------
void loop() {
  const uint32_t now = millis();
  pollSerial(now);

  // ---- sensor and calibration
  const bool fresh = imu.update(now);
  switch (imu.takeCalibrationResult()) {
    case MotionSensor::CalResult::Done:
      settings.calibrated = true;
      settings.restPitch = imu.filter().restPitch();
      settings.restRoll = imu.filter().restRoll();
      settings.gyroBiasX = imu.filter().gyroBiasX();
      settings.gyroBiasY = imu.filter().gyroBiasY();
      settings.save();
      detector.reset(now);
      Serial.printf("[cal] done: rest p=%.1f r=%.1f (moved %.1f deg), saved\n", settings.restPitch,
                    settings.restRoll, imu.lastCalSpreadDeg());
      break;
    case MotionSensor::CalResult::Failed:
      Serial.printf("[cal] the hand moved %.1f deg: hold still, trying again\n", imu.lastCalSpreadDeg());
      imu.startCalibration(now);
      break;
    default:
      break;
  }

  // ---- tilt -> step (never while calibrating or without a sensor)
  if (fresh && !imu.calibrating()) {
    const HandDir d = detector.update(imu.pitch(), imu.roll(), now);
    if (d != HAND_DIR_NONE) queueEvent(HAND_MSG_STEP, d, now, "");
    updateNoise(now);
    updateStream(now);
  }
  if (!imu.ok()) detector.reset(now);   // after a sensor loss, wait for the centre again

  // ---- button
  switch (button.update(digitalRead(PIN_BUTTON) == LOW, now)) {
    case ButtonGesture::Gesture::Confirm:
      queueEvent(HAND_MSG_PRESS, HAND_DIR_NONE, now, "");
      break;
    case ButtonGesture::Gesture::Recalibrate:
      Serial.println("[button] held 3 s: re-measuring the rest position");
      startCalibration(now);
      break;
    default:
      break;
  }

  // ---- link
  HandSnapshot snap;
  snap.pitchDeg = imu.pitch();
  snap.rollDeg = imu.roll();
  snap.buttonDown = button.isDown();
  snap.status = (imu.ok() ? HAND_STATUS_SENSOR_OK : 0) |
                (settings.calibrated ? HAND_STATUS_CALIBRATED : 0) |
                (detector.atCentre() ? HAND_STATUS_AT_CENTRE : 0);
  handLink.update(now, snap);
  if (handLink.takeChannelFound() && handLink.channel() != settings.channel) {
    settings.channel = handLink.channel();
    settings.save();
    Serial.printf("[link] channel %u saved\n", settings.channel);
  }

  updateLed(now);
#if DEBUG_MODE
  perfLoop();                                     // prints new timing samples, outside the measured paths
#endif
}
