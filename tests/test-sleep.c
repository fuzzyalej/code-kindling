/* Host tests for the shared sleep screen (kindle-sleep.c): the graffiti
 * screens fit the 758x1024 panel, are pure black/white and distinct, and
 * the slogan rotation persists (and survives an unwritable state file);
 * a full-screen PGM is drawn 1:1 or not at all; the owner band.
 * SLEEP_PREVIEW_DIR=dir writes dir/sleep-NN.pgm for every slogan. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "kindle-eink.h"
#include "kindle-cellfont.h"
#include "kindle-sleep-art.h"
#include "test-harness.h"

#define W 758
#define H 1024
#define MARGIN 12 /* px of white around the ink, every side */

static void test_art_grid_fits(void)
{
    CHECK(SLEEP_ART_COLS * FONT_W <= W);
    CHECK(SLEEP_ART_ROWS * FONT_H <= H);
    CHECK_EQ_INT(kindle_sleep_count(), SLEEP_ART_COUNT);
    CHECK(SLEEP_ART_COUNT >= 10);
    for (int i = 0; i < SLEEP_ART_COUNT; i++) {
        CHECK(kindle_sleep_slogan(i) != NULL && *kindle_sleep_slogan(i));
        for (int r = 0; r < SLEEP_ART_ROWS; r++) {
            const char *s = sleep_art[i][r];
            CHECK(s != NULL);
            if (!s)
                continue;
            CHECK(strlen(s) <= SLEEP_ART_COLS);
            for (const char *p = s; *p; p++)
                CHECK(*p >= FONT_FIRST && *p <= FONT_LAST);
        }
    }
    CHECK(kindle_sleep_slogan(-1) == NULL);
    CHECK(kindle_sleep_slogan(SLEEP_ART_COUNT) == NULL);
}

static void write_pgm(const char *dir, int i, const uint8_t *buf)
{
    char p[1024];
    snprintf(p, sizeof p, "%s/sleep-%02d.pgm", dir, i);
    FILE *f = fopen(p, "wb");
    if (!f)
        return;
    fprintf(f, "P5\n%d %d\n255\n", W, H);
    fwrite(buf, 1, (size_t)W * H, f);
    fclose(f);
}

/* Every slogan: drawn on screen with a white margin, only black and white
 * pixels, a fair amount of ink (big lettering), all screens different. */
static void test_every_screen_fits(void)
{
    uint8_t *buf = malloc((size_t)W * H);
    uint8_t *prev = malloc((size_t)W * H * SLEEP_ART_COUNT);
    kindle_fb_t *fb = kindle_fb_open_mem(W, H, W, buf);
    CHECK(fb && buf && prev);
    if (!fb || !buf || !prev)
        goto out;
    const char *dir = getenv("SLEEP_PREVIEW_DIR");
    for (int i = 0; i < SLEEP_ART_COUNT; i++) {
        memset(buf, 0x55, (size_t)W * H); /* the draw must clear */
        kindle_sleep_draw(fb, i);
        int x0 = W, x1 = -1, y0 = H, y1 = -1, ink = 0, other = 0;
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) {
                uint8_t g = kindle_fb_get_pixel(fb, x, y);
                if (g == KINDLE_BLACK) {
                    ink++;
                    x0 = x < x0 ? x : x0;
                    x1 = x > x1 ? x : x1;
                    y0 = y < y0 ? y : y0;
                    y1 = y > y1 ? y : y1;
                } else if (g != KINDLE_WHITE) {
                    other++;
                }
            }
        if (getenv("SLEEP_VERBOSE"))
            printf("  %d %-32s ink %6d px, bbox %d..%d x %d..%d\n", i, kindle_sleep_slogan(i),
                   ink, x0, x1, y0, y1);
        if (x0 < MARGIN || x1 >= W - MARGIN || y0 < MARGIN || y1 >= H - MARGIN || other) {
            printf("  slogan %d (%s): ink %d..%d x %d..%d, %d gray px\n", i,
                   kindle_sleep_slogan(i), x0, x1, y0, y1, other);
        }
        CHECK(x0 >= MARGIN && x1 < W - MARGIN);
        CHECK(y0 >= MARGIN && y1 < H - MARGIN);
        CHECK_EQ_INT(other, 0);
        CHECK(ink > 8000);
        /* roughly centred horizontally (within two cells) */
        CHECK(abs((x0 + x1) / 2 - W / 2) <= 2 * FONT_W);
        for (int j = 0; j < i; j++)
            CHECK(memcmp(prev + (size_t)j * W * H, buf, (size_t)W * H) != 0);
        memcpy(prev + (size_t)i * W * H, buf, (size_t)W * H);
        if (dir && *dir)
            write_pgm(dir, i, buf);
    }
    /* out-of-range indices wrap */
    kindle_sleep_draw(fb, SLEEP_ART_COUNT + 1);
    CHECK(memcmp(prev + (size_t)W * H, buf, (size_t)W * H) == 0);
    kindle_sleep_draw(fb, -1);
    CHECK(memcmp(prev + (size_t)(SLEEP_ART_COUNT - 1) * W * H, buf, (size_t)W * H) == 0);
