/*
 * pngwrite — minimal PNG encoder for 8-bit grayscale images.
 *
 * No zlib: the image data goes into "stored" (uncompressed) deflate blocks,
 * which every PNG reader accepts (the stock Kindle `eips -g` uses libpng).
 * A 758x1024 splash comes out at ~760 KiB. Used by kindling-splash -o X.png
 * to leave a splash for the stock eips to draw at the next early boot.
 */
#ifndef KINDLING_PNGWRITE_H
#define KINDLING_PNGWRITE_H

#include <stdint.h>
#include <stdio.h>

/* Returns the gray value (0 = black, 255 = white) of pixel (x, y). */
typedef uint8_t (*png_gray_fn)(void *ctx, int x, int y);

/* Write a width x height 8-bit grayscale, non-interlaced PNG to f.
 * Returns 0 on success, -1 on a write or allocation error. */
int png_write_gray8(FILE *f, int width, int height, png_gray_fn get, void *ctx);

#endif
