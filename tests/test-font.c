/*
 * Host-side tests for FreeType text rendering (plan Task 7), drawing into
 * the KINDLE_FB_MOCK framebuffer with tests/fonts/DejaVuSans.ttf.
 */
#include <stdint.h>
#include <string.h>

#include "kindle-eink.h"
#include "test-harness.h"

#ifndef TEST_FONT
#define TEST_FONT "fonts/DejaVuSans.ttf"
#endif

typedef struct {
    int n;              /* pixels != bg */
    int x0, y0, x1, y1; /* inclusive ink bbox */
    int minv, maxv;     /* value range of changed pixels */
} ink_t;

static ink_t ink(const kindle_fb_t *fb, uint8_t bg)
{
    ink_t k = {0, 1 << 30, 1 << 30, -1, -1, 255, 0};
    for (int y = 0; y < fb->height; y++)
        for (int x = 0; x < fb->width; x++) {
            uint8_t v = kindle_fb_get_pixel(fb, x, y);
            if (v == bg)
                continue;
            k.n++;
            if (x < k.x0) k.x0 = x;
            if (y < k.y0) k.y0 = y;
            if (x > k.x1) k.x1 = x;
            if (y > k.y1) k.y1 = y;
            if (v < k.minv) k.minv = v;
            if (v > k.maxv) k.maxv = v;
        }
    return k;
}

static kindle_fb_t *fb;
static kindle_font_t *font;

static void test_load(void)
{
    CHECK(kindle_font_load("/nonexistent/font.ttf", 20) == NULL);
    CHECK(kindle_font_load(TEST_FONT, 0) == NULL);
    CHECK(kindle_font_load(NULL, 20) == NULL);
    kindle_font_free(NULL);
    CHECK(font != NULL);
}

static void test_measure(void)
{
    kindle_text_metrics_t m = kindle_font_measure(font, "");
    CHECK_EQ_INT(m.width_px, 0);
    CHECK(m.ascent > 0);
    CHECK(m.descent > 0);
    CHECK_EQ_INT(m.height_px, m.ascent + m.descent);
    /* 32px DejaVu: ascent ~30, descent ~8 */
    CHECK(m.ascent >= 24 && m.ascent <= 36);
    CHECK(m.descent >= 4 && m.descent <= 12);

    kindle_text_metrics_t h = kindle_font_measure(font, "Hello");
    CHECK(h.width_px > 0);
    CHECK_EQ_INT(h.height_px, m.height_px);
    kindle_text_metrics_t hh = kindle_font_measure(font, "HelloHello");
    CHECK(hh.width_px >= 2 * h.width_px - 4 && hh.width_px <= 2 * h.width_px + 4);
    CHECK(kindle_font_measure(font, "W").width_px > kindle_font_measure(font, "i").width_px);
    CHECK(kindle_font_measure(font, "\xc3\xa9").width_px > 0); /* é */

    kindle_text_metrics_t z = kindle_font_measure(NULL, "x");
    CHECK_EQ_INT(z.width_px, 0);
    z = kindle_font_measure(font, NULL);
    CHECK_EQ_INT(z.width_px, 0);
}

static void test_render_A_within_bbox(void)
{
    kindle_fb_clear(fb, KINDLE_WHITE);
    kindle_text_metrics_t m = kindle_font_measure(font, "A");
    kindle_fb_text(fb, 100, 200, "A", font, KINDLE_BLACK);
    ink_t k = ink(fb, KINDLE_WHITE);
    CHECK(k.n > 50);
    CHECK_EQ_INT(k.minv, KINDLE_BLACK); /* solid interior */
    CHECK(k.x0 >= 100);
    CHECK(k.x1 < 100 + m.width_px);
    CHECK(k.y0 >= 200);
    CHECK(k.y1 < 200 + m.height_px);
}

