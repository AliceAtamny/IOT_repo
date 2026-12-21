/* =====================================================================
 * tft_keyboard.h · IoT Escape Box console · reusable on-screen keyboard
 * For the 2.8" ILI9341 in landscape (320 x 240) with the XPT2046 touch.
 *
 *   - Three modes: abc, ABC, 123/#@ (mode key cycles; the typed text is kept)
 *   - All 95 printable ASCII characters: letters in abc/ABC, digits and 30
 *     symbols in 123/#@, ` and ~ on the letter pages, space on the space bar
 *   - 10 x 4 key grid, keys 28 x 34 px with 4 px gaps, size-2 labels,
 *     white on dark with a cyan outline; a pressed key turns cyan (feedback)
 *   - Backspace (repeats while held), space, clear, cancel (X), confirm (OK),
 *     eye button shows/hides a password, counter "n/max"
 *   - Long text: the field shows the end of the text with a "<" marker
 * Non-blocking: call press()/hold()/release() with touch events; draw() once.
 * ===================================================================== */
#ifndef TFT_KEYBOARD_H
#define TFT_KEYBOARD_H

#include <Adafruit_GFX.h>
#include "ui_theme.h"

class TftKeyboard {
 public:
  enum class Result : uint8_t { NONE, OK, CANCEL, BACK };
  enum class Mode : uint8_t { LOWER, UPPER, SYMBOLS };

  /** title: shown above the field. masked: password (dots until the eye is pressed).
   *  back: a "< Back" button left of the field (Result::BACK). */
  void open(Adafruit_GFX &g, const char *title, uint16_t maxLen, bool masked, const char *initial = "",
            Mode mode = Mode::LOWER, bool canReveal = true, bool back = false) {
    g_ = &g; back_ = back;
    strlcpy(title_, title, sizeof(title_));
    maxLen_ = min<uint16_t>(maxLen, sizeof(text_) - 1);
    masked_ = masked; canReveal_ = canReveal; reveal_ = false; mode_ = mode;
    wipe();
    strlcpy(text_, initial ? initial : "", maxLen_ + 1);
    pressedKey_ = -1;
    draw();
  }
  const char *text() const { return text_; }
  void wipe() { memset(text_, 0, sizeof(text_)); }      // call after reading a password

  void draw() {
    Adafruit_GFX &g = *g_;
    g.fillScreen(ui::BG);
    g.setTextSize(1); g.setTextColor(ui::MUTED);
    g.setCursor(back_ ? 92 : 6, 6); g.print(title_);
    if (back_) drawBack(false);
    drawField();
    drawGrid();
    for (int k = 0; k < CTRL_COUNT; k++) drawCtrl(k, false);
  }

  /** Touch went down at (x,y): visual feedback only. */
  void press(int16_t x, int16_t y) {
    pressedKey_ = hit(x, y);
    paintKey(pressedKey_, true);
    holdStart_ = millis(); lastRepeat_ = 0;
  }
  /** Touch is held: backspace repeats after 450 ms, every 110 ms. */
  void hold(int16_t x, int16_t y) {
    if (pressedKey_ != KEY_BACK || hit(x, y) != KEY_BACK) return;
    const uint32_t now = millis();
    if (now - holdStart_ > 450 && now - lastRepeat_ > 110) { lastRepeat_ = now; backspace(); }
  }
  /** Touch released at (x,y): the key under it is typed if it is the pressed one. */
  Result release(int16_t x, int16_t y) {
    const int k = pressedKey_;
    pressedKey_ = -1;
    paintKey(k, false);
    if (k < 0 || hit(x, y) != k) return Result::NONE;
    if (k < 40) { type(chars()[k / 10][k % 10]); return Result::NONE; }
    switch (k) {
      case KEY_MODE: mode_ = mode_ == Mode::LOWER ? Mode::UPPER : mode_ == Mode::UPPER ? Mode::SYMBOLS : Mode::LOWER;
                     drawGrid(); drawCtrl(0, false); break;
      case KEY_SPACE: type(' '); break;
      case KEY_BACK: if (lastRepeat_ == 0) backspace(); break;
      case KEY_EYE: if (masked_ && canReveal_) { reveal_ = !reveal_; drawField(); drawCtrl(3, false); } break;
      case KEY_CLEAR: text_[0] = 0; drawField(); break;
      case KEY_CANCEL: return Result::CANCEL;
      case KEY_OK: return Result::OK;
      case KEY_LEAVE: return Result::BACK;
    }
    return Result::NONE;
  }

