/*
 * pngwrite — minimal 8-bit grayscale PNG encoder (stored deflate blocks).
 * See pngwrite.h.
 */
#include "pngwrite.h"

#include <stdlib.h>
#include <string.h>

static uint32_t crc_table[256];

static void crc_init(void)
{
    for (uint32_t n = 0; n < 256; n++) {
        uint32_t c = n;
        for (int k = 0; k < 8; k++)
            c = (c & 1) ? 0xedb88320u ^ (c >> 1) : c >> 1;
        crc_table[n] = c;
    }
}

static uint32_t crc_update(uint32_t crc, const uint8_t *buf, size_t len)
{
    for (size_t i = 0; i < len; i++)
        crc = crc_table[(crc ^ buf[i]) & 0xff] ^ (crc >> 8);
    return crc;
}

static void be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

/* One chunk: length, type, data, CRC over type + data. */
static int chunk(FILE *f, const char type[4], const uint8_t *data, size_t len)
{
    uint8_t hdr[8];
    be32(hdr, (uint32_t)len);
    memcpy(hdr + 4, type, 4);
    uint32_t crc = crc_update(0xffffffffu, hdr + 4, 4);
    crc = crc_update(crc, data, len);
    uint8_t tail[4];
    be32(tail, crc ^ 0xffffffffu);
    if (fwrite(hdr, 1, 8, f) != 8)
        return -1;
    if (len && fwrite(data, 1, len, f) != len)
        return -1;
    return fwrite(tail, 1, 4, f) == 4 ? 0 : -1;
}

int png_write_gray8(FILE *f, int width, int height, png_gray_fn get, void *ctx)
{
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
    if (width <= 0 || height <= 0)
        return -1;
    crc_init();

    /* Raw scanlines, each with filter byte 0 (None). */
    const size_t row = (size_t)width + 1;
    const size_t raw_len = row * (size_t)height;
    uint8_t *raw = malloc(raw_len);
    if (!raw)
        return -1;
    for (int y = 0; y < height; y++) {
        uint8_t *r = raw + (size_t)y * row;
        r[0] = 0;
        for (int x = 0; x < width; x++)
            r[1 + x] = get(ctx, x, y);
    }

    /* zlib stream: header, stored blocks of <= 65535 bytes, Adler-32. */
    const size_t nblocks = (raw_len + 65534) / 65535;
    const size_t z_len = 2 + nblocks * 5 + raw_len + 4;
    uint8_t *z = malloc(z_len);
    if (!z) {
        free(raw);
        return -1;
    }
    size_t o = 0;
    z[o++] = 0x78;  /* CMF: deflate, 32K window */
    z[o++] = 0x01;  /* FLG: no dict, fastest; (0x78 * 256 + 0x01) % 31 == 0 */
    uint32_t a = 1, b = 0;
    for (size_t done = 0; done < raw_len;) {
        size_t n = raw_len - done;
        if (n > 65535)
            n = 65535;
        z[o++] = (done + n == raw_len) ? 1 : 0;  /* BFINAL, BTYPE=00 */
        z[o++] = (uint8_t)(n & 0xff);
        z[o++] = (uint8_t)(n >> 8);
        z[o++] = (uint8_t)(~n & 0xff);
        z[o++] = (uint8_t)((~n >> 8) & 0xff);
        memcpy(z + o, raw + done, n);
        for (size_t i = 0; i < n; i++) {
            a = (a + raw[done + i]) % 65521;
            b = (b + a) % 65521;
        }
        o += n;
        done += n;
    }
    be32(z + o, (b << 16) | a);
    o += 4;

    uint8_t ihdr[13];
    be32(ihdr, (uint32_t)width);
    be32(ihdr + 4, (uint32_t)height);
    ihdr[8] = 8;   /* bit depth */
    ihdr[9] = 0;   /* color type: grayscale */
    ihdr[10] = 0;  /* compression: deflate */
    ihdr[11] = 0;  /* filter method 0 */
    ihdr[12] = 0;  /* no interlace */

    int rc = 0;
    if (fwrite(sig, 1, 8, f) != 8 || chunk(f, "IHDR", ihdr, sizeof ihdr) ||
        chunk(f, "IDAT", z, o) || chunk(f, "IEND", NULL, 0))
        rc = -1;
    free(z);
    free(raw);
    return rc;
}
