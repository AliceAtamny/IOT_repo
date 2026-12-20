/* =====================================================================
 * admin_auth.h · IoT Escape Box console · administrator PIN (touchscreen + website)
 * Wi-Fi settings are for administrators only: the PIN is asked on the touch
 * screen and by every /api/wifi request. A physically activated setup mode
 * (BOOT button held 3 s) opens the settings without the PIN.
 *
 * The PIN is stored in NVS ("admin" namespace). On a fresh install it is
 * ADMIN_PIN from secrets_local.h (git-ignored); change it later from the
 * website Settings page. 5 wrong PINs lock both screen and website for
 * 60 s, doubling each time (max 15 min). The PIN is never printed or sent.
 * ===================================================================== */
#ifndef ADMIN_AUTH_H
#define ADMIN_AUTH_H

#include <Arduino.h>
#include <Preferences.h>
#include "secrets_local.h"

#ifndef ADMIN_PIN
#define ADMIN_PIN "1234"            // define ADMIN_PIN in secrets_local.h; change it after installing
#define ADMIN_PIN_IS_DEFAULT 1
#endif

namespace admin_detail {
struct State {
  char pin[9] = "";
  uint8_t failures = 0;
  uint32_t lockedUntil = 0, lockMs = 60000;
  portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
};
inline State &s() { static State x; return x; }
}  // namespace admin_detail

/** Call once in setup(). */
inline void adminBegin() {
  using namespace admin_detail;
  Preferences p;
  p.begin("admin", false);
  if (p.isKey("pin")) p.getString("pin", s().pin, sizeof(s().pin));
  else strlcpy(s().pin, ADMIN_PIN, sizeof(s().pin));
  p.end();
#ifdef ADMIN_PIN_IS_DEFAULT
  Serial.println("[ADMIN] WARNING: default admin PIN in use. Set ADMIN_PIN in secrets_local.h or change it in Settings.");
#endif
}

/** Seconds left of a lock-out after too many wrong PINs (0 = not locked). */
inline uint32_t adminLockedSeconds() {
  using namespace admin_detail;
  portENTER_CRITICAL(&s().lock);
  const int32_t left = (int32_t)(s().lockedUntil - millis());
  portEXIT_CRITICAL(&s().lock);
  return left > 0 ? (left + 999) / 1000 : 0;
}

/** Checks a PIN (safe from any task). Counts failures and locks out. */
inline bool adminCheckPin(const char *pin) {
  using namespace admin_detail;
  if (!pin || adminLockedSeconds()) return false;
  portENTER_CRITICAL(&s().lock);
  const size_t a = strlen(pin), b = strlen(s().pin);
  uint8_t diff = a != b;
  for (size_t i = 0; i < b; i++) diff |= (uint8_t)(s().pin[i] ^ (i < a ? pin[i] : 0));   // no early exit
  if (!diff) { s().failures = 0; s().lockMs = 60000; }
  else if (++s().failures >= 5) {
    s().failures = 0;
    s().lockedUntil = millis() + s().lockMs;
    s().lockMs = min<uint32_t>(s().lockMs * 2, 900000);
  }
  portEXIT_CRITICAL(&s().lock);
  return !diff;
}
inline uint8_t adminTriesLeft() { return 5 - admin_detail::s().failures; }

/** New PIN: 4-8 digits. Stored in NVS. */
inline bool adminSetPin(const char *pin) {
  using namespace admin_detail;
  const size_t n = pin ? strlen(pin) : 0;
  if (n < 4 || n > 8) return false;
  for (size_t i = 0; i < n; i++) if (!isdigit((unsigned char)pin[i])) return false;
  Preferences p;
  if (!p.begin("admin", false)) return false;
  p.putString("pin", pin);
  p.end();
  portENTER_CRITICAL(&s().lock);
  strlcpy(s().pin, pin, sizeof(s().pin));
  portEXIT_CRITICAL(&s().lock);
  return true;
}

#endif  // ADMIN_AUTH_H