out:
    if (fb)
        kindle_fb_close(fb);
    free(buf);
    free(prev);
}

static char g_tmp[256];

static int read_state(const char *path)
{
    FILE *f = fopen(path, "r");
    int v = -1;
    if (f) {
        if (fscanf(f, "%d", &v) != 1)
            v = -2;
        fclose(f);
    }
    return v;
}

static void put(const char *path, const char *text)
{
    FILE *f = fopen(path, "w");
    if (f) {
        fputs(text, f);
        fclose(f);
    }
}

static void test_rotation_persists(void)
{
    char path[512];
    snprintf(path, sizeof path, "%s/state", g_tmp);
    unlink(path);
    /* missing file: the first slogan, then every one in turn, then wrap */
    for (int k = 0; k < SLEEP_ART_COUNT + 2; k++) {
        int i = kindle_sleep_next(path);
        CHECK_EQ_INT(i, k % SLEEP_ART_COUNT);
        CHECK_EQ_INT(read_state(path), i);
    }
    /* the file wins over this process's memory: the other app's suspend
     * (launcher vs reader) is seen */
    put(path, "6\n");
    CHECK_EQ_INT(kindle_sleep_next(path), 7);
    put(path, "8");
    CHECK_EQ_INT(kindle_sleep_next(path), 9);
    /* out of range / garbage */
    put(path, "999\n");
    CHECK_EQ_INT(kindle_sleep_next(path), (999 + 1) % SLEEP_ART_COUNT);
    put(path, "zzz\n");
    int g = kindle_sleep_next(path); /* unreadable: continues from memory */
    CHECK(g >= 0 && g < SLEEP_ART_COUNT);
    CHECK_EQ_INT(read_state(path), g);
    put(path, "");
    CHECK_EQ_INT(kindle_sleep_next(path), (g + 1) % SLEEP_ART_COUNT);
    /* no temp file left behind */
    char tmp[600];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    CHECK(access(tmp, F_OK) != 0);
    unlink(path);
}

static void test_rotation_unwritable(void)
{
    char path[512];
    snprintf(path, sizeof path, "%s/no-such-dir/state", g_tmp);
    int a = kindle_sleep_next(path);
    int b = kindle_sleep_next(path);
    int c = kindle_sleep_next(path);
    CHECK(a >= 0 && a < SLEEP_ART_COUNT);
    CHECK_EQ_INT(b, (a + 1) % SLEEP_ART_COUNT);
    CHECK_EQ_INT(c, (b + 1) % SLEEP_ART_COUNT);
    struct stat st;
    snprintf(path, sizeof path, "%s/no-such-dir", g_tmp);
    CHECK(stat(path, &st) != 0); /* never created */
}

static void test_state_path(void)
{
    char buf[512], want[512];
    unsetenv("KINDLING_SLEEP_STATE");
    unsetenv("KINDLING_STORAGE");
    CHECK_EQ_INT(kindle_sleep_state_path(buf, sizeof buf), 0);
    CHECK(strcmp(buf, "/mnt/storage/kindling/sleep-slogan") == 0);
    setenv("KINDLING_STORAGE", g_tmp, 1);
    CHECK_EQ_INT(kindle_sleep_state_path(buf, sizeof buf), 0);
    snprintf(want, sizeof want, "%s/kindling/sleep-slogan", g_tmp);
    CHECK(strcmp(buf, want) == 0);
    CHECK_EQ_INT(kindle_sleep_state_path(buf, 8), -1);
    setenv("KINDLING_SLEEP_STATE", "/x/y", 1);
    CHECK_EQ_INT(kindle_sleep_state_path(buf, sizeof buf), 0);
    CHECK(strcmp(buf, "/x/y") == 0);
    unsetenv("KINDLING_SLEEP_STATE");

    /* NULL = the default path under $KINDLING_STORAGE/kindling */
    snprintf(buf, sizeof buf, "%s/kindling", g_tmp);
    mkdir(buf, 0755);
    put(want, "2\n");
    CHECK_EQ_INT(kindle_sleep_next(NULL), 3);
    CHECK_EQ_INT(kindle_sleep_next(NULL), 4);
    CHECK_EQ_INT(read_state(want), 4);
    unlink(want);
    rmdir(buf);
    unsetenv("KINDLING_STORAGE");
}

/* ---- full-screen PGM and the owner band ---------------------------------- */

static void write_test_pgm(const char *path, int w, int h)
{
    FILE *f = fopen(path, "wb");
    if (!f)
        return;
    fprintf(f, "P5\n%d %d\n255\n", w, h);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            fputc((x + y) & 0xff, f);
    fclose(f);
}

