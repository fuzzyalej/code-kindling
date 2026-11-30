/* sha1.c — see sha1.h. */
#include "sha1.h"

#include <string.h>

static uint32_t rol(uint32_t x, int n)
{
    return (x << n) | (x >> (32 - n));
}

static void block(kl_sha1_t *c, const uint8_t *p)
{
    uint32_t w[80];
    for (int i = 0; i < 16; i++)
        w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 |
               (uint32_t)p[4 * i + 2] << 8 | (uint32_t)p[4 * i + 3];
    for (int i = 16; i < 80; i++)
        w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    uint32_t a = c->h[0], b = c->h[1], cc = c->h[2], d = c->h[3], e = c->h[4];
    for (int i = 0; i < 80; i++) {
        uint32_t f, k;
        if (i < 20) {
            f = (b & cc) | (~b & d);
            k = 0x5A827999;
        } else if (i < 40) {
            f = b ^ cc ^ d;
            k = 0x6ED9EBA1;
        } else if (i < 60) {
            f = (b & cc) | (b & d) | (cc & d);
            k = 0x8F1BBCDC;
        } else {
            f = b ^ cc ^ d;
            k = 0xCA62C1D6;
        }
        uint32_t t = rol(a, 5) + f + e + k + w[i];
        e = d;
        d = cc;
        cc = rol(b, 30);
        b = a;
        a = t;
    }
    c->h[0] += a;
    c->h[1] += b;
    c->h[2] += cc;
    c->h[3] += d;
    c->h[4] += e;
}

void kl_sha1_init(kl_sha1_t *c)
{
    c->h[0] = 0x67452301;
    c->h[1] = 0xEFCDAB89;
    c->h[2] = 0x98BADCFE;
    c->h[3] = 0x10325476;
    c->h[4] = 0xC3D2E1F0;
    c->len = 0;
    c->used = 0;
}

void kl_sha1_update(kl_sha1_t *c, const void *data, size_t n)
{
    const uint8_t *p = data;
    c->len += n;
    while (n) {
        size_t take = 64 - c->used;
        if (take > n)
            take = n;
        memcpy(c->buf + c->used, p, take);
        c->used += take;
        p += take;
        n -= take;
        if (c->used == 64) {
            block(c, c->buf);
            c->used = 0;
        }
    }
}

void kl_sha1_final(kl_sha1_t *c, uint8_t out[KL_SHA1_LEN])
{
    uint64_t bits = c->len * 8;
    uint8_t pad = 0x80;
    kl_sha1_update(c, &pad, 1);
    uint8_t zero = 0;
    while (c->used != 56)
        kl_sha1_update(c, &zero, 1);
    uint8_t lenb[8];
    for (int i = 0; i < 8; i++)
        lenb[i] = (uint8_t)(bits >> (56 - 8 * i));
    kl_sha1_update(c, lenb, 8);
    for (int i = 0; i < 5; i++) {
        out[4 * i] = (uint8_t)(c->h[i] >> 24);
        out[4 * i + 1] = (uint8_t)(c->h[i] >> 16);
        out[4 * i + 2] = (uint8_t)(c->h[i] >> 8);
        out[4 * i + 3] = (uint8_t)c->h[i];
    }
    memset(c, 0, sizeof *c);
}

void kl_sha1(const void *data, size_t n, uint8_t out[KL_SHA1_LEN])
{
    kl_sha1_t c;
    kl_sha1_init(&c);
    kl_sha1_update(&c, data, n);
    kl_sha1_final(&c, out);
}

void kl_hmac_sha1(const uint8_t *key, size_t key_len, const uint8_t *msg, size_t msg_len,
                  uint8_t out[KL_SHA1_LEN])
{
    uint8_t k[64] = {0}, pad[64], inner[KL_SHA1_LEN];
    if (key_len > 64)
        kl_sha1(key, key_len, k);
    else if (key_len)
        memcpy(k, key, key_len);
    kl_sha1_t c;
    for (int i = 0; i < 64; i++)
        pad[i] = k[i] ^ 0x36;
    kl_sha1_init(&c);
    kl_sha1_update(&c, pad, 64);
    kl_sha1_update(&c, msg, msg_len);
    kl_sha1_final(&c, inner);
    for (int i = 0; i < 64; i++)
        pad[i] = k[i] ^ 0x5c;
    kl_sha1_init(&c);
    kl_sha1_update(&c, pad, 64);
    kl_sha1_update(&c, inner, KL_SHA1_LEN);
    kl_sha1_final(&c, out);
    memset(k, 0, sizeof k);
    memset(pad, 0, sizeof pad);
}

void kl_pbkdf2_sha1(const uint8_t *pass, size_t pass_len, const uint8_t *salt, size_t salt_len,
                    unsigned iterations, uint8_t *out, size_t out_len)
{
    uint8_t msg[256 + 4];
    if (salt_len > 256)
        salt_len = 256; /* SSIDs are <= 32 bytes */
    if (iterations < 1)
        iterations = 1;
    for (uint32_t blk = 1; out_len; blk++) {
        memcpy(msg, salt, salt_len);
        msg[salt_len] = (uint8_t)(blk >> 24);
        msg[salt_len + 1] = (uint8_t)(blk >> 16);
        msg[salt_len + 2] = (uint8_t)(blk >> 8);
        msg[salt_len + 3] = (uint8_t)blk;
        uint8_t u[KL_SHA1_LEN], t[KL_SHA1_LEN];
        kl_hmac_sha1(pass, pass_len, msg, salt_len + 4, u);
        memcpy(t, u, sizeof t);
        for (unsigned i = 1; i < iterations; i++) {
            kl_hmac_sha1(pass, pass_len, u, sizeof u, u);
            for (int j = 0; j < KL_SHA1_LEN; j++)
                t[j] ^= u[j];
        }
        size_t take = out_len < KL_SHA1_LEN ? out_len : KL_SHA1_LEN;
        memcpy(out, t, take);
        out += take;
        out_len -= take;
    }
}
