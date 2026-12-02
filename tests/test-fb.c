/*
 * Host-side tests for the libkindle-eink framebuffer core + EPDC refresh
 * (plan Task 5). Built with -DKINDLE_FB_MOCK: kindle_fb_open() returns a
 * malloc'd 758x1024 8bpp buffer and kindle_fb_refresh() records its
 * arguments instead of issuing MXCFB ioctls.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "kindle-eink.h"
#include "kindle-mxcfb.h"
#include "test-harness.h"

#define W 758
#define H 1024

/* Count bytes in the visible frame equal to v. */
static long count_val(const kindle_fb_t *fb, uint8_t v)
{
    long n = 0;
    for (int y = 0; y < fb->height; y++)
        for (int x = 0; x < fb->width; x++)
            if (fb->pixels[(size_t)y * fb->stride + x] == v)
                n++;
    return n;
}

static void test_open_mock_geometry(void)
{
    kindle_fb_t *fb = kindle_fb_open();
    CHECK(fb != NULL);
    if (!fb)
        return;
    CHECK_EQ_INT(fb->width, W);
    CHECK_EQ_INT(fb->height, H);
    CHECK_EQ_INT(fb->stride, W);
    CHECK_EQ_INT(fb->bpp, 8);
    CHECK_EQ_INT(kindle_fb_width(fb), W);
    CHECK_EQ_INT(kindle_fb_height(fb), H);
    kindle_rect_t b = kindle_fb_bounds(fb);
    CHECK_EQ_INT(b.x, 0);
    CHECK_EQ_INT(b.y, 0);
    CHECK_EQ_INT(b.w, W);
    CHECK_EQ_INT(b.h, H);
    kindle_fb_close(fb);
    kindle_fb_close(NULL); /* must be a no-op */
}

static void test_gray_constants(void)
{
    /* mxc_epdc_fb on the PW2 is 0 = black, 255 = white (see header). */
    CHECK_EQ_INT(KINDLE_BLACK, 0);
    CHECK_EQ_INT(KINDLE_WHITE, 255);
    CHECK(KINDLE_GRAY(0) == KINDLE_BLACK);
    CHECK(KINDLE_GRAY(15) == KINDLE_WHITE);
    CHECK(KINDLE_GRAY(8) > KINDLE_GRAY(7));
}

static void test_pixel_offsets(void)
{
    kindle_fb_t *fb = kindle_fb_open();
    kindle_fb_clear(fb, KINDLE_WHITE);
    kindle_fb_pixel(fb, 0, 0, 0x11);
    kindle_fb_pixel(fb, 757, 1023, 0x22);
    kindle_fb_pixel(fb, 10, 20, 0x33);
    CHECK_EQ_INT(fb->pixels[0], 0x11);
    CHECK_EQ_INT(fb->pixels[(size_t)1023 * W + 757], 0x22);
    CHECK_EQ_INT(fb->pixels[(size_t)20 * W + 10], 0x33);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 10, 20), 0x33);
    CHECK_EQ_INT(count_val(fb, KINDLE_WHITE), (long)W * H - 3);
    kindle_fb_close(fb);
}

static void test_pixel_out_of_bounds(void)
{
    kindle_fb_t *fb = kindle_fb_open();
    kindle_fb_clear(fb, KINDLE_WHITE);
    kindle_fb_pixel(fb, 758, 0, 0);
    kindle_fb_pixel(fb, 0, 1024, 0);
    kindle_fb_pixel(fb, -1, 0, 0);
    kindle_fb_pixel(fb, 0, -1, 0);
    kindle_fb_pixel(fb, 800, 1100, 0);
    kindle_fb_pixel(fb, -2147483647 - 1, 2147483647, 0);
    CHECK_EQ_INT(count_val(fb, KINDLE_WHITE), (long)W * H);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 800, 1100), KINDLE_WHITE);
    kindle_fb_close(fb);
}

