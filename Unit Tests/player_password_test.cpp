// Native test: the console checks a hash made by the website (player_password.h).
//   Windows: g++ -std=c++17 -I"<Arduino libraries>/ArduinoJson/src" "Unit Tests/player_password_test.cpp" -o player_password_test -lbcrypt
//   macOS:   the same command without -lbcrypt
#include <ArduinoJson.h>
#include <cassert>
#include <cstdio>
#include <string>
#ifdef __APPLE__
#include <CommonCrypto/CommonKeyDerivation.h>
#else
#include <windows.h>
#include <bcrypt.h>
size_t strlcpy(char *dst, const char *src, size_t n) { snprintf(dst, n, "%s", src); return strlen(src); }
#endif
#define PLAYER_STORE_HOST_TEST
using String = std::string;
uint32_t now = 1000;
uint32_t millis() { return now; }
#define MBEDTLS_MD_SHA256 0
int mbedtls_pkcs5_pbkdf2_hmac_ext(int, const uint8_t *pw, size_t n, const uint8_t *salt, size_t saltLen,
                                  uint32_t rounds, uint32_t size, uint8_t *out) {
#ifdef __APPLE__
  return CCKeyDerivationPBKDF(kCCPBKDF2, (const char *)pw, n, salt, saltLen, kCCPRFHmacAlgSHA256, rounds, out, size);
#else
  BCRYPT_ALG_HANDLE a;
  if (BCryptOpenAlgorithmProvider(&a, BCRYPT_SHA256_ALGORITHM, nullptr, BCRYPT_ALG_HANDLE_HMAC_FLAG)) return -1;
  const int r = BCryptDeriveKeyPBKDF2(a, (PUCHAR)pw, n, (PUCHAR)salt, saltLen, rounds, out, size, 0);
  BCryptCloseAlgorithmProvider(a, 0);
  return r;
#endif
}
bool canSend = true;
void (*answer)(bool, const String &) = nullptr;
String path;
bool firebaseCanSend() { return canSend; }
bool firebaseGet(const String &p, void (*cb)(bool, const String &)) { path = p; answer = cb; return true; }
#include "../ESP32/player_password.h"

using passwords::Check;
const char *ID = "P-1234567890ABCDEF1234";
// Made by passwordRecord('moon 42!') in Website/cloud.js.
const String SAVED = R"({"salt": "73F260225BACFCCB733B54F2E7ABA54D", "hash": "32B9BF64948679B86A47FAB1A0DE3405C591CF32B8E5248A2E6022D749AC29CC", "rounds": 10000})";
Check login(const char *password, bool ok = true, const String &body = SAVED) {
  passwords::begin(ID, password);
  assert(passwords::poll() == Check::WAITING);
  answer(ok, body);
  for (char c : passwords::typed) assert(!c);          // wiped
  return passwords::poll();
}

int main() {
  assert(login("moon 42!") == Check::OK && path == String("/playerLogins/") + ID);
  assert(login("moon 42?") == Check::WRONG);
  assert(login("") == Check::WRONG);
  assert(login("moon 42!moon 42!moon 42!moon 42!moon 42!") == Check::WRONG);
  assert(login("moon 42!", true, "null") == Check::NONE);
  assert(login("moon 42!", false, "") == Check::FAILED);
  assert(login("moon 42!", true, "{\"salt\":\"00\",\"hash\":\"00\",\"rounds\":10000}") == Check::FAILED);
  assert(login("moon 42!") == Check::OK);              // a good login clears the count
  for (int i = 0; i < 5; i++) { assert(!passwords::locked()); login("wrong"); }
  assert(passwords::locked());
  now += passwords::LOCK_MS; assert(!passwords::locked());
  // A busy link waits; no answer times out, and a late answer is ignored.
  canSend = false; answer = nullptr;
  passwords::begin(ID, "moon 42!"); passwords::poll(); assert(!answer);
  canSend = true; passwords::poll(); assert(answer);
  now += passwords::TIMEOUT_MS; assert(passwords::poll() == Check::FAILED);
  answer(true, SAVED); assert(passwords::poll() == Check::FAILED);
  // The late answer of a cancelled login must not decide the next one.
  passwords::begin(ID, "moon 42!"); passwords::poll(); passwords::cancel();
  passwords::begin(ID, "moon 42?"); answer(true, SAVED); assert(passwords::result == Check::WAITING);
  puts("player_password_test: OK");
}
