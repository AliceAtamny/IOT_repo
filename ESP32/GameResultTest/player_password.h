#pragma once
/* =====================================================================
 * player_password.h · password login of a player, website on Firebase
 * Hosting (ESCAPE_CLOUD). The gateway build checks passwords itself.
 *
 * The website stores a salted PBKDF2-SHA256 hash in /playerLogins/<id> when a
 * player is added (Website/cloud.js). Only this console may read it. Nothing is
 * kept in flash, and the typed password is wiped as soon as it was compared.
 * 5 wrong passwords in a row lock password login for a minute.
 * ===================================================================== */
#include <ArduinoJson.h>
#ifndef PLAYER_STORE_HOST_TEST
#include <mbedtls/pkcs5.h>
#include "firebase_link.h"
#endif

namespace passwords {
enum class Check : uint8_t { IDLE, WAITING, OK, WRONG, NONE, FAILED };
constexpr uint32_t TIMEOUT_MS = 12000, LOCK_MS = 60000;
constexpr uint8_t MAX_WRONG = 5;
static Check result = Check::IDLE;
static bool asked = false;
static char typed[33] = "", player[23] = "";
static uint32_t since = 0, lockedAt = 0;
static uint8_t wrong = 0;

inline void wipe() { volatile char *p = typed; for (size_t i = 0; i < sizeof(typed); i++) p[i] = 0; }
inline bool locked() {
  if (wrong >= MAX_WRONG && millis() - lockedAt >= LOCK_MS) wrong = 0;
  return wrong >= MAX_WRONG;
}
inline bool fromHex(const char *s, uint8_t *out, size_t n) {
  if (strlen(s) != 2 * n || strspn(s, "0123456789ABCDEF") != 2 * n) return false;
  for (size_t i = 0; i < n; i++) {
    const char pair[3] = {s[2 * i], s[2 * i + 1], 0};
    out[i] = (uint8_t)strtoul(pair, nullptr, 16);
  }
  return true;
}
inline Check compare(const String &body) {
  if (body == "null") return Check::NONE;
  JsonDocument d;
  uint8_t salt[16], want[32], have[32];
  if (deserializeJson(d, body)) return Check::FAILED;
  const uint32_t rounds = d["rounds"] | 0U;
  if (rounds < 1000 || rounds > 20000 || !fromHex(d["salt"] | "", salt, sizeof(salt)) || !fromHex(d["hash"] | "", want, sizeof(want)) ||
      mbedtls_pkcs5_pbkdf2_hmac_ext(MBEDTLS_MD_SHA256, (const uint8_t *)typed, strlen(typed), salt, sizeof(salt),
                                    rounds, sizeof(have), have)) return Check::FAILED;
  uint8_t diff = 0;
  for (size_t i = 0; i < sizeof(have); i++) diff |= have[i] ^ want[i];
  return diff ? Check::WRONG : Check::OK;
}
inline void onLogin(bool ok, const String &body) {
  if (result != Check::WAITING || !asked) return;      // cancelled or timed out
  result = ok ? compare(body) : Check::FAILED;
  wipe();
  if (result == Check::OK) wrong = 0;
  else if (result == Check::WRONG && ++wrong >= MAX_WRONG) lockedAt = millis();
}
/** Start checking; then call poll() until it is not WAITING. */
inline void begin(const char *id, const char *password) {
  strlcpy(player, id, sizeof(player));
  // Longer than any stored password: cannot match, so compare it as empty.
  strlcpy(typed, strlen(password) < sizeof(typed) ? password : "", sizeof(typed));
  asked = false;
  since = millis();
  result = Check::WAITING;
}
inline void cancel() { result = Check::IDLE; wipe(); }
inline Check poll() {
  if (result != Check::WAITING) return result;
  if (millis() - since >= TIMEOUT_MS) { result = Check::FAILED; wipe(); }
  else if (!asked && firebaseCanSend()) asked = firebaseGet(String("/playerLogins/") + player, onLogin);
  return result;
}
}  // namespace passwords