static void test_rect_fill(void)
{
    kindle_fb_t *fb = kindle_fb_open();
    kindle_fb_clear(fb, KINDLE_WHITE);
    kindle_rect_t r = {100, 200, 50, 30};
    kindle_fb_rect(fb, r, 0x40);
    CHECK_EQ_INT(count_val(fb, 0x40), 50 * 30);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 100, 200), 0x40);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 149, 229), 0x40);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 150, 229), KINDLE_WHITE);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 149, 230), KINDLE_WHITE);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 99, 200), KINDLE_WHITE);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 100, 199), KINDLE_WHITE);
    kindle_fb_close(fb);
}

static void test_rect_clipping(void)
{
    kindle_fb_t *fb = kindle_fb_open();
    kindle_fb_clear(fb, KINDLE_WHITE);
    /* Partially off the bottom-right corner: only the 8x4 overlap is drawn. */
    kindle_fb_rect(fb, (kindle_rect_t){750, 1020, 100, 100}, 0x10);
    CHECK_EQ_INT(count_val(fb, 0x10), 8 * 4);
    /* Partially off the top-left. */
    kindle_fb_rect(fb, (kindle_rect_t){-5, -5, 10, 10}, 0x20);
    CHECK_EQ_INT(count_val(fb, 0x20), 5 * 5);
    /* Entirely off-screen, degenerate and overflowing rects: no-ops. */
    kindle_fb_rect(fb, (kindle_rect_t){800, 1100, 10, 10}, 0x30);
    kindle_fb_rect(fb, (kindle_rect_t){-100, -100, 50, 50}, 0x30);
    kindle_fb_rect(fb, (kindle_rect_t){10, 10, 0, 10}, 0x30);
    kindle_fb_rect(fb, (kindle_rect_t){10, 10, 10, -1}, 0x30);
    kindle_fb_rect(fb, (kindle_rect_t){10, 10, -10, -10}, 0x30);
    CHECK_EQ_INT(count_val(fb, 0x30), 0);
    /* Huge w/h must not overflow int arithmetic. */
    kindle_fb_rect(fb, (kindle_rect_t){700, 1000, 2147483647, 2147483647}, 0x50);
    CHECK_EQ_INT(count_val(fb, 0x50), 58 * 24);
    kindle_fb_close(fb);
}

static void test_clear_fills_everything(void)
{
    kindle_fb_t *fb = kindle_fb_open();
    kindle_fb_clear(fb, 0x77);
    CHECK_EQ_INT(count_val(fb, 0x77), (long)W * H);
    kindle_fb_clear(fb, KINDLE_BLACK);
    CHECK_EQ_INT(count_val(fb, KINDLE_BLACK), (long)W * H);
    kindle_fb_close(fb);
}

static void test_lines_and_outline(void)
{
    kindle_fb_t *fb = kindle_fb_open();
    kindle_fb_clear(fb, KINDLE_WHITE);
    kindle_fb_hline(fb, 10, 5, 20, 0x01);
    CHECK_EQ_INT(count_val(fb, 0x01), 20);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 29, 5), 0x01);
    kindle_fb_vline(fb, 3, 100, 7, 0x02);
    CHECK_EQ_INT(count_val(fb, 0x02), 7);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 3, 106), 0x02);
    kindle_fb_hline(fb, 740, 1023, 100, 0x03); /* clipped to 18 */
    CHECK_EQ_INT(count_val(fb, 0x03), 18);
    kindle_fb_vline(fb, 758, 0, 100, 0x04);    /* fully off */
    kindle_fb_hline(fb, 0, -1, 100, 0x04);
    CHECK_EQ_INT(count_val(fb, 0x04), 0);

    kindle_fb_clear(fb, KINDLE_WHITE);
    kindle_fb_rect_outline(fb, (kindle_rect_t){100, 100, 10, 8}, 2, 0x05);
    /* 10x8 outer minus 6x4 inner hole */
    CHECK_EQ_INT(count_val(fb, 0x05), 10 * 8 - 6 * 4);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 104, 104), KINDLE_WHITE);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 101, 104), 0x05);
    /* thickness larger than half the box => solid fill */
    kindle_fb_clear(fb, KINDLE_WHITE);
    kindle_fb_rect_outline(fb, (kindle_rect_t){0, 0, 6, 6}, 4, 0x06);
    CHECK_EQ_INT(count_val(fb, 0x06), 36);
    /* thickness <= 0 => nothing */
    kindle_fb_rect_outline(fb, (kindle_rect_t){200, 200, 6, 6}, 0, 0x07);
    CHECK_EQ_INT(count_val(fb, 0x07), 0);
    /* outline partially off-screen must not crash */
    kindle_fb_rect_outline(fb, (kindle_rect_t){750, 1000, 100, 100}, 3, 0x08);
    CHECK(count_val(fb, 0x08) > 0);
    kindle_fb_close(fb);
}

