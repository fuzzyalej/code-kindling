/*
 * Host tests for the on-screen keyboard (kindle-kbd.c), drawing into the
 * KINDLE_FB_MOCK framebuffer with tests/fonts/DejaVuSans.ttf.
 */
#include <stdint.h>
#include <string.h>

#include "kindle-eink.h"
#include "test-harness.h"

#ifndef TEST_FONT
#define TEST_FONT "fonts/DejaVuSans.ttf"
#endif

static kindle_fb_t *fb;
static kindle_font_t *font;

/* Index of the key with this text (CHAR keys) or kind; -1 if none. */
static int by_text(const kindle_kbd_t *k, const char *text)
{
    for (int i = 0; i < k->nkeys; i++)
        if (k->keys[i].kind == KINDLE_KEY_CHAR && !strcmp(k->keys[i].text, text))
            return i;
    return -1;
}

static int by_kind(const kindle_kbd_t *k, kindle_key_kind_t kind)
{
    for (int i = 0; i < k->nkeys; i++)
        if (k->keys[i].kind == kind)
            return i;
    return -1;
}

static void new_kbd(kindle_kbd_t *k, const char *initial, size_t max)
{
    kindle_kbd_init(k, kindle_kbd_area(758, 1024), font, initial, max, "Done");
}

static void test_kbd_area(void)
{
    kindle_rect_t a = kindle_kbd_area(758, 1024);
    CHECK_EQ_INT(a.x, 0);
    CHECK_EQ_INT(a.y, 640);
    CHECK_EQ_INT(a.w, 758);
    CHECK_EQ_INT(a.h, 384);
}

static void test_kbd_geometry(void)
{
    kindle_kbd_t k;
    new_kbd(&k, "", 100);
    CHECK_EQ_INT(k.nkeys, 10 + 9 + 9 + 3);
    for (int i = 0; i < k.nkeys; i++) {
        kindle_rect_t r = k.keys[i].r;
        CHECK(r.h >= 70);
        CHECK(r.w > 0);
        CHECK(r.x >= k.area.x && r.y >= k.area.y);
        CHECK(r.x + r.w <= k.area.x + k.area.w && r.y + r.h <= k.area.y + k.area.h);
        for (int j = i + 1; j < k.nkeys; j++) {
            kindle_rect_t o = kindle_rect_intersect(r, k.keys[j].r);
            CHECK(o.w <= 0 || o.h <= 0);
        }
    }
    kindle_kbd_press(&k, by_kind(&k, KINDLE_KEY_LAYER));
    CHECK_EQ_INT(k.nkeys, 10 + 10 + 9 + 3);
    for (int i = 0; i < k.nkeys; i++) {
        CHECK(k.keys[i].r.h >= 70);
        CHECK(k.keys[i].r.x + k.keys[i].r.w <= k.area.x + k.area.w);
        for (int j = i + 1; j < k.nkeys; j++) {
            kindle_rect_t o = kindle_rect_intersect(k.keys[i].r, k.keys[j].r);
            CHECK(o.w <= 0 || o.h <= 0);
        }
    }
}

static void test_kbd_hit(void)
{
    kindle_kbd_t k;
    new_kbd(&k, "", 100);
    for (int i = 0; i < k.nkeys; i++) {
        kindle_rect_t r = k.keys[i].r;
        CHECK_EQ_INT(kindle_kbd_hit(&k, r.x + r.w / 2, r.y + r.h / 2), i);
    }
    /* the 8 px gap between q and w, and a point above the area */
    kindle_rect_t q = k.keys[0].r;
    CHECK_EQ_INT(kindle_kbd_hit(&k, q.x + q.w + 3, q.y + q.h / 2), -1);
    CHECK_EQ_INT(kindle_kbd_hit(&k, 100, k.area.y - 1), -1);
}

