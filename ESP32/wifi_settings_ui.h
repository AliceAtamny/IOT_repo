/* =====================================================================
 * wifi_settings_ui.h · IoT Escape Box console · Wi-Fi settings on the touch screen
 * Group 6 · uses wifi_manager.h (all Wi-Fi work), tft_keyboard.h, touch_xpt2046.h
 *
 * HOW TO OPEN (administrators only; never while a game is running)
 *   - Hold the screen for 3 s  -> admin PIN (admin_auth.h) -> Settings
 *   - Hold the BOOT button 3 s -> physical setup mode: Settings without PIN,
 *     and the "EscapeBox-Setup" hotspot starts at once
 * The first time, a 3-tap touch calibration runs (saved in NVS).
 *
 * SCREENS (landscape 320 x 240, same colours as the website):
 *   Menu      status (network, IP, signal, channel, errors), 6 big buttons
 *   Networks  scan list: name, lock, signal bars, scrolling
 *   Keyboard  network name (hidden network) / password (masked, eye button)
 *   Connecting -> result: "Connected" or the reason + "previous network kept"
 *   Forget    confirmation
 *   Hotspot   temporary AP name + password + QR code to join, time left
 *   QR code   link to the dashboard (http://<ip>/)
 * The settings close after 2 minutes without a touch, or when a game starts.
 * ===================================================================== */
#ifndef WIFI_SETTINGS_UI_H
#define WIFI_SETTINGS_UI_H

#include <Adafruit_ILI9341.h>
#include "qrcode.h"                 // Espressif QR generator, part of the ESP32 Arduino core
#include "ui_theme.h"
#include "touch_xpt2046.h"
#include "tft_keyboard.h"
#include "wifi_manager.h"
#include "admin_auth.h"

#ifndef WIFI_UI_IDLE_CLOSE_MS
#define WIFI_UI_IDLE_CLOSE_MS 120000
#endif
#ifndef WIFI_UI_LONG_PRESS_MS
#define WIFI_UI_LONG_PRESS_MS 3000
#endif

namespace wifi_ui_detail {
/* QR drawing: the generator calls back with the finished code. */
struct QrTarget { Adafruit_GFX *g; int16_t x, y, maxPx; };
inline QrTarget &qrTarget() { static QrTarget t; return t; }
inline void qrDraw(esp_qrcode_handle_t q) {
  QrTarget &t = qrTarget();
  const int n = esp_qrcode_get_size(q);
  const int scale = max(1, (int)t.maxPx / (n + 4));             // 2-module quiet zone each side
  const int px = (n + 4) * scale;
  t.g->fillRect(t.x, t.y, px, px, 0xFFFF);
  for (int y = 0; y < n; y++)
    for (int x = 0; x < n; x++)
      if (esp_qrcode_get_module(q, x, y)) t.g->fillRect(t.x + (x + 2) * scale, t.y + (y + 2) * scale, scale, scale, 0x0000);
}
inline bool drawQr(Adafruit_GFX &g, int16_t x, int16_t y, int16_t maxPx, const char *text) {
  qrTarget() = {&g, x, y, maxPx};
  esp_qrcode_config_t cfg = {qrDraw, 6, ESP_QRCODE_ECC_LOW};
  return esp_qrcode_generate(&cfg, text) == ESP_OK;
}
/* Prints up to maxChars of an SSID; non-ASCII bytes as '?', ".." when cut. */
inline void printSsid(Adafruit_GFX &g, const char *s, size_t maxChars) {
  const size_t n = strlen(s);
  for (size_t i = 0; i < n && i < maxChars; i++) {
    if (i == maxChars - 2 && n > maxChars) { g.print(".."); return; }
    const char c = s[i];
    g.print(c >= 32 && c < 127 ? c : '?');
  }
}
}  // namespace wifi_ui_detail

class WifiSettingsUi {
 public:
  void begin(Adafruit_ILI9341 &tft, TouchXpt2046 &touch, uint8_t portraitRotation) {
    tft_ = &tft; touch_ = &touch;
    portrait_ = portraitRotation; landscape_ = (portraitRotation + 1) % 4;
  }
  bool active() const { return active_; }