static void test_round_rect(void)
{
    kindle_fb_t *fb = kindle_fb_open();
    kindle_rect_t r = {100, 100, 20, 16};
    kindle_fb_clear(fb, KINDLE_WHITE);
    /* radius 0 = plain rect */
    kindle_fb_round_rect(fb, r, 0, 0x05);
    CHECK_EQ_INT(count_val(fb, 0x05), 20 * 16);
    kindle_fb_clear(fb, KINDLE_WHITE);
    kindle_fb_round_rect(fb, r, 4, 0x05);
    long full = count_val(fb, 0x05);
    CHECK(full < 20 * 16 && full > 20 * 16 - 4 * 16);
    /* corners cut, edge midpoints and the 4-fold symmetric corners kept */
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 100, 100), KINDLE_WHITE);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 119, 115), KINDLE_WHITE);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 110, 100), 0x05);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 100, 108), 0x05);
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 20; x++) {
            uint8_t v = kindle_fb_get_pixel(fb, 100 + x, 100 + y);
            CHECK_EQ_INT(kindle_fb_get_pixel(fb, 119 - x, 100 + y), v);
            CHECK_EQ_INT(kindle_fb_get_pixel(fb, 100 + x, 115 - y), v);
        }
    /* the outline ring plus the inner rounded rect tile the filled shape */
    kindle_fb_clear(fb, KINDLE_WHITE);
    kindle_fb_round_rect(fb, (kindle_rect_t){102, 102, 16, 12}, 2, 0x06);
    kindle_fb_round_rect_outline(fb, r, 4, 2, 0x07);
    CHECK_EQ_INT(count_val(fb, 0x06) + count_val(fb, 0x07), full);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 100, 100), KINDLE_WHITE);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 110, 101), 0x07);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 110, 102), 0x06);
    /* thickness >= half the box => solid; <= 0 => nothing; off-screen ok */
    kindle_fb_clear(fb, KINDLE_WHITE);
    kindle_fb_round_rect_outline(fb, r, 4, 8, 0x08);
    CHECK_EQ_INT(count_val(fb, 0x08), full);
    kindle_fb_round_rect_outline(fb, (kindle_rect_t){200, 200, 6, 6}, 2, 0, 0x09);
    CHECK_EQ_INT(count_val(fb, 0x09), 0);
    kindle_fb_round_rect_outline(fb, (kindle_rect_t){750, 1000, 100, 100}, 4, 3, 0x0A);
    kindle_fb_round_rect(fb, (kindle_rect_t){-50, -50, 100, 100}, 500, 0x0B);
    CHECK(count_val(fb, 0x0A) > 0 && count_val(fb, 0x0B) > 0);
    kindle_fb_close(fb);
}

static void test_ui_helpers(void)
{
    kindle_fb_t *fb = kindle_fb_open();
    kindle_rect_t r = {100, 100, 40, 30};
    /* key: rounded fill, 1 px black outline, the corners keep the tray */
    kindle_fb_clear(fb, KINDLE_UI_TRAY);
    kindle_fb_key(fb, r, KINDLE_WHITE);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 100, 100), KINDLE_UI_TRAY);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 120, 100), KINDLE_BLACK);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 120, 101), KINDLE_WHITE);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 139, 115), KINDLE_BLACK);
    /* rounded invert: inside flipped, corners kept, twice = identity */
    kindle_fb_invert_round(fb, r, KINDLE_UI_RADIUS);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 100, 100), KINDLE_UI_TRAY);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 120, 101), KINDLE_BLACK);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 120, 100), KINDLE_WHITE);
    kindle_fb_invert_round(fb, r, KINDLE_UI_RADIUS);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 120, 101), KINDLE_WHITE);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 120, 100), KINDLE_BLACK);
    kindle_fb_invert_round(fb, (kindle_rect_t){-5, -5, 10, 10}, 3); /* clipped, no crash */
    /* fade: white -> lo, black -> hi, linear between */
    kindle_fb_clear(fb, KINDLE_WHITE);
    kindle_fb_pixel(fb, 1, 0, KINDLE_BLACK);
    kindle_fb_pixel(fb, 2, 0, 0x80);
    kindle_fb_fade(fb, (kindle_rect_t){0, 0, 3, 1}, 0x44, 0xCC);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 0, 0), 0xCC);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 1, 0), 0x44);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 2, 0), 0x88);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 3, 0), KINDLE_WHITE);
    kindle_fb_close(fb);
}

