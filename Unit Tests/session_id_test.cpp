// PC unit test for ESP32/session_id.h (no Arduino needed):
//   g++ -std=c++17 -Wall -Wextra -I ../ESP32 session_id_test.cpp -o /tmp/session_id_test && /tmp/session_id_test
#include "session_id.h"
#include <cassert>
#include <cstdio>
#include <map>
#include <random>
#include <set>
#include <string>

struct MapStore {                 // stands in for NVS: survives "restarts", cleared by "flash erase"
  std::map<std::string, uint32_t> v;
  bool failWrites = false;
  uint32_t getU32(const char *k, uint32_t d) { auto it = v.find(k); return it == v.end() ? d : it->second; }
  bool putU32(const char *k, uint32_t x) { if (failWrites) return false; v[k] = x; return true; }
};
struct Rng { std::mt19937 *g; uint32_t operator()() { return (*g)(); } };

static std::string next(SessionIds<MapStore, Rng> &ids) {
  char id[SESSION_ID_SIZE];
  assert(ids.next(id, sizeof(id)));
  assert(sessionIdValid(id));
  return id;
}

int main() {
  std::mt19937 g(12345);
  std::set<std::string> seen;

  // Consecutive games on one console: unique, counter increases, install ID stays.
  MapStore nvs;
  { SessionIds<MapStore, Rng> ids(nvs, Rng{&g});
    std::string a = next(ids), b = next(ids), c = next(ids);
    assert(a.substr(0, 11) == b.substr(0, 11) && b.substr(0, 11) == c.substr(0, 11));
    assert(a.substr(11) == "000001" && b.substr(11) == "000002" && c.substr(11) == "000003");
    seen.insert({a, b, c}); }

  // Restart: same NVS -> continues, never repeats.
  { SessionIds<MapStore, Rng> ids(nvs, Rng{&g});
    std::string d = next(ids);
    assert(d.substr(11) == "000004" && !seen.count(d));
    seen.insert(d); }

  // Flash erase: NVS empty -> new install ID, counter restarts, still no collision.
  { MapStore erased;
    SessionIds<MapStore, Rng> ids(erased, Rng{&g});
    std::string e = next(ids);
    assert(e.substr(11) == "000001" && !seen.count(e));
    assert(e.substr(2, 8) != (*seen.begin()).substr(2, 8));
    seen.insert(e); }

  // Many consoles, many games each: all unique.
  for (int console = 0; console < 50; console++) {
    MapStore other;
    SessionIds<MapStore, Rng> ids(other, Rng{&g});
    for (int i = 0; i < 40; i++) { std::string id = next(ids); assert(seen.insert(id).second); }
  }

  // Counter exhausted: a new install ID, no reuse.
  { MapStore full; full.v["install"] = 0x12345678; full.v["session"] = 999999;
    SessionIds<MapStore, Rng> ids(full, Rng{&g});
    std::string id = next(ids);
    assert(id.substr(2, 8) != "12345678" && id.substr(11) == "000001"); }

  // Conflict reported by Firebase: renew() gives a different install ID.
  { MapStore c; SessionIds<MapStore, Rng> ids(c, Rng{&g});
    std::string a = next(ids);
    char b[SESSION_ID_SIZE];
    assert(ids.renew(b, sizeof(b)) && sessionIdValid(b) && a.substr(2, 8) != std::string(b).substr(2, 8)); }

  // NVS cannot be written: no ID (the game refuses START instead of reusing one).
  { MapStore broken; broken.failWrites = true;
    SessionIds<MapStore, Rng> ids(broken, Rng{&g});
    char id[SESSION_ID_SIZE] = "x";
    assert(!ids.next(id, sizeof(id)) && id[0] == 0); }

  // Format check (new and the old form kept for existing history).
  assert(sessionIdValid("S-000124") && sessionIdValid("S-3FA9C21B-000124"));
  for (const char *bad : {"S-00012", "S-3fa9c21b-000124", "S-3FA9C21B000124", "S-3FA9C21B-00012A", "X-000124", "S-3FA9C21B-0001245", "", "S-"})
    assert(!sessionIdValid(bad));

  printf("session_id_test: all %zu IDs unique, all checks passed\n", seen.size());
  return 0;
}