  /** physical = BOOT-button setup mode (no PIN, hotspot on). */
#ifdef MANAGED_BOX
  void response(JsonDocument &d) {
    if (!active_ || !waiting_ || d["request"].as<uint32_t>() != request_) return;
    waiting_ = false;
    if (d["op"] != "screen") { closeRequested_ = true; return; }
    strlcpy(nonce_, d["nonce"] | "", sizeof(nonce_));
    const char *title = d["title"] | "Admin";
    if (d["input"] | false) {
      screen_ = Screen::PIN;
      kb_.open(g(), title, 63, d["secret"] | false);
      return;
    }
    screen_ = Screen::REMOTE;
    nBtns_ = 0; pressedBtn_ = -1;
    header(title);
    uint8_t i = 0;
    for (JsonVariant v : d["labels"].as<JsonArray>()) {
      if (i >= 6) break;
      strlcpy(labels_[i], v | "", sizeof(labels_[i]));
      addBtn({4, (int16_t)(30 + i * 30), 312, 28}, labels_[i], B_ROW0+i, ui::CYAN, 1);
      i++;
    }
    addBtn({4,210,312,28}, "Lock", B_EXIT, ui::CORAL, 1);
    drawButtons();
  }
#endif
  void open(bool physical) {
#ifdef MANAGED_BOX
    physical = false;
    nonce_[0] = 0; waiting_ = false;
#endif
    active_ = true; physical_ = physical; lastTouchMs_ = millis();
    tft_->setRotation(landscape_);
    afterCal_ = physical ? Screen::HOTSPOT : Screen::PIN;
    if (physical) Serial.println("[SETUP] physical setup mode: settings open, hotspot starting");
    go(touch_->calibrated() ? afterCal_ : Screen::CALIBRATE);
  }

  /** While closed: true once the screen has been held for 3 s. Cheap (one read per 50 ms). */
  bool longPressed() {
    const uint32_t now = millis();
    if (now - lastPoll_ < 50) return false;
    lastPoll_ = now;
    if (!touch_->pressed()) { holdSince_ = 0; return false; }
    if (!holdSince_) holdSince_ = now;
    if (now - holdSince_ >= WIFI_UI_LONG_PRESS_MS) { holdSince_ = 0; waitRelease_ = true; return true; }
    return false;
  }

  /** Call every loop() while active. Returns true once when the settings close
   *  (the caller then redraws its own screen). */
  bool loop(bool gameRunning) {
    if (!active_) return false;
#ifdef MANAGED_BOX
    if (!wsClientCount() || !firebaseConnected() || millis()-lastTouchMs_ > (waiting_ ? 10000u : 30000u)) {
      close(); return true;
    }
    if (waiting_) return false;
#endif
    const uint32_t now = millis();
    if (gameRunning || (screen_ != Screen::CONNECTING && now - lastTouchMs_ > WIFI_UI_IDLE_CLOSE_MS)) { close(); return true; }
    if (now - lastPoll_ >= 20) { lastPoll_ = now; pollTouch(); }
    if (closeRequested_) { close(); return true; }
    if (now - lastTick_ >= 500) { lastTick_ = now; tick(); }
    return false;
  }

 private:
  enum class Screen : uint8_t { REMOTE, CALIBRATE, PIN, MENU, LIST, KEY_SSID, KEY_PASS, CONNECTING, RESULT, FORGET, HOTSPOT, QR };
  enum Btn : uint8_t { B_NONE = 0, B_SCAN, B_HIDDEN, B_HOTSPOT, B_QR, B_FORGET, B_EXIT, B_BACK, B_RESCAN, B_UP, B_DOWN,
                       B_CANCEL, B_OK, B_RETRY, B_CONFIRM, B_STOP_AP, B_CAL, B_ROW0 = 100 };
  struct Button { ui::Rect r; const char *label; uint8_t size; uint16_t accent; uint8_t id; bool enabled; };

