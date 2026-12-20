// Tiny test helper for the PC tests (no framework to install).
#pragma once
#include <cmath>
#include <cstdio>
static int g_fail = 0, g_checks = 0;
#define CHECK(cond) do { g_checks++; if (!(cond)) { g_fail++; \
  std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); } } while (0)
#define CHECK_EQ(a, b) do { g_checks++; long long _a = (long long)(a), _b = (long long)(b); \
  if (_a != _b) { g_fail++; std::printf("  FAIL %s:%d  %s == %s  (%lld vs %lld)\n", \
  __FILE__, __LINE__, #a, #b, _a, _b); } } while (0)
#define CHECK_NEAR(a, b, tol) do { g_checks++; double _a = (a), _b = (b); \
  if (std::fabs(_a - _b) > (tol)) { g_fail++; std::printf("  FAIL %s:%d  %s ~ %s  (%.3f vs %.3f)\n", \
  __FILE__, __LINE__, #a, #b, _a, _b); } } while (0)
#define RUN(t) do { std::printf("- %s\n", #t); t(); } while (0)
#define TEST_SUMMARY() (std::printf("\n%d checks, %d failed: %s\n", g_checks, g_fail, \
  g_fail ? "FAILED" : "PASSED"), g_fail ? 1 : 0)