static void test_kbd_typing(void)
{
    kindle_kbd_t k;
    new_kbd(&k, "", 100);
    CHECK_EQ_INT(kindle_kbd_press(&k, by_text(&k, "h")), KINDLE_KBD_TEXT);
    CHECK_EQ_INT(kindle_kbd_press(&k, by_text(&k, "i")), KINDLE_KBD_TEXT);
    CHECK(!strcmp(k.text, "hi"));
    /* shift is one-shot; the labels change, so it asks for a redraw */
    CHECK_EQ_INT(kindle_kbd_press(&k, by_kind(&k, KINDLE_KEY_SHIFT)), KINDLE_KBD_LAYOUT);
    CHECK(k.shift);
    CHECK(by_text(&k, "a") < 0 && by_text(&k, "A") >= 0);
    CHECK_EQ_INT(kindle_kbd_press(&k, by_text(&k, "A")), KINDLE_KBD_TEXT);
    CHECK(!k.shift);
    CHECK(!strcmp(k.text, "hiA"));
    CHECK_EQ_INT(kindle_kbd_press(&k, by_text(&k, "b")), KINDLE_KBD_TEXT);
    CHECK(!strcmp(k.text, "hiAb"));
    CHECK_EQ_INT(kindle_kbd_press(&k, by_kind(&k, KINDLE_KEY_SPACE)), KINDLE_KBD_TEXT);
    CHECK(!strcmp(k.text, "hiAb "));
    int bs = by_kind(&k, KINDLE_KEY_BACKSPACE);
    CHECK_EQ_INT(kindle_kbd_press(&k, bs), KINDLE_KBD_TEXT);
    CHECK_EQ_INT(kindle_kbd_press(&k, bs), KINDLE_KBD_TEXT);
    CHECK(!strcmp(k.text, "hiA"));
    /* backspace on empty text changes nothing */
    new_kbd(&k, "", 10);
    CHECK_EQ_INT(kindle_kbd_press(&k, by_kind(&k, KINDLE_KEY_BACKSPACE)), KINDLE_KBD_NONE);
}

static void test_kbd_utf8_backspace(void)
{
    kindle_kbd_t k;
    new_kbd(&k, "caf\xc3\xa9", 100);
    CHECK_EQ_INT(kindle_kbd_press(&k, by_kind(&k, KINDLE_KEY_BACKSPACE)), KINDLE_KBD_TEXT);
    CHECK(!strcmp(k.text, "caf"));
}

static void test_kbd_max(void)
{
    kindle_kbd_t k;
    new_kbd(&k, "abc", 3);
    CHECK_EQ_INT(kindle_kbd_press(&k, by_text(&k, "d")), KINDLE_KBD_NONE);
    CHECK(!strcmp(k.text, "abc"));
    CHECK_EQ_INT(kindle_kbd_press(&k, by_kind(&k, KINDLE_KEY_SPACE)), KINDLE_KBD_NONE);
    CHECK(!strcmp(k.text, "abc"));
    /* an over-long initial text is cut to max */
    new_kbd(&k, "abcdef", 4);
    CHECK(!strcmp(k.text, "abcd"));
}

static void test_kbd_layers(void)
{
    kindle_kbd_t k;
    new_kbd(&k, "", 100);
    CHECK_EQ_INT(kindle_kbd_press(&k, by_kind(&k, KINDLE_KEY_LAYER)), KINDLE_KBD_LAYOUT);
    CHECK_EQ_INT(k.layer, KINDLE_KBD_SYMBOLS);
    CHECK(by_text(&k, "1") >= 0);
    CHECK(by_text(&k, "q") < 0);
    CHECK_EQ_INT(kindle_kbd_press(&k, by_kind(&k, KINDLE_KEY_LAYER)), KINDLE_KBD_LAYOUT);
    CHECK_EQ_INT(k.layer, KINDLE_KBD_LETTERS);
    CHECK(by_text(&k, "q") >= 0);
    CHECK_EQ_INT(kindle_kbd_press(&k, by_kind(&k, KINDLE_KEY_DONE)), KINDLE_KBD_DONE);
    CHECK(!strcmp(k.keys[by_kind(&k, KINDLE_KEY_DONE)].label, "Done"));
}

#define CHECK_AREA_GC16(kp)                                          \
    do {                                                             \
        CHECK_EQ_INT(fb->last_refresh.region.x, (kp)->area.x);       \
        CHECK_EQ_INT(fb->last_refresh.region.y, (kp)->area.y);       \
        CHECK_EQ_INT(fb->last_refresh.region.w, (kp)->area.w);       \
        CHECK_EQ_INT(fb->last_refresh.region.h, (kp)->area.h);       \
        CHECK_EQ_INT(fb->last_refresh.mode, KINDLE_REFRESH_GC16);    \
        CHECK_EQ_INT(fb->last_refresh.full, 1);                      \
    } while (0)