  Adafruit_ILI9341 *tft_ = nullptr;
  TouchXpt2046 *touch_ = nullptr;
  uint8_t portrait_ = 0, landscape_ = 1;
  bool active_ = false, physical_ = false, closeRequested_ = false, waitRelease_ = false;
  Screen screen_ = Screen::MENU, afterCal_ = Screen::PIN;
  TftKeyboard kb_;
  Button btns_[10]; uint8_t nBtns_ = 0; int pressedBtn_ = -1;
  // touch events
  uint32_t lastPoll_ = 0, lastTick_ = 0, lastTouchMs_ = 0, holdSince_ = 0;
  bool down_ = false; uint8_t downCnt_ = 0, upCnt_ = 0; int16_t tx_ = 0, ty_ = 0;
  // calibration
  uint8_t calStep_ = 0; int16_t calRaw_[6];
  // networks
  WifiNetwork nets_[WIFI_SCAN_MAX]; uint8_t nNets_ = 0, scroll_ = 0; uint32_t scanAskedMs_ = 0; bool scanWaiting_ = false;
  char ssid_[33] = "";
  bool sawTrying_ = false; uint32_t connectStart_ = 0;
  uint32_t statusHash_ = 0;
  char resultLine1_[48] = "", resultLine2_[64] = "", resultLine3_[64] = ""; bool resultOk_ = false;

  Adafruit_GFX &g() { return *tft_; }

#ifdef MANAGED_BOX
  char nonce_[21] = {}, labels_[6][51] = {};
  uint32_t request_ = 0;
  bool waiting_ = false;
  void submit(int index, const char *value = "") {
    JsonDocument d;
    d["type"] = "touch"; d["nonce"] = (const char *)nonce_; d["index"] = index;
    d["value"] = value; d["request"] = ++request_;
    waiting_ = ws_link_detail::sendDoc(d);
    if (!waiting_) closeRequested_ = true;
    kb_.wipe();
    screen_ = Screen::REMOTE;
    nBtns_ = 0; pressedBtn_ = -1;
    header("Checking...");
  }
#endif
  void close() {
    active_ = false; closeRequested_ = false; kb_.wipe();
    tft_->setRotation(portrait_);
    Serial.println("[SETUP] settings closed");
  }

  /* ----- touch events: press / hold / release, debounced ----- */
  void pollTouch() {
    int16_t x, y;
    const bool raw = screen_ == Screen::CALIBRATE ? touch_->readRaw(x, y) : touch_->read(x, y);
    if (waitRelease_) { if (!raw) waitRelease_ = false; return; }   // the long press that opened us
    if (raw) {
      upCnt_ = 0;
      tx_ = x; ty_ = y; lastTouchMs_ = millis();
      if (!down_ && ++downCnt_ >= 2) { down_ = true; onPress(x, y); }
      else if (down_) onHold(x, y);
    } else {
      downCnt_ = 0;
      if (down_ && ++upCnt_ >= 2) { down_ = false; onRelease(tx_, ty_); }
    }
  }

  void onPress(int16_t x, int16_t y) {
    if (screen_ == Screen::CALIBRATE) return;
    if (isKeyboard()) { kb_.press(x, y); return; }
    pressedBtn_ = findBtn(x, y);
    if (pressedBtn_ >= 0) paintBtn(pressedBtn_, true);
  }
  void onHold(int16_t x, int16_t y) { if (isKeyboard()) kb_.hold(x, y); }
  void onRelease(int16_t x, int16_t y) {
    if (screen_ == Screen::CALIBRATE) { calibrationTap(x, y); return; }
    if (isKeyboard()) { keyboardResult(kb_.release(x, y)); return; }
    const int b = pressedBtn_;
    pressedBtn_ = -1;
    if (b < 0) return;
    paintBtn(b, false);
    if (btns_[b].enabled && btns_[b].r.contains(x, y)) onButton(btns_[b].id);
  }
  bool isKeyboard() const { return screen_ == Screen::PIN || screen_ == Screen::KEY_SSID || screen_ == Screen::KEY_PASS; }

  int findBtn(int16_t x, int16_t y) { for (int i = 0; i < nBtns_; i++) if (btns_[i].r.contains(x, y)) return i; return -1; }
  void addBtn(ui::Rect r, const char *label, uint8_t id, uint16_t accent = ui::CYAN, uint8_t size = 2, bool enabled = true) {
    if (nBtns_ < 10) btns_[nBtns_++] = {r, label, size, accent, id, enabled};
  }
  void paintBtn(int i, bool pressed) {
    const Button &b = btns_[i];
    if (screen_ != Screen::REMOTE && b.id >= B_ROW0) { drawRow(b.id - B_ROW0, pressed); return; }
    ui::button(g(), b.r, b.label, b.size, b.accent, pressed, b.enabled);
  }
  void drawButtons() { for (int i = 0; i < nBtns_; i++) paintBtn(i, false); }

