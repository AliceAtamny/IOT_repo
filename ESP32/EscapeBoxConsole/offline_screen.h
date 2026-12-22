/* =====================================================================
 * offline_screen.h · IoT Escape Box console · offline access screen (TFT)
 * Shown only after the BOOT button is held 3 s while offline mode is on:
 * the access point name, its password (+ QR code to join), the address and
 * the 6-digit access code. Closes after 60 s or on a touch.
 * Physical access to the console is what authorizes offline control.
 * Cloud build: a "Wi-Fi setup" button opens the touchscreen Wi-Fi settings
 * (cloud_panel.h), so another network can be chosen with no internet at all.
 * ===================================================================== */
#ifndef OFFLINE_SCREEN_H
#define OFFLINE_SCREEN_H

#include <Adafruit_ILI9341.h>
#include "ui_theme.h"
#include "touch_xpt2046.h"
#include "wifi_settings_ui.h"      // wifi_ui_detail::drawQr
#include "offline_mode.h"

class OfflineScreen {
 public:
  void begin(Adafruit_ILI9341 &tft, TouchXpt2046 &touch) { tft_ = &tft; touch_ = &touch; }
  bool active() const { return active_; }

  void open() {
    active_ = true; openedAt_ = millis(); touched_ = touch_->pressed(); wifiAsked_ = false;
    draw();
    Serial.println("[OFFLINE] access details shown on the console screen");
  }
  /** Call every loop() while active; true once when it closed (redraw the game screen). */
  bool loop() {
    if (!active_) return false;
    const bool down = touch_->pressed();
    const bool tapped = touched_ && !down;               // released after a touch that began here
    if (!down) touched_ = false; else if (!touched_ && millis() - openedAt_ > 500) touched_ = true;
    if (tapped) {                                        // where? (portrait, as loginTouch maps it)
      int16_t x, y;
      if (WIFI_BUTTON && touch_->calibrated() && lastValid_) {
        x = lastX_; y = lastY_;
        const int16_t px = 239 - y, py = x;
        wifiAsked_ = BTN_WIFI.contains(px, py);
      }
    } else if (down) {
      int16_t x, y;
      if (touch_->read(x, y)) { lastX_ = x; lastY_ = y; lastValid_ = true; }
    }
    if (tapped || millis() - openedAt_ > 60000 || !offlineActive()) { active_ = false; lastValid_ = false; return true; }
    return false;
  }
  /** After loop() returned true: the Wi-Fi setup button was tapped (cloud build). */
  bool takeWifiSetup() { const bool w = wifiAsked_; wifiAsked_ = false; return w; }

 private:
  Adafruit_ILI9341 *tft_ = nullptr;
  TouchXpt2046 *touch_ = nullptr;
  bool active_ = false, touched_ = false, wifiAsked_ = false, lastValid_ = false;
  int16_t lastX_ = 0, lastY_ = 0;
  uint32_t openedAt_ = 0;
#ifdef ESCAPE_CLOUD
  static constexpr bool WIFI_BUTTON = true;
#else
  static constexpr bool WIFI_BUTTON = false;          // gateway build: BOOT online opens setup mode instead
#endif
  const ui::Rect BTN_WIFI{20, 268, 200, 30};

  void text(int16_t x, int16_t y, const char *s, uint8_t size, uint16_t c) {
    tft_->setTextSize(size); tft_->setTextColor(c); tft_->setCursor(x, y); tft_->print(s);
  }
  void draw() {
    Adafruit_ILI9341 &g = *tft_;
    g.fillScreen(ui::BG);
    text(10, 8, "Offline access", 2, ui::CYAN);
    text(10, 28, "Local dashboard while there is no internet", 1, ui::MUTED);
    text(10, 44, "1. Join Wi-Fi", 1, ui::MUTED);
    text(10, 56, wifiApSsid(), 2, ui::TEXT);
    text(10, 78, "Password", 1, ui::MUTED);
    text(10, 90, wifiSetupApPassword(), 3, ui::AMBER);
    char join[80];
    snprintf(join, sizeof(join), "WIFI:T:WPA;S:%s;P:%s;;", wifiApSsid(), wifiSetupApPassword());
    wifi_ui_detail::drawQr(g, 150, 40, 84, join);
    memset(join, 0, sizeof(join));
    text(10, 132, "2. Open in the browser", 1, ui::MUTED);
    text(10, 144, "http://192.168.4.1/", 2, ui::TEXT);
    text(10, 172, "3. Access code", 1, ui::MUTED);
    text(10, 186, offlineAccessCode(), 4, ui::GREEN);
    text(10, 230, "New code and password each time", 1, ui::MUTED);
    text(10, 242, "offline mode starts. Keep them", 1, ui::MUTED);
    text(10, 254, "for staff only.", 1, ui::MUTED);
    if (WIFI_BUTTON) {
      ui::button(g, BTN_WIFI, "Wi-Fi setup", 2, ui::GREEN, false, true);
      text(10, 304, "Touch elsewhere to close (60 s)", 1, ui::CYAN);
    } else {
      text(10, 290, "Touch to close (closes in 60 s)", 1, ui::CYAN);
    }
  }
};

#endif  // OFFLINE_SCREEN_H
