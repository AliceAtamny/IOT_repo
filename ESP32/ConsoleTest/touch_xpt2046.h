/* =====================================================================
 * touch_xpt2046.h · IoT Escape Box console · XPT2046 resistive touch (no library)
 * Group 6 · the touch chip on the 2.8" ILI9341 carrier PCB (T_CS = GPIO21,
 * shares the display's VSPI bus: SCLK 18, MOSI 23, MISO 19; T_IRQ not wired).
 *
 * Small on purpose: polled, ~0.3 ms per read, no extra library to install.
 * Calibration: 3 taps (wifi_settings_ui.h runs it the first time Settings
 * opens) stored in NVS ("touch" namespace), so it survives restarts.
 * Coordinates are for the LANDSCAPE rotation the settings screens use.
 * ===================================================================== */
#ifndef TOUCH_XPT2046_H
#define TOUCH_XPT2046_H

#include <Arduino.h>
#include <SPI.h>
#include <Preferences.h>

#ifndef TOUCH_Z_THRESHOLD
#define TOUCH_Z_THRESHOLD 350      // pressure needed to count as a touch
#endif

struct TouchCal {                   // raw readings at known screen points
  uint8_t swapXY = 0;               // 1: the chip's Y axis runs along the screen's x
  int16_t x20 = 0, x300 = 0;        // raw value along screen x at x=20 and x=300
  int16_t y20 = 0, y220 = 0;        // raw value along screen y at y=20 and y=220
  uint8_t valid = 0;
};

class TouchXpt2046 {
 public:
  void begin(uint8_t csPin) {
    cs_ = csPin;
    pinMode(cs_, OUTPUT);
    digitalWrite(cs_, HIGH);
    Preferences p;
    if (p.begin("touch", true)) {
      if (p.getBytesLength("cal") == sizeof(TouchCal)) p.getBytes("cal", &cal_, sizeof(cal_));
      p.end();
    }
  }

  /** Raw 12-bit readings, averaged. Returns false when not pressed. */
  bool readRaw(int16_t &rx, int16_t &ry) {
    SPI.beginTransaction(SPISettings(2000000, MSBFIRST, SPI_MODE0));
    digitalWrite(cs_, LOW);
    const int z1 = xfer(0xB1), z2 = xfer(0xC1);
    const int z = z1 + 4095 - z2;
    int16_t xs[3], ys[3];
    xfer(0xD1); xfer(0x91);                       // first conversions are noisy: discard
    for (int i = 0; i < 3; i++) { xs[i] = xfer(0xD1); ys[i] = xfer(0x91); }
    xfer(0x90);                                   // power down between conversions
    digitalWrite(cs_, HIGH);
    SPI.endTransaction();
    if (z < TOUCH_Z_THRESHOLD) return false;
    rx = median3(xs); ry = median3(ys);
    return rx > 50 && rx < 4050 && ry > 50 && ry < 4050;
  }
  bool pressed() { int16_t a, b; return readRaw(a, b); }

  /** Screen coordinates (landscape w x h). False when not pressed or not calibrated. */
  bool read(int16_t &x, int16_t &y, int16_t w = 320, int16_t h = 240) {
    int16_t rx, ry;
    if (!cal_.valid || !readRaw(rx, ry)) return false;
    const int16_t ax = cal_.swapXY ? ry : rx, ay = cal_.swapXY ? rx : ry;
    x = 20 + (int32_t)(ax - cal_.x20) * 280 / (cal_.x300 - cal_.x20);
    y = 20 + (int32_t)(ay - cal_.y20) * 200 / (cal_.y220 - cal_.y20);
    x = constrain(x, 0, w - 1); y = constrain(y, 0, h - 1);
    return true;
  }

  bool calibrated() const { return cal_.valid; }

  /** From raw readings at screen (20,20), (300,20) and (20,220). */
  bool setCalibration(int16_t rxA, int16_t ryA, int16_t rxB, int16_t ryB, int16_t rxC, int16_t ryC) {
    TouchCal c;
    c.swapXY = abs(ryB - ryA) > abs(rxB - rxA);   // which raw axis changed when only screen x moved
    c.x20 = c.swapXY ? ryA : rxA; c.x300 = c.swapXY ? ryB : rxB;
    c.y20 = c.swapXY ? rxA : ryA; c.y220 = c.swapXY ? rxC : ryC;
    if (abs(c.x300 - c.x20) < 400 || abs(c.y220 - c.y20) < 300) return false;   // taps too close: retry
    c.valid = 1;
    cal_ = c;
    Preferences p;
    if (p.begin("touch", false)) { p.putBytes("cal", &cal_, sizeof(cal_)); p.end(); }
    return true;
  }

 private:
  uint8_t cs_ = 21;
  TouchCal cal_;
  static int16_t xfer(uint8_t cmd) {
    SPI.transfer(cmd);
    return (int16_t)(SPI.transfer16(0) >> 3);
  }
  static int16_t median3(const int16_t *v) {
    return max(min(v[0], v[1]), min(max(v[0], v[1]), v[2]));
  }
};

#endif  // TOUCH_XPT2046_H