  void header(const char *title) {
    g().fillScreen(ui::BG);
    g().fillRect(0, 0, 320, 28, ui::PANEL);
    g().drawFastHLine(0, 28, 320, ui::LINE);
    g().setTextSize(strlen(title) > 25 ? 1 : 2); g().setTextColor(ui::CYAN);
    g().setCursor(8, 7); g().print(title);
  }
  void text(int16_t x, int16_t y, const char *s, uint8_t size = 1, uint16_t color = ui::TEXT) {
    g().setTextSize(size); g().setTextColor(color); g().setCursor(x, y); g().print(s);
  }

  /* ----- screens ----- */
  void go(Screen s) {
    screen_ = s; nBtns_ = 0; pressedBtn_ = -1; statusHash_ = 0;
    switch (s) {
      case Screen::CALIBRATE: calStep_ = 0; drawCalibration(); break;
      case Screen::PIN: openPin("Admin web code"); break;
      case Screen::MENU: drawMenu(); break;
      case Screen::LIST: drawList(); break;
      case Screen::KEY_SSID: kb_.open(g(), "Hidden network: name (SSID)", 32, false, ssid_); break;
      case Screen::KEY_PASS: openPassword(nullptr); break;
      case Screen::CONNECTING: drawConnecting(); break;
      case Screen::RESULT: drawResult(); break;
      case Screen::FORGET: drawForget(); break;
      case Screen::HOTSPOT: wifiRequestSetupAp(true); drawHotspot(); break;
      case Screen::QR: drawQrScreen(); break;
    }
  }

  void openPin(const char *title) {
    char t[40];
    const uint32_t locked = adminLockedSeconds();
    if (locked) snprintf(t, sizeof(t), "Locked: wait %lu s", (unsigned long)locked);
    else strlcpy(t, title, sizeof(t));
    kb_.open(g(), t, 8, true, "", TftKeyboard::Mode::SYMBOLS);
  }
  void openPassword(const char *error) {
    char t[40];
    if (error) strlcpy(t, error, sizeof(t));
    else { strlcpy(t, "Password: ", sizeof(t)); strlcat(t, ssid_, sizeof(t)); }
    kb_.open(g(), t, 63, true, "");
  }

  void keyboardResult(TftKeyboard::Result r) {
    if (r == TftKeyboard::Result::NONE) return;
    if (screen_ == Screen::PIN) {
      if (r == TftKeyboard::Result::CANCEL) { kb_.wipe(); closeRequested_ = true; return; }
#ifdef MANAGED_BOX
      submit(0, kb_.text());
      return;
#else
      const bool ok = adminCheckPin(kb_.text());
      kb_.wipe();
      if (ok) { go(Screen::MENU); return; }
      char t[40];
      if (adminLockedSeconds()) snprintf(t, sizeof(t), "Locked: wait %lu s", (unsigned long)adminLockedSeconds());
      else snprintf(t, sizeof(t), "Wrong PIN (%u tries left)", adminTriesLeft());
      openPin(t);
#endif
      return;
    }
    if (r == TftKeyboard::Result::CANCEL) { kb_.wipe(); go(screen_ == Screen::KEY_PASS && nNets_ ? Screen::LIST : Screen::MENU); return; }
    if (screen_ == Screen::KEY_SSID) {
      if (!kb_.text()[0]) { kb_.open(g(), "Name needed (1-32 characters)", 32, false, ""); return; }
      strlcpy(ssid_, kb_.text(), sizeof(ssid_));
      go(Screen::KEY_PASS);
      return;
    }
    // KEY_PASS
    const size_t n = strlen(kb_.text());
    if (n != 0 && n < 8) {                                     // keep what was typed, explain
      char keep[65]; strlcpy(keep, kb_.text(), sizeof(keep));
      kb_.open(g(), "Password: 8-63 chars (empty = open)", 63, true, keep);
      memset(keep, 0, sizeof(keep));
      return;
    }
    startConnect(kb_.text());
    kb_.wipe();
  }

  void startConnect(const char *pass) {
    if (!wifiRequestConnect(ssid_, pass)) { openPassword("Invalid name or password"); return; }
    sawTrying_ = false; connectStart_ = millis();
    go(Screen::CONNECTING);
  }

