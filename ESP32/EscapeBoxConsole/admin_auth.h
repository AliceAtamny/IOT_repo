#pragma once
// Authorization on the device. These fields ONLY come from the authenticated
// outbound gateway connection. There is no listener or PIN fallback.
#include <cstring>
#include <cstdint>

namespace grants {
inline bool role(const char *actual,const char *expected) {
  return actual && !strcmp(actual,expected);
}
inline bool controls(const char *actor,const char *r,const char *scope,const char *current) {
  if (!actor || !*actor || !scope || !current || strcmp(scope,current)) return false;
  return role(r,"admin") || (*current && role(r,"facilitator"));
}
// Reset of a console that is IDLE or ENDED: any admin, or a facilitator the
// gateway has already checked for the sessions permission (G14). A running,
// paused or waiting game is still controlled only within the player's scope.
inline bool resetsIdle(const char *actor,const char *r,bool idleOrEnded) {
  return idleOrEnded && actor && *actor && (role(r,"admin") || role(r,"facilitator"));
}
// Difficulty of the next game (LEVEL): any admin or facilitator (the gateway and
// the database rules already checked the sessions permission). The console
// accepts it only while IDLE, so it can never change a running game.
inline bool setsLevel(const char *actor,const char *r,int level) {
  return level>=1 && level<=3 && actor && *actor && (role(r,"admin") || role(r,"facilitator"));
}
inline bool sequence(uint32_t received,uint32_t &last) {
  if (received<=last) return false;
  last=received;
  return true;
}
}
