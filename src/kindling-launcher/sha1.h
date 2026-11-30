/*
 * sha1.h — SHA-1 (FIPS 180-4), HMAC-SHA1 (RFC 2104) and PBKDF2-HMAC-SHA1
 * (RFC 8018), self-contained. Used to turn a WPA passphrase into the
 * 256-bit PSK exactly like wpa_passphrase(8):
 *   PSK = PBKDF2(HMAC-SHA1, passphrase, ssid, 4096 iterations, 32 bytes).
 */
#ifndef KL_SHA1_H
#define KL_SHA1_H

#include <stddef.h>
#include <stdint.h>

#define KL_SHA1_LEN 20

typedef struct {
    uint32_t h[5];
    uint64_t len; /* bytes */
    uint8_t buf[64];
    size_t used;
} kl_sha1_t;

void kl_sha1_init(kl_sha1_t *c);
void kl_sha1_update(kl_sha1_t *c, const void *data, size_t n);
void kl_sha1_final(kl_sha1_t *c, uint8_t out[KL_SHA1_LEN]);
void kl_sha1(const void *data, size_t n, uint8_t out[KL_SHA1_LEN]);

void kl_hmac_sha1(const uint8_t *key, size_t key_len, const uint8_t *msg, size_t msg_len,
                  uint8_t out[KL_SHA1_LEN]);

/* Derive out_len bytes. iterations >= 1. */
void kl_pbkdf2_sha1(const uint8_t *pass, size_t pass_len, const uint8_t *salt, size_t salt_len,
                    unsigned iterations, uint8_t *out, size_t out_len);

#endif