  void onButton(uint8_t id) {
#ifdef MANAGED_BOX
    if (screen_ == Screen::REMOTE) {
      if (id == B_EXIT) closeRequested_ = true;
      else if (id >= B_ROW0) submit(id - B_ROW0);
      return;
    }
#endif
    switch (id) {
      case B_SCAN: case B_RESCAN: wifiRequestScan(); scanAskedMs_ = millis(); scanWaiting_ = true; scroll_ = 0; go(Screen::LIST); break;
      case B_HIDDEN: ssid_[0] = 0; nNets_ = 0; go(Screen::KEY_SSID); break;
      case B_HOTSPOT: go(Screen::HOTSPOT); break;
      case B_QR: go(Screen::QR); break;
      case B_FORGET: go(Screen::FORGET); break;
      case B_EXIT: closeRequested_ = true; break;
      case B_BACK: case B_OK: go(Screen::MENU); break;
      case B_UP: if (scroll_ >= 4) { scroll_ -= 4; drawList(); } break;
      case B_DOWN: if (scroll_ + 4 < nNets_) { scroll_ += 4; drawList(); } break;
      case B_CANCEL:
        if (screen_ == Screen::CONNECTING) wifiRequestCancel();
        go(Screen::MENU);
        break;
      case B_RETRY: go(Screen::KEY_PASS); break;
      case B_CONFIRM: wifiRequestForget(); go(Screen::MENU); break;
      case B_STOP_AP: wifiRequestSetupAp(false); go(Screen::MENU); break;
      case B_CAL: go(Screen::CALIBRATE); afterCal_ = Screen::MENU; break;
      default:
        if (id >= B_ROW0) {
          const WifiNetwork &w = nets_[id - B_ROW0];
          strlcpy(ssid_, w.ssid, sizeof(ssid_));
          if (w.secure) go(Screen::KEY_PASS); else startConnect("");
        }
    }
  }

  /* periodic refresh (every 500 ms) */
  void tick() {
    WifiStatus st; wifiGetStatus(st);
    switch (screen_) {
      case Screen::MENU: {
        const uint32_t h = (uint32_t)st.state * 31 + st.rssi / 4 + (uint32_t)st.lastError * 7 + st.apActive * 3 + st.quiet * 5 +
                           (uint32_t)st.ip[3] * 17 + st.ip[2] * 19 + st.channel * 11 + (st.retryInMs / 1000) * 13;
        if (h != statusHash_) { statusHash_ = h; drawStatus(st); }
        break;
      }
      case Screen::LIST:
        if (scanWaiting_ && !st.scanning && st.scanAgeMs < millis() - scanAskedMs_) { scanWaiting_ = false; drawList(); }
        break;
      case Screen::CONNECTING:
        if (st.change == WifiChange::TRYING) sawTrying_ = true;
        if ((sawTrying_ && st.change != WifiChange::TRYING) || millis() - connectStart_ > WIFI_CONNECT_TIMEOUT_MS + 10000) {
          resultOk_ = st.change == WifiChange::SUCCESS;
          if (resultOk_) {
            snprintf(resultLine1_, sizeof(resultLine1_), "Connected");
            snprintf(resultLine2_, sizeof(resultLine2_), "IP %s  channel %u", st.ip.toString().c_str(), st.channel);
            snprintf(resultLine3_, sizeof(resultLine3_), "Saved: used again after a restart.");
          } else {
            snprintf(resultLine1_, sizeof(resultLine1_), "%s", st.lastError != WifiError::NONE ? wifiErrorText(st.lastError) : "Could not connect");
            if (st.savedSsid[0]) snprintf(resultLine2_, sizeof(resultLine2_), "Previous network kept:");
            else snprintf(resultLine2_, sizeof(resultLine2_), "No network saved: games still work offline.");
            snprintf(resultLine3_, sizeof(resultLine3_), "%s", st.savedSsid);
          }
          go(Screen::RESULT);
        } else {
          char t[24]; snprintf(t, sizeof(t), "%lu s", (unsigned long)((millis() - connectStart_) / 1000));
          g().fillRect(8, 120, 120, 16, ui::BG); text(8, 120, t, 2, ui::AMBER);
        }
        break;
      case Screen::HOTSPOT:
        drawHotspotInfo(st);
        break;
      case Screen::PIN: {                                       // count the lock-out down on screen
        if (adminLockedSeconds()) { g().fillRect(0, 0, 250, 18, ui::BG); char t[32]; snprintf(t, sizeof(t), "Locked: wait %lu s", (unsigned long)adminLockedSeconds()); text(6, 6, t, 1, ui::CORAL); }
        break;
      }
      default: break;
    }
  }