static void test_blit(void)
{
    kindle_fb_t *fb = kindle_fb_open();
    kindle_fb_clear(fb, KINDLE_WHITE);
    uint8_t src[4 * 3];
    for (int i = 0; i < 12; i++)
        src[i] = (uint8_t)(i + 1);
    kindle_fb_blit(fb, (kindle_rect_t){10, 10, 4, 3}, src);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 10, 10), 1);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 13, 10), 4);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 10, 11), 5);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 13, 12), 12);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 14, 12), KINDLE_WHITE);

    /* Clipped on the left/top: source must be offset, stride stays r.w. */
    kindle_fb_clear(fb, KINDLE_WHITE);
    kindle_fb_blit(fb, (kindle_rect_t){-2, -1, 4, 3}, src);
    /* visible: src cols 2..3, rows 1..2 */
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 0, 0), 7);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 1, 0), 8);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 0, 1), 11);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 1, 1), 12);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 2, 0), KINDLE_WHITE);

    /* Clipped on the right/bottom. */
    kindle_fb_clear(fb, KINDLE_WHITE);
    kindle_fb_blit(fb, (kindle_rect_t){756, 1022, 4, 3}, src);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 756, 1022), 1);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 757, 1022), 2);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 756, 1023), 5);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 757, 1023), 6);

    /* Fully off-screen / NULL / degenerate: no-ops, no crash. */
    kindle_fb_clear(fb, KINDLE_WHITE);
    kindle_fb_blit(fb, (kindle_rect_t){800, 1100, 4, 3}, src);
    kindle_fb_blit(fb, (kindle_rect_t){0, 0, 4, 3}, NULL);
    kindle_fb_blit(fb, (kindle_rect_t){0, 0, 0, 3}, src);
    kindle_fb_blit(fb, (kindle_rect_t){0, 0, -4, 3}, src);
    CHECK_EQ_INT(count_val(fb, KINDLE_WHITE), (long)W * H);
    kindle_fb_close(fb);
}

/* A memory fb with stride > width and canaries around the buffer: drawing
 * anywhere (including the padding columns' neighbours) must never touch the
 * padding or the canaries. */
static void test_stride_and_canaries(void)
{
    enum { MW = 37, MH = 23, MS = 48, PAD = 64 };
    size_t len = (size_t)MS * MH;
    uint8_t *raw = malloc(len + 2 * PAD);
    memset(raw, 0xA5, len + 2 * PAD);
    uint8_t *buf = raw + PAD;
    kindle_fb_t *fb = kindle_fb_open_mem(MW, MH, MS, buf);
    CHECK(fb != NULL);
    if (!fb) {
        free(raw);
        return;
    }
    CHECK_EQ_INT(fb->stride, MS);
    kindle_fb_clear(fb, 0x00);
    kindle_fb_rect(fb, (kindle_rect_t){-10, -10, 1000, 1000}, 0x01);
    kindle_fb_hline(fb, -5, MH - 1, 500, 0x02);
    kindle_fb_vline(fb, MW - 1, -5, 500, 0x03);
    kindle_fb_pixel(fb, MW, 0, 0x04);
    kindle_fb_pixel(fb, 800, 1100, 0x04);
    uint8_t src[100 * 100];
    memset(src, 0x09, sizeof src);
    kindle_fb_blit(fb, (kindle_rect_t){MW - 50, MH - 50, 100, 100}, src);
    kindle_fb_rect_outline(fb, (kindle_rect_t){-3, -3, MW + 6, MH + 6}, 5, 0x0B);

    int canary_ok = 1;
    for (int i = 0; i < PAD; i++)
        if (raw[i] != 0xA5 || raw[PAD + len + i] != 0xA5)
            canary_ok = 0;
    CHECK(canary_ok);
    int padding_ok = 1;
    for (int y = 0; y < MH; y++)
        for (int x = MW; x < MS; x++)
            if (buf[(size_t)y * MS + x] != 0xA5)
                padding_ok = 0;
    CHECK(padding_ok);
    kindle_fb_close(fb); /* must not free a caller-owned buffer */
    free(raw);

    /* invalid geometry */
    CHECK(kindle_fb_open_mem(0, 10, 10, NULL) == NULL);
    CHECK(kindle_fb_open_mem(10, 10, 5, NULL) == NULL);
    /* library-allocated */
    fb = kindle_fb_open_mem(16, 16, 0, NULL);
    CHECK(fb != NULL);
    if (fb) {
        CHECK_EQ_INT(fb->stride, 16);
        kindle_fb_close(fb);
    }
}