 private:
  static constexpr int KEY_MODE = 40, KEY_SPACE = 41, KEY_BACK = 42, KEY_EYE = 43, KEY_CLEAR = 44, KEY_CANCEL = 45, KEY_OK = 46, KEY_LEAVE = 47;
  static constexpr int CTRL_COUNT = 7;
  static constexpr int16_t GRID_Y = 58, ROW_H = 37, COL_W = 32, KEY_W = 28, KEY_H = 34, CTRL_Y = 206, CTRL_H = 32;

  Adafruit_GFX *g_ = nullptr;
  char title_[40] = "";
  char text_[257] = "";  // Also accommodates full email addresses
  uint16_t maxLen_ = 63;
  bool masked_ = false, canReveal_ = true, reveal_ = false, back_ = false;
  Mode mode_ = Mode::LOWER;
  int pressedKey_ = -1;
  uint32_t holdStart_ = 0, lastRepeat_ = 0;

  typedef const char *Rows[4];
  const Rows &chars() const {
    static const Rows LOWER = {"qwertyuiop", "asdfghjkl'", "zxcvbnm,.-", "`~@#!?/:_;"};
    static const Rows UPPER = {"QWERTYUIOP", "ASDFGHJKL\"", "ZXCVBNM<>-", "`~@#!?/:_;"};
    static const Rows SYMS = {"1234567890", "!@#$%^&*()", "-_=+[]{};:", "'\",./?<>\\|"};
    return mode_ == Mode::LOWER ? LOWER : mode_ == Mode::UPPER ? UPPER : SYMS;
  }
  static ui::Rect ctrlRect(int i) {
    static const int16_t X[CTRL_COUNT] = {2, 50, 126, 168, 206, 244, 282};
    static const int16_t W[CTRL_COUNT] = {46, 74, 40, 36, 36, 36, 36};
    return {X[i], CTRL_Y, W[i], CTRL_H};
  }
  static ui::Rect keyRect(int k) { return {(int16_t)(k % 10 * COL_W + 2), (int16_t)(GRID_Y + k / 10 * ROW_H), KEY_W, KEY_H}; }

  int hit(int16_t x, int16_t y) const {
    for (int k = 0; k < 40; k++) {                              // generous: the whole cell counts
      const ui::Rect r = keyRect(k);
      if (x >= r.x - 2 && x < r.x + COL_W - 2 && y >= r.y - 1 && y < r.y + ROW_H - 1) return k;
    }
    for (int i = 0; i < CTRL_COUNT; i++) if (ctrlRect(i).contains(x, y)) return 40 + i;
    if (back_ && x < 88 && y < 56) return KEY_LEAVE;
    return -1;
  }

  void paintKey(int k, bool pressed) {
    if (k < 0) return;
    if (k < 40) {
      char s[2] = {chars()[k / 10][k % 10], 0};
      ui::button(*g_, keyRect(k), s, 2, ui::CYAN, pressed);
    } else if (k == KEY_LEAVE) drawBack(pressed);
    else drawCtrl(k - 40, pressed);
  }
  void drawBack(bool pressed) {
    const ui::Rect r{2, 4, 84, 50};
    ui::button(*g_, r, "", 2, ui::AMBER, pressed);
    ui::backLabel(*g_, r, pressed ? ui::DARK : ui::TEXT);
  }
  void drawGrid() { for (int k = 0; k < 40; k++) paintKey(k, false); }