static void test_kbd_tap_refresh(void)
{
    kindle_kbd_t k;
    new_kbd(&k, "", 100);
    kindle_fb_clear(fb, KINDLE_WHITE);
    kindle_kbd_draw(fb, &k);
    int q = by_text(&k, "q");
    kindle_rect_t r = k.keys[q].r;
    int n;
    CHECK_EQ_INT(kindle_kbd_tap(&k, fb, r.x + r.w / 2, r.y + r.h / 2), KINDLE_KBD_TEXT);
    CHECK(!strcmp(k.text, "q"));
    CHECK_EQ_INT(fb->last_refresh.region.x, r.x);
    CHECK_EQ_INT(fb->last_refresh.region.y, r.y);
    CHECK_EQ_INT(fb->last_refresh.region.w, r.w);
    CHECK_EQ_INT(fb->last_refresh.region.h, r.h);
    CHECK_EQ_INT(fb->last_refresh.mode, KINDLE_REFRESH_DU);
    CHECK_EQ_INT(fb->last_refresh.full, 0);
    CHECK_EQ_INT(fb->last_refresh.count, 2); /* inverted + normal, both DU */
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, r.x + 6, r.y + 6), KINDLE_WHITE);
    /* rounded: the corner pixel shows the gray tray, the outline is black */
    CHECK(kindle_fb_get_pixel(fb, r.x, r.y) != KINDLE_WHITE &&
          kindle_fb_get_pixel(fb, r.x, r.y) != KINDLE_BLACK);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, r.x + r.w / 2, r.y), KINDLE_BLACK);

    /* backspace is gray: pressed with DU, back to gray with a GL16 of the key */
    r = k.keys[by_kind(&k, KINDLE_KEY_BACKSPACE)].r;
    uint8_t gray = kindle_fb_get_pixel(fb, r.x + 6, r.y + 6);
    CHECK(gray != KINDLE_WHITE && gray != KINDLE_BLACK);
    n = fb->last_refresh.count;
    CHECK_EQ_INT(kindle_kbd_tap(&k, fb, r.x + r.w / 2, r.y + r.h / 2), KINDLE_KBD_TEXT);
    CHECK(!strcmp(k.text, ""));
    CHECK_EQ_INT(fb->last_refresh.count, n + 2);
    CHECK_EQ_INT(fb->last_refresh.region.x, r.x);
    CHECK_EQ_INT(fb->last_refresh.region.w, r.w);
    CHECK_EQ_INT(fb->last_refresh.mode, KINDLE_REFRESH_GL16);
    CHECK_EQ_INT(fb->last_refresh.full, 0);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, r.x + 6, r.y + 6), gray);
    q = by_text(&k, "q");
    r = k.keys[q].r;
    kindle_kbd_tap(&k, fb, r.x + r.w / 2, r.y + r.h / 2);

    /* a tap outside every key does nothing */
    n = fb->last_refresh.count;
    CHECK_EQ_INT(kindle_kbd_tap(&k, fb, 5, 5), KINDLE_KBD_NONE);
    CHECK_EQ_INT(fb->last_refresh.count, n);

    /* shift: no DU invert, one flashing GC16 of the keyboard area */
    n = fb->last_refresh.count;
    r = k.keys[by_kind(&k, KINDLE_KEY_SHIFT)].r;
    CHECK_EQ_INT(kindle_kbd_tap(&k, fb, r.x + r.w / 2, r.y + r.h / 2), KINDLE_KBD_LAYOUT);
    CHECK_EQ_INT(fb->last_refresh.count, n + 1);
    CHECK_AREA_GC16(&k);
    /* then a letter: TEXT, the labels go back with the same single GC16 */
    n = fb->last_refresh.count;
    r = k.keys[by_text(&k, "Z")].r;
    CHECK_EQ_INT(kindle_kbd_tap(&k, fb, r.x + r.w / 2, r.y + r.h / 2), KINDLE_KBD_TEXT);
    CHECK(!strcmp(k.text, "qZ"));
    CHECK(!k.shift);
    CHECK_EQ_INT(fb->last_refresh.count, n + 1);
    CHECK_AREA_GC16(&k);

    int l = by_kind(&k, KINDLE_KEY_LAYER);
    r = k.keys[l].r;
    n = fb->last_refresh.count;
    CHECK_EQ_INT(kindle_kbd_tap(&k, fb, r.x + r.w / 2, r.y + r.h / 2), KINDLE_KBD_LAYOUT);
    CHECK_EQ_INT(fb->last_refresh.count, n + 1);
    CHECK_AREA_GC16(&k);
    /* the layer key is drawn normally (gray), not left inverted */
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, r.x + 6, r.y + 6), gray);
    /* a symbol key press is back to DU */
    r = k.keys[by_text(&k, "1")].r;
    CHECK_EQ_INT(kindle_kbd_tap(&k, fb, r.x + r.w / 2, r.y + r.h / 2), KINDLE_KBD_TEXT);
    CHECK_EQ_INT(fb->last_refresh.mode, KINDLE_REFRESH_DU);
}