static void test_rect_helpers(void)
{
    kindle_rect_t a = {0, 0, 10, 10}, b = {5, 5, 10, 10};
    kindle_rect_t i = kindle_rect_intersect(a, b);
    CHECK_EQ_INT(i.x, 5);
    CHECK_EQ_INT(i.y, 5);
    CHECK_EQ_INT(i.w, 5);
    CHECK_EQ_INT(i.h, 5);
    i = kindle_rect_intersect(a, (kindle_rect_t){20, 20, 5, 5});
    CHECK(i.w == 0 || i.h == 0);
    CHECK(kindle_rect_contains(a, 0, 0));
    CHECK(kindle_rect_contains(a, 9, 9));
    CHECK(!kindle_rect_contains(a, 10, 9));
    CHECK(!kindle_rect_contains(a, -1, 0));
    CHECK(!kindle_rect_contains((kindle_rect_t){0, 0, 0, 0}, 0, 0));
}

/* ---- EPDC ---- */

static void test_mxcfb_abi(void)
{
    /* Values cross-checked against koreader-base ffi/mxcfb_kindle_h.lua */
    CHECK_EQ_INT(sizeof(struct mxcfb_update_data), 72);
    CHECK_EQ_INT(sizeof(struct mxcfb_update_marker_data), 8);
    CHECK_EQ_INT(MXCFB_SEND_UPDATE, 1078478382u);              /* 0x4048462e */
    CHECK_EQ_INT(MXCFB_WAIT_FOR_UPDATE_COMPLETE, 3221767727u); /* 0xc008462f */
    CHECK_EQ_INT(MXCFB_WAIT_FOR_UPDATE_COMPLETE_PEARL, 1074021935u);
    CHECK_EQ_INT(WAVEFORM_MODE_GC16, 2);
    CHECK_EQ_INT(WAVEFORM_MODE_DU, 1);
    CHECK_EQ_INT(WAVEFORM_MODE_A2, 4);
    CHECK_EQ_INT(WAVEFORM_MODE_GL16, 5);
    CHECK_EQ_INT(WAVEFORM_MODE_REAGL, 8);
    CHECK_EQ_INT(WAVEFORM_MODE_AUTO, 257);
    CHECK_EQ_INT(TEMP_USE_AUTO, 0x1001);
}