  void drawCtrl(int i, bool pressed) {
    Adafruit_GFX &g = *g_;
    const ui::Rect r = ctrlRect(i);
    switch (i) {
      case 0: ui::button(g, r, mode_ == Mode::LOWER ? "abc" : mode_ == Mode::UPPER ? "ABC" : "123", 2, ui::VIOLET, pressed); break;
      case 1: ui::button(g, r, "space", 1, ui::CYAN, pressed); break;
      case 2: {                                                   // backspace icon
        ui::button(g, r, "", 1, ui::AMBER, pressed);
        const uint16_t c = pressed ? ui::DARK : ui::TEXT;
        const int16_t cx = r.x + r.w / 2, cy = r.y + r.h / 2;
        g.fillTriangle(cx - 12, cy, cx - 5, cy - 7, cx - 5, cy + 7, c);
        g.fillRect(cx - 5, cy - 7, 16, 15, c);
        g.drawLine(cx - 1, cy - 4, cx + 7, cy + 4, pressed ? ui::AMBER : ui::KEY);
        g.drawLine(cx - 1, cy + 4, cx + 7, cy - 4, pressed ? ui::AMBER : ui::KEY);
        break;
      }
      case 3: {                                                   // eye icon (crossed when hidden)
        ui::button(g, r, "", 1, ui::CYAN, pressed, masked_ && canReveal_);
        const uint16_t c = !masked_ || !canReveal_ ? ui::LINE : pressed ? ui::DARK : ui::TEXT;
        const int16_t cx = r.x + r.w / 2, cy = r.y + r.h / 2;
        g.drawCircle(cx, cy, 8, c); g.fillCircle(cx, cy, 3, c);
        if (masked_ && !reveal_) g.drawLine(cx - 10, cy + 8, cx + 10, cy - 8, c);
        break;
      }
      case 4: ui::button(g, r, "CLR", 1, ui::AMBER, pressed); break;
      case 5: ui::button(g, r, "X", 2, ui::CORAL, pressed); break;
      case 6: ui::button(g, r, "OK", 2, ui::GREEN, pressed); break;
    }
  }

  void drawField() {
    Adafruit_GFX &g = *g_;
    const ui::Rect f{(int16_t)(back_ ? 90 : 4), 20, (int16_t)(back_ ? 226 : 312), 34};
    g.fillRoundRect(f.x, f.y, f.w, f.h, 6, ui::PANEL);
    g.drawRoundRect(f.x, f.y, f.w, f.h, 6, ui::CYAN);
    const size_t n = strlen(text_);
    const size_t visible = back_ ? 16 : 23;                                    // 12 px per character at size 2
    const size_t from = n > visible ? n - visible + 1 : 0;
    g.setTextSize(2);
    g.setCursor(f.x + 8, f.y + 9);
    if (from) { g.setTextColor(ui::AMBER); g.print('<'); }
    g.setTextColor(ui::TEXT);
    for (size_t i = from; i < n; i++) g.print(masked_ && !reveal_ ? '*' : text_[i]);
    g.fillRect(g.getCursorX() + 1, f.y + 24, 10, 3, ui::CYAN);    // cursor
    char cnt[12];
    snprintf(cnt, sizeof(cnt), "%u/%u", (unsigned)n, maxLen_);
    g.fillRect(250, 4, 66, 12, ui::BG);
    g.setTextSize(1); g.setTextColor(n >= maxLen_ ? ui::AMBER : ui::MUTED);
    g.setCursor(316 - (int16_t)strlen(cnt) * 6, 6); g.print(cnt);
  }

  void type(char c) {
    const size_t n = strlen(text_);
    if (n >= maxLen_) return;
    text_[n] = c; text_[n + 1] = 0;
    drawField();
  }
  void backspace() {
    const size_t n = strlen(text_);
    if (n) { text_[n - 1] = 0; drawField(); }
  }
};

#endif  // TFT_KEYBOARD_H
