// Native test: which tapped chips the console offers to the website (player_admin.h).
//   g++ -std=c++17 -I"<Arduino libraries>/ArduinoJson/src" "Unit Tests/unknown_chip_test.cpp" -o unknown_chip_test
#include <ArduinoJson.h>
#include <cassert>
#include <cstdio>
#include <string>
#define PLAYER_STORE_HOST_TEST
using String=std::string;
#ifndef __APPLE__
size_t strlcpy(char *dst,const char *src,size_t n) { snprintf(dst,n,"%s",src); return strlen(src); }
#endif
uint32_t now=50000;
uint32_t millis() { return now; }
struct Preferences {
  bool begin(const char*,bool) { return true; }
  bool isKey(const char*) { return false; }
  size_t getBytesLength(const char*) { return 0; }
  size_t getBytes(const char*,void*,size_t) { return 0; }
  size_t putBytes(const char*,const void*,size_t n) { return n; }
};
bool firebaseCanSend() { return true; }
bool firebaseGet(const char*,void(*)(bool,const String&)) { return true; }
#include "../ESP32/player_admin.h"

int main() {
  using namespace players;
  begin(true);
  received(true,"{\"revision\":1,\"profiles\":{\"P-1234567890ABCDEF1234\":{\"name\":\"Dana\",\"active\":false,\"difficulty\":1}},"
                "\"cards\":{\"04A1B2C3\":\"P-1234567890ABCDEF1234\"}}");
  assert(cache.dir.owner("04A1B2C3")==0);
  noteUnknown("04A1B2C3"); assert(!*unknown.card);              // belongs to a (disabled) player
  noteUnknown("XYZ"); assert(!*unknown.card);
  noteUnknown("04FFEE01"); assert(!strcmp(unknown.card,"04FFEE01") && unknown.taps==1);
  noteUnknown("04FFEE01"); assert(unknown.taps==2);             // tapped again: offered again
  now+=299999; expireUnknown(true); assert(*unknown.card);
  now+=1; expireUnknown(true); assert(!*unknown.card);          // 5 minutes
  noteUnknown("04FFEE01"); expireUnknown(false); assert(!*unknown.card);   // a game started
  noteUnknown("04FFEE01"); scan.token=7; expireUnknown(true); assert(!*unknown.card);   // an admin scans a card
  scan={};
  noteUnknown("04FFEE01");
  received(true,"{\"revision\":2,\"profiles\":{\"P-1234567890ABCDEF5678\":{\"name\":\"Maya\",\"active\":true,\"difficulty\":2}},"
                "\"cards\":{\"04FFEE01\":\"P-1234567890ABCDEF5678\"}}");
  expireUnknown(true); assert(!*unknown.card && cache.dir.identify("04FFEE01"));   // registered on the website
  puts("Unknown chip tests passed");
}