static void test_y_is_top_of_line_box(void)
{
    kindle_fb_clear(fb, KINDLE_WHITE);
    kindle_text_metrics_t m = kindle_font_measure(font, "H");
    kindle_fb_text(fb, 50, 300, "H", font, KINDLE_BLACK);
    ink_t k = ink(fb, KINDLE_WHITE);
    /* "H" sits on the baseline at y + ascent and has no descender. */
    int baseline = 300 + m.ascent;
    CHECK(k.y1 >= baseline - 2 && k.y1 <= baseline);
    CHECK(k.y0 > 300);
    /* cap height of DejaVu ~0.73em */
    CHECK(baseline - k.y0 >= 20 && baseline - k.y0 <= 26);

    /* descender of "g" goes below the baseline but stays in the box */
    kindle_fb_clear(fb, KINDLE_WHITE);
    kindle_fb_text(fb, 50, 300, "g", font, KINDLE_BLACK);
    k = ink(fb, KINDLE_WHITE);
    CHECK(k.y1 > baseline);
    CHECK(k.y1 < 300 + m.height_px);
}

static void test_blending(void)
{
    /* gray text on white: never darker than the text gray */
    kindle_fb_clear(fb, KINDLE_WHITE);
    kindle_fb_text(fb, 10, 10, "Mm", font, 0x80);
    ink_t k = ink(fb, KINDLE_WHITE);
    CHECK(k.n > 0);
    CHECK_EQ_INT(k.minv, 0x80);
    CHECK(k.maxv < 0xFF);

    /* white text on a dark background: values stay in [bg, 255] */
    kindle_fb_clear(fb, 0x40);
    kindle_fb_text(fb, 10, 10, "Mm", font, KINDLE_WHITE);
    k = ink(fb, 0x40);
    CHECK(k.n > 0);
    CHECK(k.minv > 0x40);
    CHECK_EQ_INT(k.maxv, 0xFF);

    /* same color as the background: nothing changes */
    kindle_fb_clear(fb, KINDLE_BLACK);
    kindle_fb_text(fb, 10, 10, "Mm", font, KINDLE_BLACK);
    CHECK_EQ_INT(ink(fb, KINDLE_BLACK).n, 0);

    /* antialiased edges blend with what's already there */
    kindle_fb_clear(fb, KINDLE_WHITE);
    kindle_fb_rect(fb, (kindle_rect_t){0, 0, 758, 30}, 0x60);
    kindle_fb_text(fb, 10, 0, "O", font, KINDLE_BLACK);
    int mid = 0;
    for (int y = 0; y < 30; y++)
        for (int x = 0; x < 60; x++) {
            uint8_t v = kindle_fb_get_pixel(fb, x, y);
            if (v > 0 && v < 0x60)
                mid++;
            CHECK(v <= 0x60);
        }
    CHECK(mid > 0);
}

static void test_inverted_fb(void)
{
    kindle_fb_t *mfb = kindle_fb_open_mem(200, 60, 0, NULL);
    mfb->invert = 1; /* as on eink_fb / GRAYSCALE_8BIT_INVERTED */
    kindle_fb_clear(mfb, KINDLE_WHITE);
    CHECK_EQ_INT(mfb->pixels[0], 0x00); /* stored inverted */
    CHECK_EQ_INT(kindle_fb_get_pixel(mfb, 0, 0), KINDLE_WHITE);
    kindle_fb_text(mfb, 5, 5, "Ink", font, KINDLE_BLACK);
    ink_t k = ink(mfb, KINDLE_WHITE);
    CHECK(k.n > 0);
    CHECK_EQ_INT(k.minv, KINDLE_BLACK);
    int stored_max = 0;
    for (int i = 0; i < 200 * 60; i++)
        if (mfb->pixels[i] > stored_max)
            stored_max = mfb->pixels[i];
    CHECK_EQ_INT(stored_max, 0xFF); /* logical black stored as 255 */
    kindle_fb_close(mfb);
}

