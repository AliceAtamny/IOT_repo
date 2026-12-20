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
inline bool sequence(uint32_t received,uint32_t &last) {
  if (received<=last) return false;
  last=received;
  return true;
}
}