  void drawMenu() {
    header("Wi-Fi settings");
    addBtn({256, 3, 60, 22}, "Touch", B_CAL, ui::VIOLET, 1);
    const int16_t y0 = 120, h = 36, w = 154;
    addBtn({4, y0, w, h}, "Networks", B_SCAN);
    addBtn({162, y0, w, h}, "Hidden", B_HIDDEN);
    addBtn({4, (int16_t)(y0 + 40), w, h}, "Hotspot", B_HOTSPOT, ui::VIOLET);
    addBtn({162, (int16_t)(y0 + 40), w, h}, "QR code", B_QR, ui::VIOLET);
    addBtn({4, (int16_t)(y0 + 80), w, h}, "Forget", B_FORGET, ui::CORAL);
    addBtn({162, (int16_t)(y0 + 80), w, h}, "Exit", B_EXIT, ui::GREEN);
    drawButtons();
    WifiStatus st; wifiGetStatus(st);
    drawStatus(st);
  }

  void drawStatus(const WifiStatus &st) {
    g().fillRect(0, 30, 320, 88, ui::BG);
    const char *state = st.state == WifiState::CONNECTED ? "Connected" : st.state == WifiState::CONNECTING ? "Connecting..."
                      : st.state == WifiState::WAITING_RETRY ? "Offline" : "No network saved";
    const uint16_t col = st.state == WifiState::CONNECTED ? ui::GREEN : st.state == WifiState::CONNECTING ? ui::AMBER : ui::CORAL;
    text(8, 36, state, 2, col);
    if (st.state == WifiState::CONNECTED) ui::signalBars(g(), 290, 36, st.rssi);
    g().setTextSize(1); g().setTextColor(ui::MUTED);
    g().setCursor(8, 58); g().print("Network: "); g().setTextColor(ui::TEXT); wifi_ui_detail::printSsid(g(), st.ssid[0] ? st.ssid : "-", 40);
    char line[64];
    if (st.connected) snprintf(line, sizeof(line), "IP %s   channel %u   %d dBm", st.ip.toString().c_str(), st.channel, st.rssi);
    else snprintf(line, sizeof(line), "Radio on channel %u (hand module follows)", st.channel);
    text(8, 72, line, 1, ui::TEXT);
    line[0] = 0;
    if (st.lastError != WifiError::NONE && !st.connected) snprintf(line, sizeof(line), "Last error: %s", wifiErrorText(st.lastError));
    if (st.quiet && !st.connected) strlcpy(line, "Reconnect paused while a game runs", sizeof(line));
    else if (st.state == WifiState::WAITING_RETRY && st.retryInMs) {
      char r[24]; snprintf(r, sizeof(r), "%sretry in %lu s", line[0] ? " - " : "", (unsigned long)(st.retryInMs / 1000 + 1));
      strlcat(line, r, sizeof(line));
    }
    text(8, 86, line, 1, ui::AMBER);
    if (st.apActive) {
      snprintf(line, sizeof(line), "Hotspot %s on (%u connected)", WIFI_AP_SSID, st.apClients);
      text(8, 100, line, 1, ui::VIOLET);
    }
  }

  void drawRow(uint8_t i, bool pressed) {
    const int16_t y = 32 + (i - scroll_) * 43;
    const ui::Rect r{4, y, 312, 40};
    const WifiNetwork &w = nets_[i];
    g().fillRoundRect(r.x, r.y, r.w, r.h, 6, pressed ? ui::CYAN : ui::KEY);
    g().drawRoundRect(r.x, r.y, r.w, r.h, 6, ui::LINE);
    g().setTextSize(2); g().setTextColor(pressed ? ui::DARK : ui::TEXT); g().setCursor(12, y + 12);
    wifi_ui_detail::printSsid(g(), w.ssid, 21);
    if (w.secure) ui::lockIcon(g(), 270, y + 14, pressed ? ui::DARK : ui::MUTED);
    ui::signalBars(g(), 288, y + 12, w.rssi, pressed ? ui::DARK : ui::CYAN);
  }