static void test_clipping(void)
{
    /* Partially / fully off-screen text never writes outside the buffer
     * (ASan run catches overflows) and never crashes. */
    kindle_fb_clear(fb, KINDLE_WHITE);
    kindle_fb_text(fb, 740, 1010, "Overflow", font, KINDLE_BLACK);
    kindle_fb_text(fb, -20, -15, "Overflow", font, KINDLE_BLACK);
    kindle_fb_text(fb, 800, 1100, "Overflow", font, KINDLE_BLACK);
    kindle_fb_text(fb, -100000, 500, "x", font, KINDLE_BLACK);
    kindle_fb_text(fb, 2147483000, 2147483000, "x", font, KINDLE_BLACK);
    kindle_fb_text(fb, -2147483000, -2147483000, "x", font, KINDLE_BLACK);
    ink_t k = ink(fb, KINDLE_WHITE);
    CHECK(k.n > 0);
    CHECK_EQ_INT(k.x0, 0); /* the (-20,-15) string reaches the left edge */
    CHECK_EQ_INT(k.x1, 757);  /* the (740,1010) string reaches the right edge */

    /* NULL safety */
    kindle_fb_text(fb, 10, 10, NULL, font, 0);
    kindle_fb_text(fb, 10, 10, "x", NULL, 0);
    kindle_fb_text(NULL, 10, 10, "x", font, 0);
}

static void test_utf8_decode(void)
{
    const char *p;

    p = "A\xc3\xa9\xe2\x82\xac\xf0\x9f\x98\x80";
    CHECK_EQ_INT(kindle_utf8_next(&p), 'A');
    CHECK_EQ_INT(kindle_utf8_next(&p), 0xE9);
    CHECK_EQ_INT(kindle_utf8_next(&p), 0x20AC);
    CHECK_EQ_INT(kindle_utf8_next(&p), 0x1F600);
    CHECK_EQ_INT(kindle_utf8_next(&p), 0);
    CHECK_EQ_INT(kindle_utf8_next(&p), 0); /* stays at end */

    p = "\xff" "a";
    CHECK_EQ_INT(kindle_utf8_next(&p), 0xFFFD);
    CHECK_EQ_INT(kindle_utf8_next(&p), 'a');
    p = "\x80" "b"; /* stray continuation */
    CHECK_EQ_INT(kindle_utf8_next(&p), 0xFFFD);
    CHECK_EQ_INT(kindle_utf8_next(&p), 'b');
    p = "\xe2\x82" "c"; /* truncated */
    CHECK_EQ_INT(kindle_utf8_next(&p), 0xFFFD);
    CHECK_EQ_INT(kindle_utf8_next(&p), 'c');
    p = "\xe2\x82"; /* truncated at end of string: no read past NUL */
    CHECK_EQ_INT(kindle_utf8_next(&p), 0xFFFD);
    CHECK_EQ_INT(kindle_utf8_next(&p), 0);
    p = "\xc0\xaf"; /* overlong '/' */
    CHECK_EQ_INT(kindle_utf8_next(&p), 0xFFFD);
    p = "\xe0\x80\xaf"; /* overlong 3-byte */
    CHECK_EQ_INT(kindle_utf8_next(&p), 0xFFFD);
    p = "\xed\xa0\x80"; /* UTF-16 surrogate */
    CHECK_EQ_INT(kindle_utf8_next(&p), 0xFFFD);
    p = "\xf4\x90\x80\x80"; /* > U+10FFFF */
    CHECK_EQ_INT(kindle_utf8_next(&p), 0xFFFD);
    p = "\xf4\x8f\xbf\xbf";
    CHECK_EQ_INT(kindle_utf8_next(&p), 0x10FFFF);

    /* invalid input renders (replacement glyph) without crashing */
    kindle_fb_clear(fb, KINDLE_WHITE);
    kindle_fb_text(fb, 10, 10, "bad\xff\xfe\xc3", font, KINDLE_BLACK);
    CHECK(ink(fb, KINDLE_WHITE).n > 0);
    CHECK(kindle_font_measure(font, "\xff").width_px > 0);
}

