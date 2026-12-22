/* =====================================================================
 * ui_theme.h · IoT Escape Box console · colours and drawing helpers for the TFT
 * Same palette as the website (Website/style.css tokens), high contrast.
 * ===================================================================== */
#ifndef UI_THEME_H
#define UI_THEME_H

#include <Adafruit_GFX.h>

constexpr uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b) {
  return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}
namespace ui {
constexpr uint16_t BG = rgb565(4, 8, 21);           // --bg
constexpr uint16_t PANEL = rgb565(11, 20, 40);      // --panel-solid
constexpr uint16_t KEY = rgb565(22, 35, 63);
constexpr uint16_t LINE = rgb565(79, 127, 191);     // --line-strong (opaque)
constexpr uint16_t TEXT = rgb565(238, 244, 255);    // --text
constexpr uint16_t MUTED = rgb565(182, 196, 221);   // --muted
constexpr uint16_t CYAN = rgb565(92, 211, 255);     // --cyan
constexpr uint16_t VIOLET = rgb565(167, 139, 250);  // --violet
constexpr uint16_t AMBER = rgb565(255, 181, 71);    // --amber
constexpr uint16_t CORAL = rgb565(255, 138, 122);   // --coral
constexpr uint16_t GREEN = rgb565(110, 231, 168);
constexpr uint16_t DARK = rgb565(3, 16, 31);        // text on cyan

struct Rect {
  int16_t x, y, w, h;
  bool contains(int16_t px, int16_t py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};

/** Text centred in a rectangle (default 6x8 font, scaled). */
inline void textCenter(Adafruit_GFX &g, const Rect &r, const char *s, uint8_t size, uint16_t color) {
  g.setTextSize(size);
  g.setTextColor(color);
  const int16_t tw = (int16_t)strlen(s) * 6 * size - size, th = 8 * size;
  g.setCursor(r.x + (r.w - tw) / 2, r.y + (r.h - th) / 2);
  g.print(s);
}

/** A button: filled, outlined, label centred. pressed = inverted (touch feedback). */
inline void button(Adafruit_GFX &g, const Rect &r, const char *label, uint8_t size = 2,
                   uint16_t accent = CYAN, bool pressed = false, bool enabled = true) {
  const uint16_t fill = pressed ? accent : KEY;
  const uint16_t fg = !enabled ? LINE : pressed ? DARK : TEXT;
  g.fillRoundRect(r.x, r.y, r.w, r.h, 6, fill);
  g.drawRoundRect(r.x, r.y, r.w, r.h, 6, enabled ? accent : LINE);
  textCenter(g, r, label, size, fg);
}

/** Arrow and "Back", centred in a button (at least 80 px wide). */
inline void backLabel(Adafruit_GFX &g, const Rect &r, uint16_t color) {
  const int16_t x = r.x + (r.w - 66) / 2, cy = r.y + r.h / 2;
  g.fillTriangle(x, cy, x + 9, cy - 8, x + 9, cy + 8, color);
  g.fillRect(x + 9, cy - 2, 6, 4, color);
  g.setTextSize(2); g.setTextColor(color);
  g.setCursor(x + 20, cy - 7);
  g.print("Back");
}

/** 4-bar signal strength icon (w ~18, h 14) at x,y (bottom-left origin y+14). */
inline void signalBars(Adafruit_GFX &g, int16_t x, int16_t y, int8_t rssi, uint16_t color = CYAN) {
  const int bars = rssi >= -55 ? 4 : rssi >= -67 ? 3 : rssi >= -78 ? 2 : rssi > -127 ? 1 : 0;
  for (int i = 0; i < 4; i++) {
    const int h = 4 + i * 3;
    if (i < bars) g.fillRect(x + i * 5, y + 14 - h, 3, h, color);
    else g.drawRect(x + i * 5, y + 14 - h, 3, h, LINE);
  }
}

/** Small padlock icon (10 x 12). */
inline void lockIcon(Adafruit_GFX &g, int16_t x, int16_t y, uint16_t color = MUTED) {
  g.drawRoundRect(x + 2, y, 6, 7, 3, color);
  g.fillRect(x, y + 5, 10, 7, color);
}
}  // namespace ui

#endif  // UI_THEME_H
