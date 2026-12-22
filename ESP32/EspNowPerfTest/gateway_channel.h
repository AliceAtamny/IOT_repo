#pragma once
#include <mbedtls/gcm.h>
#include <sys/time.h>

// Only the loop task writes sent. Only the AsyncTCP task writes received.
namespace gateway_channel {
static uint8_t key[16];
static uint64_t sent = 0, received = 0;

inline uint64_t microsUtc() {
  timeval now{};
  gettimeofday(&now, nullptr);
  return uint64_t(now.tv_sec) * 1000000ULL + now.tv_usec;
}

inline bool seal(uint8_t *frame, const char *data, size_t n) {
  uint64_t now = microsUtc();
  sent = now > sent ? now : sent + 1;
  memset(frame, 0, 4);
  for (unsigned i=0; i<8; i++) frame[11-i] = uint8_t(sent >> (8*i));
  mbedtls_gcm_context ctx;
  mbedtls_gcm_init(&ctx);
  bool ok = !mbedtls_gcm_setkey(&ctx, MBEDTLS_CIPHER_ID_AES, key, 128) &&
    !mbedtls_gcm_crypt_and_tag(&ctx, MBEDTLS_GCM_ENCRYPT, n, frame, 12, nullptr, 0,
                              (const uint8_t *)data, frame+12, 16, frame+12+n);
  mbedtls_gcm_free(&ctx);
  return ok;
}

inline bool openFrame(const uint8_t *frame, size_t len, uint8_t *plain) {
  if (len <= 28 || len >= 668 || frame[0]!=1 || frame[1] || frame[2] || frame[3]) return false;
  uint64_t seq=0, now=microsUtc();
  for (unsigned i=4; i<12; i++) seq=(seq<<8) | frame[i];
  if (seq<=received || seq>now+15000000ULL || now>seq+15000000ULL) return false;
  mbedtls_gcm_context ctx;
  mbedtls_gcm_init(&ctx);
  bool ok = !mbedtls_gcm_setkey(&ctx, MBEDTLS_CIPHER_ID_AES, key, 128) &&
    !mbedtls_gcm_auth_decrypt(&ctx, len-28, frame, 12, nullptr, 0, frame+len-16, 16, frame+12, plain);
  mbedtls_gcm_free(&ctx);
  if (ok) received=seq;
  return ok;
}
}