static void test_accented(void)
{
    kindle_fb_clear(fb, KINDLE_WHITE);
    kindle_fb_text(fb, 10, 10, "\xc3\xb1", font, KINDLE_BLACK); /* ñ */
    ink_t k = ink(fb, KINDLE_WHITE);
    CHECK(k.n > 0);
    kindle_fb_clear(fb, KINDLE_WHITE);
    kindle_fb_text(fb, 10, 10, "n", font, KINDLE_BLACK);
    ink_t n = ink(fb, KINDLE_WHITE);
    CHECK(k.n > n.n);   /* tilde adds ink */
    CHECK(k.y0 < n.y0); /* above the n */
}

static void test_text_clip(void)
{
    const char *longtxt = "The quick brown fox jumps over the lazy dog";
    kindle_text_metrics_t full = kindle_font_measure(font, longtxt);
    CHECK(full.width_px > 300);

    /* fits: same as plain text */
    kindle_fb_clear(fb, KINDLE_WHITE);
    int w = kindle_fb_text_clip(fb, 10, 100, "Hello", font, KINDLE_BLACK, 400);
    CHECK_EQ_INT(w, kindle_font_measure(font, "Hello").width_px);

    /* does not fit: truncated with an ellipsis, ink stays in the box */
    kindle_fb_clear(fb, KINDLE_WHITE);
    w = kindle_fb_text_clip(fb, 10, 100, longtxt, font, KINDLE_BLACK, 200);
    CHECK(w > 100 && w <= 200);
    ink_t k = ink(fb, KINDLE_WHITE);
    CHECK(k.n > 0);
    CHECK(k.x0 >= 10);
    CHECK(k.x1 < 10 + 200);
    /* the ellipsis is the last thing drawn: three small dots near the
     * baseline at the right end */
    kindle_text_metrics_t m = kindle_font_measure(font, "x");
    int dots = 0;
    for (int x = 10 + w - 25; x < 10 + w; x++)
        for (int y = 100 + m.ascent - 6; y <= 100 + m.ascent; y++)
            if (kindle_fb_get_pixel(fb, x, y) < 0x80)
                dots++;
    CHECK(dots > 0);

    /* too narrow even for the ellipsis: nothing drawn */
    kindle_fb_clear(fb, KINDLE_WHITE);
    w = kindle_fb_text_clip(fb, 10, 100, longtxt, font, KINDLE_BLACK, 3);
    CHECK_EQ_INT(w, 0);
    CHECK_EQ_INT(ink(fb, KINDLE_WHITE).n, 0);
    CHECK_EQ_INT(kindle_fb_text_clip(fb, 10, 100, longtxt, font, 0, -5), 0);

    /* multibyte text is cut on code point boundaries */
    kindle_fb_clear(fb, KINDLE_WHITE);
    w = kindle_fb_text_clip(fb, 10, 100,
                            "\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9", font,
                            KINDLE_BLACK, 60);
    CHECK(w > 0 && w <= 60);
}

int main(void)
{
    printf("test-font\n");
    fb = kindle_fb_open();
    font = kindle_font_load(TEST_FONT, 32);
    if (!fb || !font) {
        fprintf(stderr, "cannot open mock fb or font %s\n", TEST_FONT);
        return 1;
    }
    RUN(test_load);
    RUN(test_measure);
    RUN(test_render_A_within_bbox);
    RUN(test_y_is_top_of_line_box);
    RUN(test_blending);
    RUN(test_inverted_fb);
    RUN(test_clipping);
    RUN(test_utf8_decode);
    RUN(test_accented);
    RUN(test_text_clip);
    kindle_font_free(font);
    kindle_fb_close(fb);
    return TEST_SUMMARY("test-font");
}
