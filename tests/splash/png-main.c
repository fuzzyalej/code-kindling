/* Test driver for src/kindling-splash/pngwrite.c: writes a deterministic
 * W x H gradient (pixel = (x * 7 + y * 13) & 0xff) as PNG to argv[3]. */
#include <stdio.h>
#include <stdlib.h>

#include "pngwrite.h"

static uint8_t pattern(void *ctx, int x, int y)
{
    (void)ctx;
    return (uint8_t)((x * 7 + y * 13) & 0xff);
}

int main(int argc, char **argv)
{
    if (argc != 4)
        return 2;
    FILE *f = fopen(argv[3], "wb");
    if (!f)
        return 2;
    int rc = png_write_gray8(f, atoi(argv[1]), atoi(argv[2]), pattern, NULL);
    if (fclose(f) != 0)
        rc = -1;
    return rc ? 1 : 0;
}