static void test_refresh_records_mode(void)
{
    kindle_fb_t *fb = kindle_fb_open();
    const kindle_refresh_record_t *rec = &fb->last_refresh;
    CHECK_EQ_INT(rec->count, 0);

    kindle_fb_refresh(fb, (kindle_rect_t){10, 20, 30, 40}, KINDLE_REFRESH_GC16);
    CHECK_EQ_INT(rec->count, 1);
    CHECK_EQ_INT(rec->region.x, 10);
    CHECK_EQ_INT(rec->region.y, 20);
    CHECK_EQ_INT(rec->region.w, 30);
    CHECK_EQ_INT(rec->region.h, 40);
    CHECK_EQ_INT(rec->mode, KINDLE_REFRESH_GC16);
    CHECK_EQ_INT(rec->full, 1);
    CHECK_EQ_INT(rec->waveform, WAVEFORM_MODE_GC16);
    CHECK(rec->marker != 0);
    uint32_t m1 = rec->marker;

    static const struct {
        kindle_refresh_mode_t mode;
        uint32_t wf;
        int full;
    } table[] = {
        {KINDLE_REFRESH_DU, WAVEFORM_MODE_DU, 0},
        {KINDLE_REFRESH_A2, WAVEFORM_MODE_A2, 0},
        {KINDLE_REFRESH_GL16, WAVEFORM_MODE_GL16, 0},
        {KINDLE_REFRESH_AUTO, WAVEFORM_MODE_AUTO, 0},
        {KINDLE_REFRESH_GC16_FAST, WAVEFORM_MODE_GC16_FAST, 0},
        {KINDLE_REFRESH_REAGL, WAVEFORM_MODE_REAGL, 1},
        {KINDLE_REFRESH_REAGLD, WAVEFORM_MODE_REAGLD, 1},
    };
    for (size_t i = 0; i < sizeof table / sizeof table[0]; i++) {
        kindle_fb_refresh(fb, (kindle_rect_t){0, 0, 100, 100}, table[i].mode);
        CHECK_EQ_INT(rec->mode, table[i].mode);
        CHECK_EQ_INT(rec->waveform, table[i].wf);
        CHECK_EQ_INT(rec->full, table[i].full);
    }
    CHECK(rec->marker != m1); /* markers advance */
    CHECK_EQ_INT(rec->count, 8);

    /* DU follows koreader-base: force monochrome */
    kindle_fb_refresh(fb, (kindle_rect_t){0, 0, 100, 100}, KINDLE_REFRESH_DU);
    CHECK(rec->flags & EPDC_FLAG_FORCE_MONOCHROME);
    kindle_fb_refresh(fb, (kindle_rect_t){0, 0, 100, 100}, KINDLE_REFRESH_GL16);
    CHECK(!(rec->flags & EPDC_FLAG_FORCE_MONOCHROME));

    /* explicit override of update mode */
    kindle_fb_refresh_ex(fb, (kindle_rect_t){0, 0, 100, 100}, KINDLE_REFRESH_GL16, 1);
    CHECK_EQ_INT(rec->full, 1);
    kindle_fb_refresh_ex(fb, (kindle_rect_t){0, 0, 100, 100}, KINDLE_REFRESH_GC16, 0);
    CHECK_EQ_INT(rec->full, 0);
    kindle_fb_close(fb);
}

static void test_refresh_clipping(void)
{
    kindle_fb_t *fb = kindle_fb_open();
    const kindle_refresh_record_t *rec = &fb->last_refresh;

    kindle_fb_refresh(fb, (kindle_rect_t){700, 1000, 500, 500}, KINDLE_REFRESH_GL16);
    CHECK_EQ_INT(rec->count, 1);
    CHECK_EQ_INT(rec->region.x, 700);
    CHECK_EQ_INT(rec->region.y, 1000);
    CHECK_EQ_INT(rec->region.w, 58);
    CHECK_EQ_INT(rec->region.h, 24);

    kindle_fb_refresh(fb, (kindle_rect_t){-10, -10, 20, 30}, KINDLE_REFRESH_GL16);
    CHECK_EQ_INT(rec->region.x, 0);
    CHECK_EQ_INT(rec->region.y, 0);
    CHECK_EQ_INT(rec->region.w, 10);
    CHECK_EQ_INT(rec->region.h, 20);

    /* Off-screen / empty: nothing is sent. */
    int before = rec->count;
    kindle_fb_refresh(fb, (kindle_rect_t){800, 1100, 10, 10}, KINDLE_REFRESH_GC16);
    kindle_fb_refresh(fb, (kindle_rect_t){10, 10, 0, 10}, KINDLE_REFRESH_GC16);
    kindle_fb_refresh(fb, (kindle_rect_t){10, 10, -5, -5}, KINDLE_REFRESH_GC16);
    CHECK_EQ_INT(rec->count, before);
    CHECK_EQ_INT(kindle_fb_refresh_ex(fb, (kindle_rect_t){900, 0, 5, 5},
                                      KINDLE_REFRESH_DU, 0), 0);

    /* 1px regions are known to upset the PW2 EPDC (koreader#1299):
     * they are grown to at least 2x2, staying inside the screen. */
    kindle_fb_refresh(fb, (kindle_rect_t){757, 1023, 1, 1}, KINDLE_REFRESH_DU);
    CHECK_EQ_INT(rec->region.w, 2);
    CHECK_EQ_INT(rec->region.h, 2);
    CHECK_EQ_INT(rec->region.x, 756);
    CHECK_EQ_INT(rec->region.y, 1022);
    kindle_fb_refresh(fb, (kindle_rect_t){5, 5, 1, 300}, KINDLE_REFRESH_DU);
    CHECK_EQ_INT(rec->region.x, 5);
    CHECK_EQ_INT(rec->region.w, 2);
    CHECK_EQ_INT(rec->region.h, 300);

    /* full screen */
    kindle_fb_refresh(fb, kindle_fb_bounds(fb), KINDLE_REFRESH_GC16);
    CHECK_EQ_INT(rec->region.w, W);
    CHECK_EQ_INT(rec->region.h, H);
    kindle_fb_close(fb);
}