  void drawList() {
    header("Networks");
    nBtns_ = 0;
    addBtn({4, 206, 100, 32}, "Back", B_BACK);
    addBtn({108, 206, 100, 32}, "Rescan", B_RESCAN, ui::VIOLET);
    WifiStatus st; wifiGetStatus(st);
    if (scanWaiting_ || st.scanning) { text(8, 90, "Scanning...", 2, ui::AMBER); text(8, 118, "about 3 seconds", 1, ui::MUTED); drawButtons(); return; }
    nNets_ = wifiGetNetworks(nets_, WIFI_SCAN_MAX);
    if (!nNets_) { text(8, 90, "No networks found", 2, ui::CORAL); text(8, 118, "Use Hidden for a hidden network, or Rescan.", 1, ui::MUTED); drawButtons(); return; }
    addBtn({212, 206, 50, 32}, "^", B_UP, ui::CYAN, 2, scroll_ > 0);
    addBtn({266, 206, 50, 32}, "v", B_DOWN, ui::CYAN, 2, scroll_ + 4 < nNets_);
    for (uint8_t i = scroll_; i < nNets_ && i < scroll_ + 4; i++) addBtn({4, (int16_t)(32 + (i - scroll_) * 43), 312, 40}, "", B_ROW0 + i);
    drawButtons();
  }

  void drawConnecting() {
    header("Connecting");
    g().setTextSize(2); g().setTextColor(ui::TEXT); g().setCursor(8, 50); g().print("Trying ");
    wifi_ui_detail::printSsid(g(), ssid_, 18);
    text(8, 80, "The previous network is kept if this fails.", 1, ui::MUTED);
    text(8, 96, "Up to 20 seconds.", 1, ui::MUTED);
    addBtn({4, 206, 312, 32}, "Cancel", B_CANCEL, ui::CORAL);
    drawButtons();
  }

  void drawResult() {
    header(resultOk_ ? "Connected" : "Not connected");
    text(8, 50, resultLine1_, 2, resultOk_ ? ui::GREEN : ui::CORAL);
    text(8, 84, resultLine2_, 1, ui::TEXT);
    g().setCursor(8, 100); g().setTextColor(ui::TEXT); wifi_ui_detail::printSsid(g(), resultLine3_, 50);
    if (resultOk_) addBtn({4, 206, 312, 32}, "OK", B_OK, ui::GREEN);
    else { addBtn({4, 206, 154, 32}, "Try again", B_RETRY, ui::AMBER); addBtn({162, 206, 154, 32}, "OK", B_OK); }
    drawButtons();
  }

  void drawForget() {
    header("Forget network");
    WifiStatus st; wifiGetStatus(st);
    if (!st.savedSsid[0]) { text(8, 50, "No network is saved.", 2, ui::MUTED); addBtn({4, 206, 312, 32}, "Back", B_BACK); drawButtons(); return; }
    g().setTextSize(2); g().setTextColor(ui::TEXT); g().setCursor(8, 50); g().print("Forget ");
    wifi_ui_detail::printSsid(g(), st.savedSsid, 18); g().print("?");
    text(8, 84, "The console goes offline until a new network", 1, ui::MUTED);
    text(8, 98, "is set. Games keep working offline.", 1, ui::MUTED);
    addBtn({4, 206, 154, 32}, "Cancel", B_BACK);
    addBtn({162, 206, 154, 32}, "Forget", B_CONFIRM, ui::CORAL);
    drawButtons();
  }

