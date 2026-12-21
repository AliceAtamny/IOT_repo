/* =====================================================================
 * session_id.h · IoT Escape Box console · globally unique session IDs
 *
 * FORMAT  "S-<INSTALL>-<COUNTER>", e.g. "S-3FA9C21B-000124"
 *   INSTALL  8 hex digits, random, created the first time the console's NVS
 *            is empty and stored there. A flash erase gives a NEW install ID,
 *            and two consoles have different ones (random 32 bits), so their
 *            counters can never produce the same session ID.
 *   COUNTER  6 digits, +1 per START, saved in NVS BEFORE the game begins, so a
 *            reset never reuses a number (a game stopped by RESET uses one up).
 *            After 999999 a new install ID is drawn and counting restarts.
 * The older form "S-000124" (before this change) stays valid everywhere for
 * history that is already in Firebase.
 *
 * Firebase is the final guard: the rules only create a session or accept the
 * identical record again (idempotent retry); they never change an existing
 * one. If an upload is refused because a DIFFERENT game already has the ID
 * (practically impossible, but possible if two consoles drew the same install
 * ID), game_results.h asks for a fresh ID with sessionIdRenew() and uploads
 * under it; the existing record is never touched.
 *
 * Header-only and Arduino-free in its core (SessionIds<Store>), so it is
 * unit-tested on a PC: "Unit Tests/session_id_test.cpp".
 * ===================================================================== */
#ifndef SESSION_ID_H
#define SESSION_ID_H

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <ctype.h>

#define SESSION_ID_LEN 17                 // "S-XXXXXXXX-NNNNNN"
#define SESSION_ID_SIZE (SESSION_ID_LEN + 1)

/** True for "S-XXXXXXXX-NNNNNN" (uppercase hex, digits) and the old "S-NNNNNN". */
inline bool sessionIdValid(const char *id) {
  if (!id || id[0] != 'S' || id[1] != '-') return false;
  const size_t n = strlen(id);
  if (n == 8) { for (int i = 2; i < 8; i++) if (!isdigit((unsigned char)id[i])) return false; return true; }
  if (n != SESSION_ID_LEN || id[10] != '-') return false;
  for (int i = 2; i < 10; i++) if (!isdigit((unsigned char)id[i]) && !(id[i] >= 'A' && id[i] <= 'F')) return false;
  for (int i = 11; i < 17; i++) if (!isdigit((unsigned char)id[i])) return false;
  return true;
}

/** Store: getU32(key, default) / putU32(key, value) -> bool (Preferences on the ESP32,
 *  a map in the PC test). Random: uint32_t() returning a random number. */
template <class Store, class Random>
class SessionIds {
 public:
  SessionIds(Store &store, Random random) : store_(store), random_(random) {}

  /** Next ID, saved before it is returned. False (and out = "") if NVS can't be written. */
  bool next(char *out, size_t len) {
    if (len) out[0] = 0;
    uint32_t install = store_.getU32("install", 0);
    if (!install && !(install = newInstall())) return false;
    uint32_t n = store_.getU32("session", 0) + 1;
    if (n > 999999) {                             // counter exhausted: new install ID, start again
      if (!(install = newInstall())) return false;
      n = 1;
    }
    if (!store_.putU32("session", n)) return false;
    snprintf(out, len, "S-%08lX-%06lu", (unsigned long)install, (unsigned long)n);
    return true;
  }

  /** This console's current install ID (drawn and saved on first use; 0 if NVS fails).
   *  Reported to the gateway, which registers "S-<install>-" as the console's
   *  session-ID prefix for the Firebase rules. */
  uint32_t install() {
    const uint32_t v = store_.getU32("install", 0);
    return v ? v : newInstall();
  }

  /** A different game already has an ID of ours in Firebase: draw a new install
   *  ID (so this console stops colliding) and return a fresh ID. */
  bool renew(char *out, size_t len) {
    if (!newInstall()) { if (len) out[0] = 0; return false; }
    if (!store_.putU32("session", 0)) { if (len) out[0] = 0; return false; }
    return next(out, len);
  }

 private:
  Store &store_;
  Random random_;
  uint32_t newInstall() {
    const uint32_t old = store_.getU32("install", 0);
    uint32_t v = 0;
    for (int i = 0; i < 8 && (v == 0 || v == old); i++) v = random_();
    if (v == 0 || v == old || !store_.putU32("install", v)) return 0;
    if (!store_.putU32("session", 0)) return 0;
    return v;
  }
};

#ifdef ARDUINO
#include <Preferences.h>
#include <esp_random.h>
/* The console's IDs, in the same NVS namespace as before ("console"). */
namespace session_id_detail {
struct NvsStore {
  Preferences prefs;
  bool open = false;
  bool begin() { if (!open) open = prefs.begin("console", false); return open; }
  uint32_t getU32(const char *k, uint32_t d) { return begin() ? prefs.getUInt(k, d) : d; }
  bool putU32(const char *k, uint32_t v) { return begin() && prefs.putUInt(k, v) == sizeof(v); }
};
inline NvsStore &store() { static NvsStore s; return s; }
inline uint32_t rnd() { return esp_random(); }
inline SessionIds<NvsStore, uint32_t (*)()> &ids() { static SessionIds<NvsStore, uint32_t (*)()> s(store(), rnd); return s; }
}  // namespace session_id_detail

/** Allocates the next session ID (saved in NVS first). */
inline bool sessionIdNext(char *out, size_t len) { return session_id_detail::ids().next(out, len); }
/** The current install ID (see SessionIds::install). */
inline uint32_t sessionInstallId() { return session_id_detail::ids().install(); }
/** Fresh ID after a conflict reported by Firebase (see game_results.h). */
inline bool sessionIdRenew(char *out, size_t len) { return session_id_detail::ids().renew(out, len); }
#endif

#endif  // SESSION_ID_H
