// PC stand-in for the few Arduino calls HandLinkSender uses (link simulation only).
#pragma once
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
extern uint32_t g_simMillis;
extern bool g_simQuiet;
inline uint32_t millis() { return g_simMillis; }
template <class T> T constrain(T v, T lo, T hi) { return v < lo ? lo : (v > hi ? hi : v); }
struct String {
  std::string s;
  String(const char* c = "") : s(c) {}
  const char* c_str() const { return s.c_str(); }
};
struct SimSerial {
  void printf(const char* f, ...) {
    if (g_simQuiet) return;
    va_list a; va_start(a, f); std::vprintf(f, a); va_end(a);
  }
  void println(const char* s) { if (!g_simQuiet) std::printf("%s\n", s); }
};
extern SimSerial Serial;
