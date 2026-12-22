#pragma once
#include <stdint.h>
#include <string.h>

// A registration owns the PN532 until save/cancel or its local deadline.
// Suppress the same physical presentation even if the gateway disconnects.
struct CardRegistration {
  char request[21] = {};
  char held[21] = {};
  uint32_t since = 0, lastSeen = 0;
  bool captured = false;

  bool active() const { return request[0] != 0; }
  bool begin(const char *token, uint32_t now) {
    if (active() || !token || strlen(token) != 20) return false;
    memcpy(request, token, sizeof(request));
    since = now;
    captured = false;
    return true;
  }
  bool expired(uint32_t now) const {
    return active() && now - since >= (captured ? 60000u : 30000u);
  }
  void clear() { request[0] = 0; captured = false; }
  bool suppress(const char *uid, uint32_t now) {
    const bool repeat = !strcmp(uid, held) && now - lastSeen < 1200;
    lastSeen = now;
    if (active() || repeat) {
      if (strlen(uid) <= 20) strcpy(held, uid);
      if (!repeat && !captured && active()) {
        since = now;
        captured = true;
        return false;
      }
      return true;
    }
    held[0] = 0;
    return false;
  }
};