static void test_sleep_pgm_ok(void)
{
    uint8_t *buf = malloc((size_t)W * H);
    kindle_fb_t *fb = kindle_fb_open_mem(W, H, W, buf);
    CHECK(fb && buf);
    if (!fb || !buf)
        goto out;
    memset(buf, 0x80, (size_t)W * H);
    char path[512];
    snprintf(path, sizeof path, "%s/ok.pgm", g_tmp);
    write_test_pgm(path, W, H);
    CHECK_EQ_INT(kindle_sleep_draw_pgm(fb, path), 0);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 10, 20), 30);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, W - 1, H - 1), (W - 1 + H - 1) & 0xff);
    unlink(path);
out:
    if (fb)
        kindle_fb_close(fb);
    free(buf);
}

static void test_sleep_pgm_wrong_size(void)
{
    uint8_t *buf = malloc((size_t)W * H);
    kindle_fb_t *fb = kindle_fb_open_mem(W, H, W, buf);
    CHECK(fb && buf);
    if (!fb || !buf)
        goto out;
    memset(buf, 0x80, (size_t)W * H);
    char path[512];
    snprintf(path, sizeof path, "%s/small.pgm", g_tmp);
    write_test_pgm(path, 150, 200);
    CHECK_EQ_INT(kindle_sleep_draw_pgm(fb, path), -1);
    int changed = 0;
    for (size_t i = 0; i < (size_t)W * H; i++)
        changed += buf[i] != 0x80;
    CHECK_EQ_INT(changed, 0);
    unlink(path);
    /* truncated pixel data: nothing drawn either */
    snprintf(path, sizeof path, "%s/short.pgm", g_tmp);
    FILE *f = fopen(path, "wb");
    if (f) {
        fprintf(f, "P5\n%d %d\n255\n", W, H);
        for (int i = 0; i < 1000; i++)
            fputc(0, f);
        fclose(f);
    }
    CHECK_EQ_INT(kindle_sleep_draw_pgm(fb, path), -1);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 0, 0), 0x80);
    unlink(path);
    /* not a PGM, missing */
    snprintf(path, sizeof path, "%s/junk.pgm", g_tmp);
    put(path, "hello\n");
    CHECK_EQ_INT(kindle_sleep_draw_pgm(fb, path), -1);
    unlink(path);
    CHECK_EQ_INT(kindle_sleep_draw_pgm(fb, path), -1);
    CHECK_EQ_INT(kindle_sleep_draw_pgm(fb, NULL), -1);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 0, 0), 0x80);
out:
    if (fb)
        kindle_fb_close(fb);
    free(buf);
}

static void test_owner_band(void)
{
    uint8_t *buf = malloc((size_t)W * H);
    kindle_fb_t *fb = kindle_fb_open_mem(W, H, W, buf);
    kindle_font_t *font = kindle_font_load(TEST_FONT, 22);
    CHECK(fb && buf && font);
    if (!fb || !buf || !font)
        goto out;
    memset(buf, KINDLE_BLACK, (size_t)W * H);
    kindle_sleep_owner_band(fb, font, "If found, please contact: Alej");
    const int top = H - KINDLE_SLEEP_BAND_H;
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 5, top + 10), KINDLE_WHITE);
    for (int x = 0; x < W; x++)
        if (kindle_fb_get_pixel(fb, x, top) != KINDLE_BLACK) {
            CHECK(!"rule row is black");
            break;
        }
    int dark = 0;
    for (int y = top + 2; y < H; y++)
        for (int x = 0; x < W; x++)
            dark += kindle_fb_get_pixel(fb, x, y) < 0x80;
    CHECK(dark > 50);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 5, top - 1), KINDLE_BLACK);
    /* NULL / empty text: nothing drawn */
    memset(buf, 0x80, (size_t)W * H);
    kindle_sleep_owner_band(fb, font, "");
    kindle_sleep_owner_band(fb, font, NULL);
    kindle_sleep_owner_band(fb, NULL, "x");
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 5, top + 10), 0x80);
out:
    if (font)
        kindle_font_free(font);
    if (fb)
        kindle_fb_close(fb);
    free(buf);
}

int main(void)
{
    printf("test-sleep\n");
    snprintf(g_tmp, sizeof g_tmp, "/tmp/test-sleep-XXXXXX");
    if (!mkdtemp(g_tmp)) {
        perror("mkdtemp");
        return 1;
    }
    RUN(test_art_grid_fits);
    RUN(test_every_screen_fits);
    RUN(test_rotation_persists);
    RUN(test_rotation_unwritable);
    RUN(test_state_path);
    RUN(test_sleep_pgm_ok);
    RUN(test_sleep_pgm_wrong_size);
    RUN(test_owner_band);
    rmdir(g_tmp);
    return TEST_SUMMARY("test-sleep");
}
