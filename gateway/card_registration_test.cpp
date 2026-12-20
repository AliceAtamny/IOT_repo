#include "../ESP32/card_registration.h"
#include <cassert>
int main() {
  CardRegistration r;
  const char *token="01234567890123456789";
  assert(!r.begin("bad", 0));
  assert(r.begin(token, 0));
  assert(!r.begin(token, 0));
  assert(!r.expired(29999));
  assert(r.expired(30000));
  r.clear();
  assert(r.begin(token, 0xfffffff0u));
  assert(!r.expired(20));
  assert(!r.suppress("AABBCCDD", 21));
  assert(r.captured);
  assert(r.suppress("AABBCCDD", 75));
  assert(r.expired(60021));
  r.clear();
  assert(r.suppress("AABBCCDD", 100));
  assert(!r.suppress("AABBCCDD", 1400));
  assert(!r.active());
}
