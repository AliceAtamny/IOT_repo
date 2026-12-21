// Host test for the console's own grant checks (ESP32/admin_auth.h).
//   g++ -std=c++17 -Wall -Wextra -I ESP32 "Unit Tests/admin_auth_test.cpp" -o /tmp/admin-auth-test && /tmp/admin-auth-test
#include <cassert>
#include <cstdio>
#include "admin_auth.h"

int main() {
  using namespace grants;
  const char *P = "P-AAAAAAAAAAAAAAAAAAAA", *Q = "P-BBBBBBBBBBBBBBBBBBBB";
  // Scope must name the identified player; facilitators need one identified.
  assert(controls("alice", "admin", P, P));
  assert(controls("alice", "admin", "", ""));
  assert(controls("tom", "facilitator", P, P));
  assert(!controls("tom", "facilitator", "", ""));
  assert(!controls("tom", "facilitator", Q, P));
  assert(!controls("pat", "player", P, P));
  assert(!controls("", "admin", P, P));
  assert(!controls(nullptr, "admin", P, P));
  assert(!controls("tom", "Facilitator", P, P));          // exact role names only
  // Reset of an idle or ended console (G14).
  assert(resetsIdle("tom", "facilitator", true));
  assert(resetsIdle("alice", "admin", true));
  assert(!resetsIdle("tom", "facilitator", false));       // a game is running, paused or waiting
  assert(!resetsIdle("pat", "player", true));
  assert(!resetsIdle("", "admin", true));
  // Gateway messages are applied once, in order.
  uint32_t last = 0;
  assert(sequence(1, last) && sequence(5, last));
  assert(!sequence(5, last) && !sequence(3, last));
  std::puts("admin_auth: all checks passed");
}