  bool hotspotDrawn_ = false;
  void drawHotspot() {
    header("Setup hotspot");
    hotspotDrawn_ = false;
    addBtn({4, 206, 154, 32}, "Stop hotspot", B_STOP_AP, ui::CORAL);
    addBtn({162, 206, 154, 32}, physical_ ? "Menu" : "Back", B_BACK);
    drawButtons();
    text(8, 50, "Starting...", 2, ui::AMBER);
  }
  void drawHotspotInfo(const WifiStatus &st) {
    if (!st.apActive) return;
    if (!hotspotDrawn_) {                                       // static part, once
      hotspotDrawn_ = true;
      g().fillRect(0, 30, 320, 174, ui::BG);
      text(8, 36, "1. Join Wi-Fi", 1, ui::MUTED);
      text(8, 48, WIFI_AP_SSID, 2, ui::TEXT);
      text(8, 72, "Password", 1, ui::MUTED);
      text(8, 84, wifiSetupApPassword(), 3, ui::CYAN);           // shown ONLY here, on the console itself
      text(8, 116, "2. Open", 1, ui::MUTED);
      char url[48]; snprintf(url, sizeof(url), "%s/settings.html", st.apIp.toString().c_str());
      text(8, 128, url, 1, ui::TEXT);
      char join[96]; snprintf(join, sizeof(join), "WIFI:T:WPA;S:%s;P:%s;;", WIFI_AP_SSID, wifiSetupApPassword());
      wifi_ui_detail::drawQr(g(), 188, 34, 128, join);
      memset(join, 0, sizeof(join));
    }
    char line[48];
    snprintf(line, sizeof(line), "Closes in %lu:%02lu  %u joined", (unsigned long)(st.apSecondsLeft / 60),
             (unsigned long)(st.apSecondsLeft % 60), st.apClients);
    g().fillRect(0, 150, 186, 50, ui::BG);
    text(8, 156, line, 1, ui::AMBER);
    if (st.change == WifiChange::TRYING) text(8, 172, "Connecting to the new network...", 1, ui::AMBER);
    else if (st.change == WifiChange::SUCCESS && st.connected) text(8, 172, "New network saved.", 1, ui::GREEN);
    else if (st.change == WifiChange::FAILED) text(8, 172, wifiErrorText(st.lastError), 1, ui::CORAL);
  }

  void drawQrScreen() {
    header("Open the dashboard");
    addBtn({4, 206, 312, 32}, "Back", B_BACK);
    drawButtons();
    WifiStatus st; wifiGetStatus(st);
    char url[40];
    if (st.connected) snprintf(url, sizeof(url), "http://%s/", st.ip.toString().c_str());
    else if (st.apActive) snprintf(url, sizeof(url), "http://%s/", st.apIp.toString().c_str());
    else { text(8, 60, "Not connected.", 2, ui::CORAL); text(8, 90, "Choose a network or start the hotspot.", 1, ui::MUTED); return; }
    wifi_ui_detail::drawQr(g(), 8, 34, 168, url);
    text(186, 40, "Scan with a phone", 1, ui::MUTED);
    text(186, 56, "on the same Wi-Fi:", 1, ui::MUTED);
    text(186, 80, url + 7, 1, ui::TEXT);
    text(186, 104, "or", 1, ui::MUTED);
    text(186, 120, WIFI_HOSTNAME ".local", 1, ui::TEXT);
    text(186, 144, "Settings page:", 1, ui::MUTED);
    text(186, 158, "/settings.html", 1, ui::TEXT);
  }

  /* ----- touch calibration: tap 3 crosses ----- */
  void drawCalibration() {
    g().fillScreen(ui::BG);
    text(40, 100, "Touch calibration", 2, ui::CYAN);
    text(40, 126, "Tap the centre of each cross", 1, ui::TEXT);
    static const int16_t PX[3] = {20, 300, 20}, PY[3] = {20, 20, 220};
    const int16_t x = PX[calStep_], y = PY[calStep_];
    g().drawFastHLine(x - 10, y, 21, ui::AMBER); g().drawFastVLine(x, y - 10, 21, ui::AMBER);
    g().drawCircle(x, y, 6, ui::AMBER);
  }
  void calibrationTap(int16_t rx, int16_t ry) {
    calRaw_[calStep_ * 2] = rx; calRaw_[calStep_ * 2 + 1] = ry;
    if (++calStep_ < 3) { drawCalibration(); return; }
    if (!touch_->setCalibration(calRaw_[0], calRaw_[1], calRaw_[2], calRaw_[3], calRaw_[4], calRaw_[5])) {
      calStep_ = 0; drawCalibration(); text(40, 150, "Not accurate, again please", 1, ui::CORAL); return;
    }
    Serial.println("[SETUP] touch calibration saved");
    go(afterCal_);
  }
};

#endif  // WIFI_SETTINGS_UI_H