static void test_wait(void)
{
    kindle_fb_t *fb = kindle_fb_open();
    CHECK_EQ_INT(kindle_fb_wait(fb), 0); /* nothing pending: ok */
    uint32_t m = kindle_fb_refresh_ex(fb, kindle_fb_bounds(fb), KINDLE_REFRESH_GC16, 1);
    CHECK(m != 0);
    CHECK_EQ_INT(kindle_fb_wait(fb), 0);
    CHECK_EQ_INT(fb->last_refresh.waited_marker, m);
    CHECK_EQ_INT(kindle_fb_wait_marker(fb, m), 0);
    kindle_fb_close(fb);
}

static void test_wait_recent(void)
{
    kindle_fb_t *fb = kindle_fb_open_mem(64, 64, 0, NULL);
    CHECK_EQ_INT(kindle_fb_wait_recent(fb, 0, 700), 1);
    uint32_t m = kindle_fb_refresh_ex(fb, (kindle_rect_t){0, 0, 64, 64}, KINDLE_REFRESH_GL16, 0);
    int c = fb->last_refresh.wait_count;
    /* just submitted: waited for */
    CHECK_EQ_INT(kindle_fb_wait_recent(fb, m, 700), 0);
    CHECK_EQ_INT(fb->last_refresh.wait_count, c + 1);
    CHECK_EQ_INT(fb->last_refresh.waited_marker, m);
    /* older than the bound: no wait */
    CHECK_EQ_INT(kindle_fb_wait_recent(fb, m, 0), 1);
    CHECK_EQ_INT(fb->last_refresh.wait_count, c + 1);
    /* unknown marker, or pushed out of the history: no wait */
    CHECK_EQ_INT(kindle_fb_wait_recent(fb, m + 100, 700), 1);
    for (int i = 0; i < KINDLE_FB_RECENT; i++)
        kindle_fb_refresh_ex(fb, (kindle_rect_t){0, 0, 64, 64}, KINDLE_REFRESH_DU, 0);
    CHECK_EQ_INT(kindle_fb_wait_recent(fb, m, 700), 1);
    CHECK_EQ_INT(fb->last_refresh.wait_count, c + 1);
    CHECK_EQ_INT(kindle_fb_wait_recent(NULL, m, 700), -1);
    kindle_fb_close(fb);
}

int main(void)
{
    printf("test-fb\n");
    RUN(test_open_mock_geometry);
    RUN(test_gray_constants);
    RUN(test_pixel_offsets);
    RUN(test_pixel_out_of_bounds);
    RUN(test_rect_fill);
    RUN(test_rect_clipping);
    RUN(test_clear_fills_everything);
    RUN(test_lines_and_outline);
    RUN(test_round_rect);
    RUN(test_ui_helpers);
    RUN(test_blit);
    RUN(test_stride_and_canaries);
    RUN(test_rect_helpers);
    RUN(test_mxcfb_abi);
    RUN(test_refresh_records_mode);
    RUN(test_refresh_clipping);
    RUN(test_wait);
    RUN(test_wait_recent);
    return TEST_SUMMARY("test-fb");
}