/* Ink bounding box of key i's label: {x0, y0, x1, y1} (inclusive). */
static void label_ink(const kindle_kbd_t *k, int i, int box[4])
{
    kindle_rect_t r = k->keys[i].r;
    box[0] = box[1] = 1 << 30;
    box[2] = box[3] = -1;
    for (int y = r.y + 3; y < r.y + r.h - 3; y++)
        for (int x = r.x + 4; x < r.x + r.w - 4; x++)
            if (kindle_fb_get_pixel(fb, x, y) < 0x80) {
                if (x < box[0]) box[0] = x;
                if (y < box[1]) box[1] = y;
                if (x > box[2]) box[2] = x;
                if (y > box[3]) box[3] = y;
            }
}

/* Labels are drawn in a size derived from the key height, not the caller's
 * (24 px) font: big, but with room to the key edges, and visually centred. */
static void test_kbd_label_size(void)
{
    kindle_text_metrics_t before = kindle_font_measure(font, "W");
    kindle_kbd_t k;
    new_kbd(&k, "", 100);
    kindle_fb_clear(fb, KINDLE_WHITE);
    kindle_kbd_draw(fb, &k);
    int box[4];
    kindle_rect_t r;

    /* ascender letter: 34-50% of the key height */
    r = k.keys[by_text(&k, "h")].r;
    label_ink(&k, by_text(&k, "h"), box);
    int h = box[3] - box[1] + 1;
    CHECK(h * 100 >= r.h * 34 && h * 100 <= r.h * 50);
    /* wide letters keep >= 10 px to the key sides */
    const char *wide[] = {"w", "m"};
    for (int i = 0; i < 2; i++) {
        r = k.keys[by_text(&k, wide[i])].r;
        label_ink(&k, by_text(&k, wide[i]), box);
        CHECK(box[0] - r.x >= 10 && r.x + r.w - 1 - box[2] >= 10);
    }
    /* descenders keep >= 12 px to the bottom edge */
    const char *desc[] = {"p", "q", "y", "j"};
    for (int i = 0; i < 4; i++) {
        r = k.keys[by_text(&k, desc[i])].r;
        label_ink(&k, by_text(&k, desc[i]), box);
        CHECK(r.y + r.h - 1 - box[3] >= 12);
    }
    /* an x-height letter sits near the middle (within 6 px) */
    r = k.keys[by_text(&k, "a")].r;
    label_ink(&k, by_text(&k, "a"), box);
    int above = box[1] - r.y, below = r.y + r.h - 1 - box[3];
    CHECK(above - below <= 6 && below - above <= 6);

    /* the caller's font object keeps its size */
    kindle_text_metrics_t after = kindle_font_measure(font, "W");
    CHECK_EQ_INT(after.height_px, before.height_px);
    CHECK_EQ_INT(after.width_px, before.width_px);
}

int main(void)
{
    printf("test-kbd\n");
    fb = kindle_fb_open_mem(758, 1024, 0, NULL);
    font = kindle_font_load(TEST_FONT, 24);
    if (!fb || !font) {
        fprintf(stderr, "cannot open mock fb or font %s\n", TEST_FONT);
        return 1;
    }
    RUN(test_kbd_area);
    RUN(test_kbd_geometry);
    RUN(test_kbd_hit);
    RUN(test_kbd_typing);
    RUN(test_kbd_utf8_backspace);
    RUN(test_kbd_max);
    RUN(test_kbd_layers);
    RUN(test_kbd_tap_refresh);
    RUN(test_kbd_label_size);
    kindle_font_free(font);
    kindle_fb_close(fb);
    return TEST_SUMMARY("test-kbd");
}
