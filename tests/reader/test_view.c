/* Host tests for kindling-reader's page view (view.c) and UI fonts (fonts.c)
 * on a memory framebuffer, without the event loop.
 *
 * Environment (set by tests/reader/Makefile):
 *   READER_FIXTURES        directory written by make-fixtures.py
 *   KINDLING_READER_FONTS  stand-in fonts dir (DejaVuSans as Literata-* and
 *                          Inter-* files), absolute path
 * KINDLING_STORAGE is set here to a fresh temp dir per test. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "cover.h"
#include "doc.h"
#include "fonts.h"
#include "menu.h"
#include "store.h"
#include "style.h"
#include "test-harness.h"
#include "toc.h"
#include "view.h"

#define W KINDLE_MOCK_WIDTH
#define H KINDLE_MOCK_HEIGHT

static const char *fixdir;
static char storage[256];

static const char *fix(const char *name)
{
    static char buf[4][1024];
    static int i;
    i = (i + 1) % 4;
    snprintf(buf[i], sizeof buf[i], "%s/%s", fixdir, name);
    return buf[i];
}

static void fresh_storage(void)
{
    if (storage[0]) {
        char cmd[512];
        snprintf(cmd, sizeof cmd, "rm -rf '%s'", storage);
        if (system(cmd) != 0)
            fprintf(stderr, "cannot remove %s\n", storage);
    }
    snprintf(storage, sizeof storage, "/tmp/rd-view-test.XXXXXX");
    if (!mkdtemp(storage)) {
        perror("mkdtemp");
        exit(1);
    }
    setenv("KINDLING_STORAGE", storage, 1);
}

/* Fresh storage, memory fb, fonts, rd_view_open. NULL on failure. */
static kindle_fb_t *open_view(rd_view_t *v, const char *name, int new_storage)
{
    if (new_storage)
        fresh_storage();
    memset(v, 0, sizeof *v);
    kindle_fb_t *fb = kindle_fb_open_mem(W, H, 0, NULL);
    if (!fb)
        return NULL;
    if (rd_ui_fonts_load(&v->fonts) != 0) {
        fprintf(stderr, "no UI font\n");
        kindle_fb_close(fb);
        return NULL;
    }
    char err[256] = "";
    if (rd_view_open(v, fb, fix(name), err, sizeof err) != 0) {
        fprintf(stderr, "open %s: %s\n", name, err);
        kindle_fb_close(fb);
        return NULL;
    }
    return fb;
}

static void close_view(rd_view_t *v, kindle_fb_t *fb)
{
    rd_view_close(v);
    kindle_fb_close(fb);
}

static int loc_eq(rd_loc_t a, int c, int p)
{
    return a.chapter == c && a.page == p;
}

static int count_gray(kindle_fb_t *fb, int x0, int y0, int x1, int y1, uint8_t lo, uint8_t hi)
{
    int n = 0;
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) {
            uint8_t g = kindle_fb_get_pixel(fb, x, y);
            if (g >= lo && g <= hi)
                n++;
        }
    return n;
}

static void test_fonts_load(void)
{
    rd_ui_fonts_t f;
    memset(&f, 0, sizeof f);
    CHECK_EQ_INT(rd_ui_fonts_load(&f), 0);
    CHECK(f.ui != NULL);
    CHECK(f.ui_small != NULL);
    rd_ui_fonts_free(&f);
    CHECK(f.ui == NULL && f.ui_small == NULL);

    const char *old = getenv("KINDLING_READER_FONTS");
    char save[1024];
    snprintf(save, sizeof save, "%s", old ? old : "");
    setenv("KINDLING_READER_FONTS", "/nonexistent-rd-fonts", 1);
    CHECK_EQ_INT(rd_ui_fonts_load(&f), -1);
    CHECK(f.ui == NULL && f.ui_small == NULL);
    setenv("KINDLING_READER_FONTS", save, 1);
}

static void test_open_shows_first_page(void)
{
    rd_view_t v;
    kindle_fb_t *fb = open_view(&v, "small.epub", 1);
    CHECK(fb != NULL);
    if (!fb)
        return;
    CHECK(loc_eq(v.loc, 0, 0));
    CHECK_EQ_INT(fb->last_refresh.count, 1);
    CHECK_EQ_INT(fb->last_refresh.mode, KINDLE_REFRESH_GC16);
    CHECK_EQ_INT(fb->last_refresh.full, 1);
    CHECK_EQ_INT(fb->last_refresh.region.w, W);
    CHECK_EQ_INT(fb->last_refresh.region.h, H);
    /* text inside the side margins only */
    CHECK(count_gray(fb, RD_MARGIN_X, 0, W - RD_MARGIN_X, H, 0, 127) > 1000);
    CHECK_EQ_INT(count_gray(fb, 0, 0, RD_MARGIN_X - 4, H - RD_MARK_BOTTOM, 0, 254), 0);
    CHECK_EQ_INT(count_gray(fb, W - RD_MARGIN_X + 4, 0, W, H - RD_MARK_BOTTOM, 0, 254), 0);
    rd_pos_t p;
    CHECK_EQ_INT(rd_pos_load(&v.key, &p), 0);
    CHECK_EQ_INT(p.chapter, 0);
    CHECK_EQ_INT(p.page, 0);
    CHECK_EQ_INT(p.chfrac, 0);
    CHECK_EQ_INT(p.size_idx, RD_SIZE_DEFAULT);
    CHECK_EQ_INT(p.face, RD_FACE_LITERATA);
    CHECK_EQ_INT(p.layout, RD_LAYOUT_VERSION);
    char title[256];
    snprintf(title, sizeof title, "%s", v.title);
    CHECK(strcmp(title, "Small Test Book") == 0);
    close_view(&v, fb);
}

static void test_turn_uses_prerendered_next(void)
{
    rd_view_t v;
    kindle_fb_t *fb = open_view(&v, "small.epub", 1);
    CHECK(fb != NULL);
    if (!fb)
        return;
    CHECK(rd_view_idle_pending(&v));
    rd_view_idle(&v);
    CHECK(!rd_view_idle_pending(&v));
    int r0 = v.renders;
    rd_view_turn(&v, +1);
    CHECK(loc_eq(v.loc, 0, 1));
    CHECK_EQ_INT(v.renders, r0); /* slot swap, no render */
    CHECK_EQ_INT(fb->last_refresh.count, 2);
    CHECK_EQ_INT(fb->last_refresh.mode, RD_TURN_MODE_DEFAULT);
    CHECK_EQ_INT(fb->last_refresh.full, 0);
    rd_pos_t p;
    CHECK_EQ_INT(rd_pos_load(&v.key, &p), 0);
    CHECK_EQ_INT(p.page, 1);
    CHECK_EQ_INT(p.chfrac, rd_chfrac(1, rd_doc_chapter_pages(v.doc, 0)));
    /* without idle: one render */
    rd_view_turn(&v, +1);
    CHECK(loc_eq(v.loc, 0, 2));
    CHECK_EQ_INT(v.renders, r0 + 1);
    /* back: the page swapped out of cur is still in next, no render */
    rd_view_turn(&v, -1);
    CHECK(loc_eq(v.loc, 0, 1));
    CHECK_EQ_INT(v.renders, r0 + 1);
    CHECK_EQ_INT(fb->last_refresh.count, 4);
    /* a REDRAW of the same page renders nothing either */
    rd_view_show(&v, RD_SHOW_REDRAW);
    CHECK_EQ_INT(v.renders, r0 + 1);
    CHECK_EQ_INT(fb->last_refresh.mode, KINDLE_REFRESH_GC16);
    close_view(&v, fb);
}

/* A turn right after another waits for the previous page update; a turn
 * long after it (or any non-turn refresh) does not. */
static void test_turn_waits_for_previous_update(void)
{
    rd_view_t v;
    kindle_fb_t *fb = open_view(&v, "small.epub", 1);
    CHECK(fb != NULL);
    if (!fb)
        return;
    uint32_t open_marker = fb->last_refresh.marker;
    CHECK(open_marker != 0);
    CHECK_EQ_INT(v.page_marker, open_marker);
    int w0 = fb->last_refresh.wait_count;
    rd_view_idle(&v);
    rd_view_turn(&v, +1); /* the opening GC16 may still run: waited for */
    CHECK_EQ_INT(fb->last_refresh.wait_count, w0 + 1);
    CHECK_EQ_INT(fb->last_refresh.waited_marker, open_marker);
    uint32_t m1 = fb->last_refresh.marker;
    CHECK_EQ_INT(v.page_marker, m1);
    rd_view_turn(&v, +1); /* fast second turn */
    CHECK_EQ_INT(fb->last_refresh.wait_count, w0 + 2);
    CHECK_EQ_INT(fb->last_refresh.waited_marker, m1);
    /* a slow turn: the previous update is long done, no wait at all */
    usleep((RD_TURN_WAIT_MS + 50) * 1000);
    rd_view_turn(&v, -1);
    CHECK_EQ_INT(fb->last_refresh.wait_count, w0 + 2);
    /* a jump never waits */
    rd_view_jump(&v, (rd_loc_t){0, 0});
    CHECK_EQ_INT(fb->last_refresh.wait_count, w0 + 2);
    /* an edge no-op neither waits nor refreshes */
    int c = fb->last_refresh.count;
    rd_view_turn(&v, -1);
    CHECK_EQ_INT(fb->last_refresh.wait_count, w0 + 2);
    CHECK_EQ_INT(fb->last_refresh.count, c);
    close_view(&v, fb);
}

/* Coalesced turns: one render of the target, one refresh. */
static void test_turn_by(void)
{
    rd_view_t v;
    kindle_fb_t *fb = open_view(&v, "long.epub", 1);
    CHECK(fb != NULL);
    if (!fb)
        return;
    int n0 = rd_doc_chapter_pages(v.doc, 0);
    CHECK(n0 > 8);
    int c = fb->last_refresh.count, r = v.renders;
    rd_view_turn_by(&v, +4);
    CHECK(loc_eq(v.loc, 0, 4));
    CHECK_EQ_INT(fb->last_refresh.count, c + 1);
    CHECK_EQ_INT(v.renders, r + 1);
    CHECK_EQ_INT(fb->last_refresh.mode, RD_TURN_MODE_DEFAULT);
    /* the screen is page 4 */
    uint8_t *px = malloc((size_t)W * H);
    CHECK(px != NULL);
    if (px) {
        rd_doc_render(v.doc, (rd_loc_t){0, 4}, px, W, H);
        int diff = 0;
        for (int y = 0; y < H - RD_MARK_BOTTOM; y++)
            for (int x = 0; x < W; x++)
                if (kindle_fb_get_pixel(fb, x, y) != px[y * W + x])
                    diff++;
        CHECK_EQ_INT(diff, 0);
        free(px);
    }
    rd_pos_t p;
    CHECK_EQ_INT(rd_pos_load(&v.key, &p), 0);
    CHECK_EQ_INT(p.page, 4);
    c = fb->last_refresh.count;
    rd_view_turn_by(&v, -3);
    CHECK(loc_eq(v.loc, 0, 1));
    CHECK_EQ_INT(fb->last_refresh.count, c + 1);
    /* past the start: stops at the first page, one refresh */
    c = fb->last_refresh.count;
    rd_view_turn_by(&v, -5);
    CHECK(loc_eq(v.loc, 0, 0));
    CHECK_EQ_INT(fb->last_refresh.count, c + 1);
    /* at the start: nothing */
    c = fb->last_refresh.count;
    rd_view_turn_by(&v, -2);
    rd_view_turn_by(&v, 0);
    CHECK(loc_eq(v.loc, 0, 0));
    CHECK_EQ_INT(fb->last_refresh.count, c);
    /* across a chapter boundary forward: a chapter start (GC16) */
    rd_view_jump(&v, (rd_loc_t){0, n0 - 2});
    rd_view_turn_by(&v, +2);
    CHECK(loc_eq(v.loc, 1, 0));
    CHECK_EQ_INT(fb->last_refresh.mode, KINDLE_REFRESH_GC16);
    close_view(&v, fb);
}

static char logbuf[65536];
static void capture_start(void);
static void capture_end(char *buf, size_t n);

static kindle_event_t tap_ev(int x, int y)
{
    kindle_event_t ev;
    memset(&ev, 0, sizeof ev);
    ev.type = KINDLE_EVENT_TAP;
    ev.tap.x = x;
    ev.tap.y = y;
    return ev;
}

/* The book's own contents page: a tap on an internal link jumps to its
 * target like a Contents entry (GC16, saved); the link wins over the tap
 * zones; an external link and taps elsewhere behave as before. */
static void test_link_tap(void)
{
    rd_view_t v;
    kindle_fb_t *fb = open_view(&v, "links.epub", 1);
    CHECK(fb != NULL);
    if (!fb)
        return;
    rd_view_idle(&v); /* prerender + the page's links */
    CHECK(v.links_valid && loc_eq(v.links_loc, 0, 0));
    CHECK_EQ_INT(v.links.n, 3);
    int deep = -1, two = -1, none = -1;
    for (int i = 0; i < v.links.n; i++) {
        if (strstr(v.links.v[i].uri, "#deep"))
            deep = i;
        else if (strstr(v.links.v[i].uri, "#no-such-note"))
            none = i;
        else
            two = i;
    }
    CHECK(deep >= 0 && two >= 0 && none >= 0);
    if (deep < 0 || two < 0 || none < 0) {
        close_view(&v, fb);
        return;
    }
    rd_link_t a = v.links.v[deep], b = v.links.v[two];
    int ax = (a.x0 + a.x1) / 2, ay = (a.y0 + a.y1) / 2;
    CHECK(ax < W / 3); /* in the "previous page" zone: the link wins */
    kindle_event_t ev = tap_ev(ax, ay);
    CHECK_EQ_INT(rd_view_page_action(&v, &ev), RD_ACT_LINK);

    /* an external link (third line) is not a link: normal tap (prev, edge) */
    int line = b.y0 - a.y0;
    int c = fb->last_refresh.count;
    ev = tap_ev(a.x0 + 10, (b.y0 + b.y1) / 2 + line);
    CHECK_EQ_INT(rd_view_page_action(&v, &ev), RD_ACT_PREV);
    CHECK_EQ_INT(rd_view_event(&v, &ev), RD_VIEW_CONTINUE);
    CHECK(loc_eq(v.loc, 0, 0));
    CHECK_EQ_INT(fb->last_refresh.count, c);

    /* a link that does not resolve (missing #fragment) is not claimed: a
     * tap on its right end (right third) turns the page, once resolved and
     * cached; the left end is the "previous" zone (edge: nothing) */
    rd_link_t n = v.links.v[none];
    CHECK(n.x1 > 2 * W / 3 + 10);
    int ny = (n.y0 + n.y1) / 2;
    capture_start();
    ev = tap_ev(n.x1 - 5, ny);
    CHECK_EQ_INT(rd_view_page_action(&v, &ev), RD_ACT_NEXT);
    capture_end(logbuf, sizeof logbuf);
    CHECK(strstr(logbuf, "link: ") != NULL && strstr(logbuf, "#no-such-note unresolved") != NULL);
    CHECK_EQ_INT(v.links.v[none].resolved, -1);
    CHECK_EQ_INT(rd_view_follow_link(&v, n.x1 - 5, ny), -1);
    CHECK(loc_eq(v.loc, 0, 0));
    ev = tap_ev(n.x0 + 5, ny);
    CHECK_EQ_INT(rd_view_page_action(&v, &ev), RD_ACT_PREV);
    ev = tap_ev(n.x1 - 5, ny);
    capture_start();
    CHECK_EQ_INT(rd_view_event(&v, &ev), RD_VIEW_CONTINUE);
    capture_end(logbuf, sizeof logbuf);
    CHECK(loc_eq(v.loc, 0, 1));
    CHECK(strstr(logbuf, "unresolved") == NULL); /* cached: not resolved again */
    rd_view_jump(&v, (rd_loc_t){0, 0});

    /* the deep link: slop just right of its rectangle */
    rd_loc_t want;
    CHECK_EQ_INT(rd_doc_link_resolve(v.doc, a.uri, &want), 0);
    CHECK(want.chapter == 2 && want.page >= 1);
    capture_start();
    ev = tap_ev(a.x1 + RD_LINK_SLOP - 3, ay);
    CHECK_EQ_INT(rd_view_event(&v, &ev), RD_VIEW_CONTINUE);
    capture_end(logbuf, sizeof logbuf);
    CHECK(loc_eq(v.loc, want.chapter, want.page));
    CHECK_EQ_INT(v.mode, RD_MODE_PAGE);
    CHECK_EQ_INT(fb->last_refresh.mode, KINDLE_REFRESH_GC16);
    CHECK_EQ_INT(fb->last_refresh.full, 1);
    char exp[64];
    snprintf(exp, sizeof exp, "#deep -> %d/%d\n", want.chapter, want.page);
    CHECK(strstr(logbuf, "link: ") != NULL && strstr(logbuf, exp) != NULL);
    rd_pos_t p;
    CHECK_EQ_INT(rd_pos_load(&v.key, &p), 0);
    CHECK(p.chapter == want.chapter && p.page == want.page);

    /* elsewhere on a page: taps still turn */
    ev = tap_ev(700, 800);
    CHECK_EQ_INT(rd_view_page_action(&v, &ev), RD_ACT_NEXT);
    rd_view_event(&v, &ev);
    CHECK(loc_eq(v.loc, want.chapter, want.page + 1));
    /* back on the contents page, "Part Two" -> chapter 1 page 0 */
    rd_view_jump(&v, (rd_loc_t){0, 0});
    ev = tap_ev((b.x0 + b.x1) / 2, (b.y0 + b.y1) / 2);
    rd_view_event(&v, &ev);
    CHECK(loc_eq(v.loc, 1, 0));
    /* a tap on a page without links: a turn (back to chapter 0's last page) */
    ev = tap_ev(ax, ay);
    CHECK_EQ_INT(rd_view_page_action(&v, &ev), RD_ACT_PREV);
    CHECK(loc_eq(v.links_loc, 1, 0) && v.links.n == 0); /* loaded for this page */
    rd_view_event(&v, &ev);
    CHECK(loc_eq(v.loc, 0, rd_doc_chapter_pages(v.doc, 0) - 1));
    rd_view_jump(&v, (rd_loc_t){0, 0});
    /* the menu still opens from the centre cell of the contents page */
    ev = tap_ev(W / 2, H / 2);
    CHECK_EQ_INT(rd_view_page_action(&v, &ev), RD_ACT_MENU);
    close_view(&v, fb);
}

/* A PDF's link annotation works the same way. */
static void test_link_tap_pdf(void)
{
    rd_view_t v;
    kindle_fb_t *fb = open_view(&v, "doc.pdf", 1);
    CHECK(fb != NULL);
    if (!fb)
        return;
    CHECK(loc_eq(v.loc, 0, 0));
    rd_view_idle(&v);
    CHECK_EQ_INT(v.links.n, 1);
    if (v.links.n == 1) {
        rd_link_t a = v.links.v[0];
        kindle_event_t ev = tap_ev((a.x0 + a.x1) / 2, (a.y0 + a.y1) / 2);
        rd_view_event(&v, &ev);
        CHECK(loc_eq(v.loc, 0, 2));
        CHECK_EQ_INT(fb->last_refresh.mode, KINDLE_REFRESH_GC16);
    }
    close_view(&v, fb);
}

static void test_progress_mark(void)
{
    rd_view_t v;
    kindle_fb_t *fb = open_view(&v, "small.epub", 1);
    CHECK(fb != NULL);
    if (!fb)
        return;
    const int y = H - RD_MARK_BOTTOM;
    /* inside the bottom margin, below the text, clear of the bezel */
    CHECK(y >= H - RD_MARGIN_BOTTOM + 16 && y + RD_MARK_H <= H - 16);
    CHECK(RD_MARK_H == 3 && RD_MARK_GRAY > KINDLE_GRAY(7) && RD_MARK_GRAY < KINDLE_GRAY(11));
    CHECK(rd_view_progress(&v) == 0.0);
    CHECK_EQ_INT(count_gray(fb, 0, y, W, y + RD_MARK_H, 0, 254), 0);
    rd_view_turn(&v, +1);
    double f = rd_view_progress(&v);
    CHECK(f > 0 && f < 0.5);
    int len = rd_progress_mark_len(f, W);
    CHECK(len > 0);
    kindle_rect_t r = rd_progress_mark_rect(f, W, H);
    CHECK(r.x == 0 && r.y == y && r.w == len && r.h == RD_MARK_H);
    CHECK_EQ_INT(count_gray(fb, 0, y, len, y + RD_MARK_H, RD_MARK_GRAY, RD_MARK_GRAY),
                 len * RD_MARK_H);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, len, y), KINDLE_WHITE);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 0, y - 1), KINDLE_WHITE);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 0, y + RD_MARK_H), KINDLE_WHITE);
    /* nothing else in the rows below the text */
    CHECK_EQ_INT(count_gray(fb, 0, H - RD_MARGIN_BOTTOM + 8, W, H, 0, 254), len * RD_MARK_H);
    /* the menu covers the mark; closing it puts the mark back */
    rd_view_menu_open(&v);
    rd_view_menu_close(&v);
    CHECK_EQ_INT(count_gray(fb, 0, y, len, y + RD_MARK_H, RD_MARK_GRAY, RD_MARK_GRAY),
                 len * RD_MARK_H);
    CHECK_EQ_INT(count_gray(fb, 0, H - RD_MARGIN_BOTTOM + 8, W, H, 0, 254), len * RD_MARK_H);
    /* the book's last page: 100%, the mark full width */
    int last = rd_doc_chapters(v.doc) - 1;
    rd_view_jump(&v, (rd_loc_t){last, rd_doc_chapter_pages(v.doc, last) - 1});
    CHECK(rd_view_progress(&v) == 1.0);
    CHECK_EQ_INT(count_gray(fb, 0, y, W, y + RD_MARK_H, RD_MARK_GRAY, RD_MARK_GRAY), W * RD_MARK_H);
    char pos[128];
    rd_view_position(&v, pos, sizeof pos);
    CHECK(strstr(pos, "\xc2\xb7 100%") != NULL);
    close_view(&v, fb);
}

static void test_edges_no_refresh(void)
{
    rd_view_t v;
    kindle_fb_t *fb = open_view(&v, "small.epub", 1);
    CHECK(fb != NULL);
    if (!fb)
        return;
    int c = fb->last_refresh.count;
    rd_view_turn(&v, -1);
    CHECK(loc_eq(v.loc, 0, 0));
    CHECK_EQ_INT(fb->last_refresh.count, c);
    /* walk to the end; the empty chapter 1 is stepped over and chapter 2
     * page 0 is a chapter start (GC16) */
    int saw_ch2_start = 0;
    for (int i = 0; i < 200; i++) {
        rd_loc_t before = v.loc;
        int cnt = fb->last_refresh.count;
        rd_view_turn(&v, +1);
        if (loc_eq(v.loc, before.chapter, before.page)) {
            CHECK_EQ_INT(fb->last_refresh.count, cnt);
            break;
        }
        CHECK_EQ_INT(fb->last_refresh.count, cnt + 1);
        if (loc_eq(v.loc, 2, 0)) {
            saw_ch2_start = 1;
            CHECK_EQ_INT(fb->last_refresh.mode, KINDLE_REFRESH_GC16);
        }
    }
    CHECK(saw_ch2_start);
    CHECK_EQ_INT(v.loc.chapter, 2);
    CHECK_EQ_INT(v.loc.page, rd_doc_chapter_pages(v.doc, 2) - 1);
    c = fb->last_refresh.count;
    rd_view_turn(&v, +1);
    CHECK_EQ_INT(fb->last_refresh.count, c);
    CHECK(rd_view_progress(&v) > 0.9);
    close_view(&v, fb);
}

static void test_restore_position(void)
{
    rd_view_t v;
    kindle_fb_t *fb = open_view(&v, "small.epub", 1);
    CHECK(fb != NULL);
    if (!fb)
        return;
    rd_key_t key = v.key;
    int n0 = rd_doc_chapter_pages(v.doc, 0);
    close_view(&v, fb);

    rd_pos_t p = {0, 2, rd_chfrac(2, n0), RD_SIZE_DEFAULT, RD_FACE_LITERATA, RD_LAYOUT_VERSION};
    CHECK_EQ_INT(rd_pos_save(&key, &p), 0);
    fb = open_view(&v, "small.epub", 0);
    CHECK(fb != NULL);
    if (!fb)
        return;
    CHECK(loc_eq(v.loc, 0, 2));
    close_view(&v, fb);

    /* other layout version: page from chfrac (mid-page 1: rd_chfrac floors,
     * and resolving floors again) */
    p.page = 0;
    p.layout = RD_LAYOUT_VERSION + 7;
    p.chfrac = (rd_chfrac(1, n0) + rd_chfrac(2, n0)) / 2;
    CHECK_EQ_INT(rd_pos_save(&key, &p), 0);
    fb = open_view(&v, "small.epub", 0);
    CHECK(fb != NULL);
    if (!fb)
        return;
    CHECK(loc_eq(v.loc, 0, 1));
    close_view(&v, fb);

    /* chapter out of range: the start */
    p.chapter = 99;
    p.layout = RD_LAYOUT_VERSION;
    CHECK_EQ_INT(rd_pos_save(&key, &p), 0);
    fb = open_view(&v, "small.epub", 0);
    CHECK(fb != NULL);
    if (!fb)
        return;
    CHECK(loc_eq(v.loc, 0, 0));
    close_view(&v, fb);
}

static void test_fixed_layout(void)
{
    rd_view_t v;
    kindle_fb_t *fb = open_view(&v, "doc.pdf", 1);
    CHECK(fb != NULL);
    if (!fb)
        return;
    CHECK(loc_eq(v.loc, 0, 0));
    rd_view_turn(&v, +1);
    CHECK(loc_eq(v.loc, 0, 1));
    /* fixed layout: every turn is GC16 */
    CHECK_EQ_INT(fb->last_refresh.mode, KINDLE_REFRESH_GC16);
    CHECK_EQ_INT(fb->last_refresh.full, 1);
    close_view(&v, fb);
}

static void test_broken_page_placeholder(void)
{
    rd_view_t v;
    kindle_fb_t *fb = open_view(&v, "brokenpage.cbz", 1);
    CHECK(fb != NULL);
    if (!fb)
        return;
    rd_view_turn(&v, +1);
    CHECK(loc_eq(v.loc, 0, 1));
    CHECK_EQ_INT(fb->last_refresh.count, 2);
    /* gray text around the middle, nothing else */
    int text = count_gray(fb, 0, H / 2 - 40, W, H / 2 + 40, 0, 254);
    CHECK(text > 200);
    CHECK_EQ_INT(count_gray(fb, 0, 0, W, H / 2 - 40, 0, 254), 0);
    CHECK_EQ_INT(count_gray(fb, 0, H / 2 + 40, W, H - RD_MARK_BOTTOM, 0, 254), 0);
    CHECK(count_gray(fb, 0, H / 2 - 40, W, H / 2 + 40, 0, KINDLE_GRAY(4) - 1) == 0);
    CHECK(count_gray(fb, 0, H / 2 - 40, W, H / 2 + 40, KINDLE_GRAY(4), KINDLE_GRAY(4)) > 20);
    close_view(&v, fb);
}

static char logbuf[65536]; /* stdout of test_blank_page_skip */

static void test_blank_page_skip(void)
{
    char logpath[] = "/tmp/rd-view-log.XXXXXX";
    int lfd = mkstemp(logpath);
    CHECK(lfd >= 0);
    if (lfd < 0)
        return;
    fflush(stdout);
    int saved = dup(1);
    dup2(lfd, 1);
    setenv("KINDLING_DEBUG", "1", 1);

    rd_view_t v;
    kindle_fb_t *fb = open_view(&v, "pagebreak.epub", 1);
    int ok = fb != NULL;
    int n0 = 0, opened_c = -1, opened_p = -1, landed_c = -1, landed_p = -1;
    int back_c = -1, back_p = -1, blank00 = 0, blank10 = 0;
    if (ok) {
        n0 = rd_doc_chapter_pages(v.doc, 0);
        opened_c = v.loc.chapter;
        opened_p = v.loc.page;
        /* walk to the last page of chapter 0 */
        while (v.loc.chapter == 0 && v.loc.page < n0 - 1)
            rd_view_turn(&v, +1);
        rd_view_turn(&v, +1);
        landed_c = v.loc.chapter;
        landed_p = v.loc.page;
        rd_view_turn(&v, -1);
        back_c = v.loc.chapter;
        back_p = v.loc.page;
        /* the skipped pages really are white */
        uint8_t *px = malloc((size_t)W * H);
        if (px) {
            rd_doc_render(v.doc, (rd_loc_t){0, 0}, px, W, H);
            blank00 = 1;
            for (size_t i = 0; i < (size_t)W * H; i++)
                if (px[i] != 255)
                    blank00 = 0;
            rd_doc_render(v.doc, (rd_loc_t){1, 0}, px, W, H);
            blank10 = 1;
            for (size_t i = 0; i < (size_t)W * H; i++)
                if (px[i] != 255)
                    blank10 = 0;
            free(px);
        }
        close_view(&v, fb);
    }
    fflush(stdout);
    dup2(saved, 1);
    close(saved);
    unsetenv("KINDLING_DEBUG");
    ssize_t r = pread(lfd, logbuf, sizeof logbuf - 1, 0);
    logbuf[r > 0 ? r : 0] = 0;
    close(lfd);
    unlink(logpath);

    CHECK(ok);
    CHECK(blank00);
    CHECK(blank10);
    CHECK(n0 >= 3);
    CHECK_EQ_INT(opened_c, 0); /* the open skips chapter 0's blank first page */
    CHECK_EQ_INT(opened_p, 1);
    CHECK_EQ_INT(landed_c, 1); /* first inked page of chapter 1 */
    CHECK_EQ_INT(landed_p, 1);
    CHECK_EQ_INT(back_c, 0);   /* prev goes back over the blank page */
    CHECK_EQ_INT(back_p, n0 - 1);
    CHECK(strstr(logbuf, "skip blank: 0/0\n") != NULL);
    CHECK(strstr(logbuf, "skip blank: 1/0\n") != NULL);
    CHECK(strstr(logbuf, "open at 0/1\n") != NULL);
    CHECK(strstr(logbuf, "page: 1/1\n") != NULL);
    CHECK(strstr(logbuf, "refresh: GC16 full=1\n") != NULL);
    CHECK(strstr(logbuf, "page: 1/0\n") == NULL);
}

/* blanks.epub: chapter 1 is a single blank page, chapter 2 opens with three
 * blank pages (2/0..2/2) before its text (2/3). */
static void test_blank_skip_limits(void)
{
    rd_view_t v;
    kindle_fb_t *fb = open_view(&v, "blanks.epub", 1);
    CHECK(fb != NULL);
    if (!fb)
        return;
    CHECK_EQ_INT(rd_doc_chapter_pages(v.doc, 1), 1);
    CHECK(rd_doc_chapter_pages(v.doc, 2) >= 4);
    CHECK(loc_eq(v.loc, 0, 0));
    /* a jump onto the only page of a chapter shows it, blank or not */
    rd_view_jump(&v, (rd_loc_t){1, 0});
    CHECK(loc_eq(v.loc, 1, 0));
    CHECK_EQ_INT(count_gray(fb, 0, 0, W, H - RD_MARK_BOTTOM, 0, 254), 0);
    /* a jump onto three blank pages skips two (the target included) */
    rd_view_jump(&v, (rd_loc_t){2, 0});
    CHECK(loc_eq(v.loc, 2, 2));
    /* turns: the one-page chapter is not skipped either */
    int n0 = rd_doc_chapter_pages(v.doc, 0);
    rd_view_jump(&v, (rd_loc_t){0, n0 - 1});
    rd_view_turn(&v, +1);
    CHECK(loc_eq(v.loc, 1, 0));
    rd_view_turn(&v, +1); /* 2/0 and 2/1 skipped, the third blank shown */
    CHECK(loc_eq(v.loc, 2, 2));
    rd_view_turn(&v, +1);
    CHECK(loc_eq(v.loc, 2, 3));
    CHECK(count_gray(fb, 0, 0, W, H - RD_MARK_BOTTOM, 0, 127) > 1000);
    rd_view_turn(&v, -1); /* 2/2 and 2/1 skipped, 2/0 shown */
    CHECK(loc_eq(v.loc, 2, 0));
    rd_key_t key = v.key;
    close_view(&v, fb);

    /* restore onto 2/0 is a jump: two skips at most */
    rd_pos_t p = {2, 0, 0, RD_SIZE_DEFAULT, RD_FACE_LITERATA, RD_LAYOUT_VERSION};
    CHECK_EQ_INT(rd_pos_save(&key, &p), 0);
    fb = open_view(&v, "blanks.epub", 0);
    CHECK(fb != NULL);
    if (!fb)
        return;
    CHECK(loc_eq(v.loc, 2, 2));
    close_view(&v, fb);
}

/* close zeroes the view; a reopen (another size, as Task 9 does) starts with
 * no stale slot, blank cache or prerender flag. */
static void test_close_reopen_clean(void)
{
    rd_view_t v;
    kindle_fb_t *fb = open_view(&v, "pagebreak.epub", 1);
    CHECK(fb != NULL);
    if (!fb)
        return;
    rd_view_idle(&v);
    rd_view_turn(&v, +1);
    rd_view_idle(&v);
    CHECK(v.nblank > 0); /* 0/0 */
    CHECK(v.next.valid);
    rd_view_close(&v);
    CHECK(v.doc == NULL);
    CHECK(!v.cur.valid && !v.next.valid && v.cur.px == NULL && v.next.px == NULL);
    CHECK_EQ_INT(v.nblank, 0);
    CHECK_EQ_INT(v.prerendered, 0);
    CHECK_EQ_INT(v.renders, 0);
    CHECK(v.fonts.ui == NULL);

    rd_settings_t set = {RD_SIZE_DEFAULT + 2, RD_FACE_LITERATA, -1};
    CHECK_EQ_INT(rd_settings_save(&set), 0);
    CHECK_EQ_INT(rd_ui_fonts_load(&v.fonts), 0);
    char err[256] = "";
    CHECK_EQ_INT(rd_view_open(&v, fb, fix("pagebreak.epub"), err, sizeof err), 0);
    if (!v.doc) {
        rd_ui_fonts_free(&v.fonts);
        kindle_fb_close(fb);
        return;
    }
    CHECK_EQ_INT(v.set.size_idx, RD_SIZE_DEFAULT + 2);
    CHECK(rd_view_idle_pending(&v));
    /* the screen is a fresh render of loc at the new size */
    uint8_t *px = malloc((size_t)W * H);
    CHECK(px != NULL);
    if (px) {
        rd_doc_render(v.doc, v.loc, px, W, H);
        int diff = 0;
        for (int y = 0; y < H - RD_MARK_BOTTOM; y++)
            for (int x = 0; x < W; x++)
                if (kindle_fb_get_pixel(fb, x, y) != px[y * W + x])
                    diff++;
        CHECK_EQ_INT(diff, 0);
        free(px);
    }
    int r0 = v.renders;
    rd_view_turn(&v, +1); /* nothing prerendered at this size: renders */
    CHECK(v.renders > r0);
    close_view(&v, fb);
    set.size_idx = RD_SIZE_DEFAULT;
    rd_settings_save(&set);
}

/* Without a UI font a failed page is plain white (no stale pixels). */
static void test_placeholder_without_font(void)
{
    rd_view_t v;
    fresh_storage();
    memset(&v, 0, sizeof v);
    kindle_fb_t *fb = kindle_fb_open_mem(W, H, 0, NULL);
    char err[256] = "";
    CHECK_EQ_INT(rd_view_open(&v, fb, fix("brokenpage.cbz"), err, sizeof err), 0);
    if (!v.doc) {
        kindle_fb_close(fb);
        return;
    }
    CHECK(count_gray(fb, 0, 0, W, H - RD_MARK_BOTTOM, 0, 127) > 1000); /* page 1 */
    rd_view_turn(&v, +1);
    CHECK(loc_eq(v.loc, 0, 1));
    CHECK_EQ_INT(count_gray(fb, 0, 0, W, H - RD_MARK_BOTTOM, 0, 254), 0);
    close_view(&v, fb);
}

static void test_open_errors(void)
{
    rd_view_t v;
    memset(&v, 0, sizeof v);
    fresh_storage();
    kindle_fb_t *fb = kindle_fb_open_mem(W, H, 0, NULL);
    char err[256] = "";
    CHECK_EQ_INT(rd_view_open(&v, fb, fix("broken.epub"), err, sizeof err), -1);
    CHECK(err[0] != 0);
    CHECK_EQ_INT(fb->last_refresh.count, 0);
    CHECK(v.doc == NULL);
    kindle_fb_close(fb);
}

/* ---- menu + contents (Task 9) ---- */

/* Debug log capture: stdout into a temp file while on. */
static int cap_saved = -1;
static char cap_path[64];

static void capture_start(void)
{
    snprintf(cap_path, sizeof cap_path, "/tmp/rd-view-cap.XXXXXX");
    int fd = mkstemp(cap_path);
    if (fd < 0) {
        perror("mkstemp");
        exit(1);
    }
    fflush(stdout);
    cap_saved = dup(1);
    dup2(fd, 1);
    close(fd);
    setenv("KINDLING_DEBUG", "1", 1);
}

/* Stop capturing; the log goes into buf. */
static void capture_end(char *buf, size_t n)
{
    fflush(stdout);
    dup2(cap_saved, 1);
    close(cap_saved);
    unsetenv("KINDLING_DEBUG");
    buf[0] = 0;
    FILE *f = fopen(cap_path, "r");
    if (f) {
        size_t r = fread(buf, 1, n - 1, f);
        buf[r] = 0;
        fclose(f);
    }
    unlink(cap_path);
}

static uint8_t *snap(kindle_fb_t *fb)
{
    uint8_t *p = malloc((size_t)W * H);
    if (!p)
        exit(1);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            p[(size_t)y * W + x] = kindle_fb_get_pixel(fb, x, y);
    return p;
}

/* Pixels of fb differing from s inside r. */
static int diff_in(kindle_fb_t *fb, const uint8_t *s, kindle_rect_t r)
{
    int n = 0;
    for (int y = r.y; y < r.y + r.h; y++)
        for (int x = r.x; x < r.x + r.w; x++)
            n += kindle_fb_get_pixel(fb, x, y) != s[(size_t)y * W + x];
    return n;
}

static int rect_eq(kindle_rect_t a, kindle_rect_t b)
{
    return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h;
}

static rd_view_result_t tap(rd_view_t *v, int x, int y)
{
    kindle_event_t ev = {.type = KINDLE_EVENT_TAP};
    ev.tap.x = x;
    ev.tap.y = y;
    return rd_view_event(v, &ev);
}

static rd_view_result_t swipe(rd_view_t *v, kindle_swipe_dir_t dir)
{
    kindle_event_t ev = {.type = KINDLE_EVENT_SWIPE};
    ev.swipe.dir = dir;
    ev.swipe.x1 = 600;
    ev.swipe.x2 = 200;
    ev.swipe.y1 = ev.swipe.y2 = 500;
    return rd_view_event(v, &ev);
}

static char menulog[8192];

static void test_menu_open_close_restores(void)
{
    rd_view_t v;
    kindle_fb_t *fb = open_view(&v, "small.epub", 1);
    CHECK(fb != NULL);
    if (!fb)
        return;
    rd_view_turn(&v, +1);
    uint8_t *before = snap(fb);
    int count = fb->last_refresh.count, renders = v.renders;
    int waits = fb->last_refresh.wait_count; /* the menu never waits */
    rd_menu_layout_t m;
    rd_menu_layout(W, H, 1, 1, &m);

    capture_start();
    CHECK_EQ_INT(tap(&v, 379, 512), RD_VIEW_CONTINUE); /* centre: menu */
    capture_end(menulog, sizeof menulog);
    CHECK_EQ_INT(v.mode, RD_MODE_MENU);
    CHECK_EQ_INT(fb->last_refresh.count, count + 2);
    CHECK_EQ_INT(fb->last_refresh.mode, KINDLE_REFRESH_DU);
    CHECK_EQ_INT(fb->last_refresh.full, 0);
    CHECK(rect_eq(fb->last_refresh.region, m.sheet));
    CHECK_EQ_INT(fb->last_refresh.wait_count, waits);
    CHECK_EQ_INT(v.renders, renders);
    CHECK(strstr(menulog, "position: Chapter 1 \xc2\xb7 ") != NULL);
    /* menu drawn: bar rule black, sheet rule black, page between untouched */
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 379, 71), KINDLE_BLACK);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 379, H - 296), KINDLE_BLACK);
    CHECK(diff_in(fb, before, m.bar) > 0);
    CHECK(diff_in(fb, before, m.sheet) > 0);
    CHECK_EQ_INT(diff_in(fb, before, (kindle_rect_t){0, 72, W, H - 72 - 296}), 0);
    /* a tap on the bar between controls keeps the menu */
    CHECK_EQ_INT(tap(&v, 379, 36), RD_VIEW_CONTINUE);
    CHECK_EQ_INT(v.mode, RD_MODE_MENU);

    count = fb->last_refresh.count;
    CHECK_EQ_INT(tap(&v, 379, 500), RD_VIEW_CONTINUE); /* outside: close */
    CHECK_EQ_INT(v.mode, RD_MODE_PAGE);
    CHECK_EQ_INT(diff_in(fb, before, m.bar), 0);
    CHECK_EQ_INT(diff_in(fb, before, m.sheet), 0);
    CHECK_EQ_INT(diff_in(fb, before, kindle_fb_bounds(fb)), 0);
    CHECK_EQ_INT(fb->last_refresh.count, count + 2);
    CHECK_EQ_INT(fb->last_refresh.mode, KINDLE_REFRESH_GL16);
    CHECK_EQ_INT(fb->last_refresh.full, 0);
    CHECK(rect_eq(fb->last_refresh.region, m.sheet));
    CHECK_EQ_INT(fb->last_refresh.wait_count, waits);
    CHECK_EQ_INT(v.renders, renders);
    free(before);
    close_view(&v, fb);
}

static void test_menu_library_exits(void)
{
    rd_view_t v;
    kindle_fb_t *fb = open_view(&v, "small.epub", 1);
    CHECK(fb != NULL);
    if (!fb)
        return;
    /* a tap on Library outside the menu is a page turn, not an exit */
    CHECK_EQ_INT(tap(&v, 700, 36), RD_VIEW_CONTINUE);
    CHECK_EQ_INT(v.mode, RD_MODE_PAGE);
    rd_view_menu_open(&v);
    CHECK_EQ_INT(rd_view_menu_tap(&v, 100, 36), RD_VIEW_EXIT);
    close_view(&v, fb);
}

static void test_menu_size_change_same_chapter(void)
{
    rd_view_t v;
    kindle_fb_t *fb = open_view(&v, "long.epub", 1);
    CHECK(fb != NULL);
    if (!fb)
        return;
    int n = rd_doc_chapter_pages(v.doc, 3);
    CHECK(n > 4);
    rd_view_jump(&v, (rd_loc_t){3, n / 2});
    int frac0 = rd_chfrac(v.loc.page, n);
    rd_view_menu_open(&v);
    int count = fb->last_refresh.count;
    CHECK_EQ_INT(rd_view_menu_tap(&v, 300, 856), RD_VIEW_CONTINUE); /* A+ */
    CHECK_EQ_INT(v.mode, RD_MODE_MENU);
    CHECK_EQ_INT(v.set.size_idx, RD_SIZE_DEFAULT + 1);
    rd_settings_t s;
    rd_settings_load(&s);
    CHECK_EQ_INT(s.size_idx, RD_SIZE_DEFAULT + 1);
    CHECK_EQ_INT(v.loc.chapter, 3);
    int n1 = rd_doc_chapter_pages(v.doc, 3);
    CHECK(n1 > 0 && n1 >= n);
    int frac1 = rd_chfrac(v.loc.page, n1);
    CHECK(abs(frac1 - frac0) <= 1000000 / n1 + 1000000 / n);
    /* one full GC16 of page + menu */
    CHECK_EQ_INT(fb->last_refresh.count, count + 1);
    CHECK_EQ_INT(fb->last_refresh.mode, KINDLE_REFRESH_GC16);
    CHECK_EQ_INT(fb->last_refresh.full, 1);
    CHECK_EQ_INT(fb->last_refresh.region.h, H);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, 379, 71), KINDLE_BLACK);
    CHECK(v.fonts.ui != NULL);
    /* the bookmark carries the new size */
    rd_pos_t p;
    CHECK_EQ_INT(rd_pos_load(&v.key, &p), 0);
    CHECK_EQ_INT(p.size_idx, RD_SIZE_DEFAULT + 1);
    CHECK_EQ_INT(p.chapter, 3);

    CHECK_EQ_INT(rd_view_menu_tap(&v, 130, 856), RD_VIEW_CONTINUE); /* A- */
    CHECK_EQ_INT(v.set.size_idx, RD_SIZE_DEFAULT);
    CHECK_EQ_INT(v.loc.chapter, 3);
    CHECK(abs(rd_chfrac(v.loc.page, n) - frac0) <= 2 * (1000000 / n1 + 1000000 / n));
    close_view(&v, fb);

    /* at the end of the ladder A+ does nothing */
    rd_settings_t big = {RD_SIZE_COUNT - 1, RD_FACE_LITERATA, -1};
    CHECK_EQ_INT(rd_settings_save(&big), 0);
    fb = open_view(&v, "small.epub", 0);
    CHECK(fb != NULL);
    if (!fb)
        return;
    CHECK_EQ_INT(v.set.size_idx, RD_SIZE_COUNT - 1);
    rd_view_menu_open(&v);
    count = fb->last_refresh.count;
    int renders = v.renders;
    CHECK_EQ_INT(rd_view_menu_tap(&v, 300, 856), RD_VIEW_CONTINUE);
    CHECK_EQ_INT(v.set.size_idx, RD_SIZE_COUNT - 1);
    CHECK_EQ_INT(fb->last_refresh.count, count);
    CHECK_EQ_INT(v.renders, renders);
    CHECK_EQ_INT(v.mode, RD_MODE_MENU);
    close_view(&v, fb);
}

static void test_menu_face_change_persists(void)
{
    rd_view_t v;
    kindle_fb_t *fb = open_view(&v, "small.epub", 1);
    CHECK(fb != NULL);
    if (!fb)
        return;
    rd_view_turn(&v, +1);
    rd_view_menu_open(&v);
    CHECK_EQ_INT(rd_view_menu_tap(&v, 620, 856), RD_VIEW_CONTINUE); /* Inter */
    CHECK_EQ_INT(v.set.face, RD_FACE_INTER);
    CHECK_EQ_INT(v.loc.chapter, 0);
    CHECK_EQ_INT(v.mode, RD_MODE_MENU);
    char path[512], text[256] = "";
    snprintf(path, sizeof path, "%s/kindling/reader/settings.conf", storage);
    FILE *f = fopen(path, "r");
    CHECK(f != NULL);
    if (f) {
        size_t r = fread(text, 1, sizeof text - 1, f);
        text[r] = 0;
        fclose(f);
    }
    CHECK(strstr(text, "FACE=inter") != NULL);
    /* the same face again: nothing happens */
    int count = fb->last_refresh.count;
    CHECK_EQ_INT(rd_view_menu_tap(&v, 620, 856), RD_VIEW_CONTINUE);
    CHECK_EQ_INT(fb->last_refresh.count, count);
    close_view(&v, fb);
    /* a new view opens with Inter */
    fb = open_view(&v, "small.epub", 0);
    CHECK(fb != NULL);
    if (!fb)
        return;
    CHECK_EQ_INT(v.set.face, RD_FACE_INTER);
    close_view(&v, fb);
}

static void test_menu_fixed_layout(void)
{
    rd_view_t v;
    kindle_fb_t *fb = open_view(&v, "doc.pdf", 1);
    CHECK(fb != NULL);
    if (!fb)
        return;
    capture_start();
    rd_view_menu_open(&v);
    capture_end(menulog, sizeof menulog);
    CHECK(strstr(menulog, "position: Page 1 of 3\n") != NULL);
    rd_menu_layout_t m;
    rd_menu_layout(W, H, 0, 1, &m);
    CHECK(rect_eq(fb->last_refresh.region, m.sheet));
    /* no text controls: a tap where A- would be (above the shorter sheet) closes */
    CHECK_EQ_INT(rd_view_menu_tap(&v, 130, 800), RD_VIEW_CONTINUE);
    CHECK_EQ_INT(v.mode, RD_MODE_PAGE);
    rd_view_turn(&v, +1);
    capture_start();
    rd_view_menu_open(&v);
    capture_end(menulog, sizeof menulog);
    CHECK(strstr(menulog, "position: Page 2 of 3\n") != NULL);
    close_view(&v, fb);
}

static int read_light_file(const char *path)
{
    char buf[32] = "";
    FILE *f = fopen(path, "r");
    if (!f)
        return -2;
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    buf[n] = 0;
    fclose(f);
    return n > 1 && buf[n - 1] == '\n' ? atoi(buf) : -3;
}

/* Light −/+/bar: the control file gets the new level, only the light row is
 * redrawn (DU, no wait, no render), the level survives a restyle. */
static void test_menu_light(void)
{
    rd_view_t v;
    kindle_fb_t *fb = open_view(&v, "small.epub", 1);
    CHECK(fb != NULL);
    if (!fb)
        return;
    char fl[512], st[512];
    snprintf(fl, sizeof fl, "%s/frontlight", storage);
    snprintf(st, sizeof st, "%s/no-status", storage);
    setenv("KINDLING_FRONTLIGHT", fl, 1);
    setenv("KINDLING_STATUS", st, 1);
    FILE *f = fopen(fl, "w");
    CHECK(f != NULL);
    if (f) {
        fputs("40\n", f);
        fclose(f);
    }
    rd_view_menu_open(&v);
    CHECK_EQ_INT(v.light, 40);
    rd_menu_layout_t m = v.menu;
    uint8_t *before = snap(fb);
    int count = fb->last_refresh.count, renders = v.renders;
    int waits = fb->last_refresh.wait_count;

    capture_start();
    CHECK_EQ_INT(rd_view_menu_tap(&v, m.light_plus.x + 10, m.light_plus.y + 10),
                 RD_VIEW_CONTINUE);
    capture_end(menulog, sizeof menulog);
    CHECK(strstr(menulog, "light: 45\n") != NULL); /* 5 % steps */
    CHECK_EQ_INT(v.mode, RD_MODE_MENU);
    CHECK_EQ_INT(v.light, 45);
    CHECK_EQ_INT(read_light_file(fl), 45);
    CHECK_EQ_INT(fb->last_refresh.count, count + 1);
    CHECK_EQ_INT(fb->last_refresh.mode, KINDLE_REFRESH_DU);
    CHECK_EQ_INT(fb->last_refresh.full, 0);
    CHECK(rect_eq(fb->last_refresh.region, m.light));
    CHECK_EQ_INT(fb->last_refresh.wait_count, waits);
    CHECK_EQ_INT(v.renders, renders);
    kindle_rect_t s4 = rd_menu_light_segment(&m, 4);
    /* 45 %: segment 4 half filled */
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, s4.x + s4.w / 4, s4.y + s4.h / 2), KINDLE_BLACK);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, s4.x + s4.w * 3 / 4, s4.y + s4.h / 2), KINDLE_WHITE);
    CHECK(diff_in(fb, before, m.light) > 0);
    CHECK_EQ_INT(diff_in(fb, before, kindle_fb_bounds(fb)), diff_in(fb, before, m.light));

    /* − and a tap on the bar (left half of segment 0 -> 5 %) */
    CHECK_EQ_INT(rd_view_menu_tap(&v, m.light_minus.x + 10, m.light_minus.y + 10),
                 RD_VIEW_CONTINUE);
    CHECK_EQ_INT(read_light_file(fl), 40);
    kindle_rect_t s0 = rd_menu_light_segment(&m, 0);
    CHECK_EQ_INT(rd_view_menu_tap(&v, s0.x + 2, s0.y + 2), RD_VIEW_CONTINUE);
    CHECK_EQ_INT(read_light_file(fl), 5);
    CHECK_EQ_INT(v.light, 5);

    /* + at 100 % and − at 0 %: no write, no refresh */
    rd_view_menu_tap(&v, m.light_bar.x + m.light_bar.w - 1, m.light_bar.y + 2); /* 100 */
    CHECK_EQ_INT(read_light_file(fl), 100);
    count = fb->last_refresh.count;
    rd_view_menu_tap(&v, m.light_plus.x + 10, m.light_plus.y + 10);
    CHECK_EQ_INT(fb->last_refresh.count, count);

    /* unwritable control file: the level and the row stay */
    char bad[600];
    snprintf(bad, sizeof bad, "%s/missing/frontlight", storage);
    setenv("KINDLING_FRONTLIGHT", bad, 1);
    rd_view_menu_tap(&v, m.light_minus.x + 10, m.light_minus.y + 10);
    CHECK_EQ_INT(v.light, 100);
    CHECK_EQ_INT(fb->last_refresh.count, count);
    setenv("KINDLING_FRONTLIGHT", fl, 1);

    /* a restyle keeps the level in the redrawn menu */
    CHECK_EQ_INT(rd_view_menu_tap(&v, 300, 856), RD_VIEW_CONTINUE); /* A+ */
    CHECK_EQ_INT(v.light, 100);
    kindle_rect_t s9 = rd_menu_light_segment(&v.menu, 9);
    CHECK_EQ_INT(kindle_fb_get_pixel(fb, s9.x + s9.w / 2, s9.y + s9.h / 2), KINDLE_BLACK);

    /* the menu reads the level again when it opens */
    rd_view_menu_close(&v);
    f = fopen(st, "w");
    if (f) {
        fputs("battery=50\nfrontlight=70\n", f);
        fclose(f);
    }
    rd_view_menu_open(&v);
    CHECK_EQ_INT(v.light, 70);
    free(before);
    unsetenv("KINDLING_FRONTLIGHT");
    unsetenv("KINDLING_STATUS");
    close_view(&v, fb);
}

static void test_menu_no_contents(void)
{
    rd_view_t v;
    kindle_fb_t *fb = open_view(&v, "notoc.epub", 1);
    CHECK(fb != NULL);
    if (!fb)
        return;
    rd_view_menu_open(&v);
    CHECK_EQ_INT(rd_view_menu_tap(&v, 650, 36), RD_VIEW_CONTINUE);
    CHECK_EQ_INT(v.mode, RD_MODE_MENU);
    close_view(&v, fb);
}

static void test_contents_screen(void)
{
    rd_view_t v;
    kindle_fb_t *fb = open_view(&v, "long.epub", 1);
    CHECK(fb != NULL);
    if (!fb)
        return;
    CHECK_EQ_INT(v.toc.n, 40);
    rd_view_jump(&v, v.toc.v[12].loc);
    rd_view_menu_open(&v);
    int count = fb->last_refresh.count;
    CHECK_EQ_INT(rd_view_menu_tap(&v, 650, 36), RD_VIEW_CONTINUE);
    CHECK_EQ_INT(v.mode, RD_MODE_TOC);
    CHECK_EQ_INT(v.toc_page, 1); /* the page holding entry 12 */
    CHECK_EQ_INT(fb->last_refresh.count, count + 1);
    CHECK_EQ_INT(fb->last_refresh.mode, KINDLE_REFRESH_GC16);
    CHECK_EQ_INT(fb->last_refresh.full, 1);
    /* entry 12 = row 2, inverted */
    int y2 = RD_TOC_HEADER_H + 2 * RD_TOC_ROW_H;
    CHECK(count_gray(fb, 0, y2 + 2, W, y2 + RD_TOC_ROW_H - 2, 0, 0) > W * 40);
    CHECK_EQ_INT(count_gray(fb, 0, y2 + RD_TOC_ROW_H + 4, 40, y2 + 2 * RD_TOC_ROW_H, 0, 254), 0);

    swipe(&v, KINDLE_SWIPE_LEFT);
    CHECK_EQ_INT(v.toc_page, 2);
    tap(&v, 700, 950);
    CHECK_EQ_INT(v.toc_page, 3);
    /* last page: no "›", a "‹" */
    CHECK_EQ_INT(count_gray(fb, W - 200, H - 124, W, H - 36, 0, 127), 0);
    CHECK(count_gray(fb, 0, H - 124, 200, H - 36, 0, 127) > 0);
    count = fb->last_refresh.count;
    tap(&v, 700, 950); /* last page: no-op */
    CHECK_EQ_INT(v.toc_page, 3);
    CHECK_EQ_INT(fb->last_refresh.count, count);
    swipe(&v, KINDLE_SWIPE_RIGHT);
    tap(&v, 100, 950);
    CHECK_EQ_INT(v.toc_page, 1);
    CHECK_EQ_INT(fb->last_refresh.mode, KINDLE_REFRESH_GC16);
    tap(&v, 379, 72 + 3 * 80 + 40); /* row 3: entry 13 */
    CHECK_EQ_INT(v.mode, RD_MODE_PAGE);
    CHECK_EQ_INT(v.loc.chapter, v.toc.v[13].loc.chapter);
    CHECK_EQ_INT(fb->last_refresh.mode, KINDLE_REFRESH_GC16);
    CHECK_EQ_INT(fb->last_refresh.full, 1);

    /* Back returns to the page with a GC16 */
    rd_loc_t at = v.loc;
    rd_view_menu_open(&v);
    rd_view_menu_tap(&v, 650, 36);
    CHECK_EQ_INT(v.toc_page, 1);
    count = fb->last_refresh.count;
    CHECK_EQ_INT(tap(&v, 100, 36), RD_VIEW_CONTINUE);
    CHECK_EQ_INT(v.mode, RD_MODE_PAGE);
    CHECK(loc_eq(v.loc, at.chapter, at.page));
    CHECK_EQ_INT(fb->last_refresh.count, count + 1);
    CHECK_EQ_INT(fb->last_refresh.mode, KINDLE_REFRESH_GC16);
    close_view(&v, fb);
}

/* Gutenberg-style outline: picking an entry resolves its #fragment. */
static void test_contents_fragment(void)
{
    rd_view_t v;
    kindle_fb_t *fb = open_view(&v, "anchors.epub", 1);
    CHECK(fb != NULL);
    if (!fb)
        return;
    int deep = -1;
    for (int i = 0; i < v.toc.n; i++)
        if (v.toc.v[i].uri && strstr(v.toc.v[i].uri, "#deep"))
            deep = i;
    CHECK(deep >= 0 && deep < RD_TOC_PER_PAGE);
    if (deep >= 0 && deep < RD_TOC_PER_PAGE) {
        rd_view_menu_open(&v);
        rd_view_menu_tap(&v, 650, 36);
        tap(&v, 379, 72 + deep * 80 + 40);
        CHECK_EQ_INT(v.mode, RD_MODE_PAGE);
        CHECK_EQ_INT(v.loc.chapter, v.toc.v[deep].loc.chapter);
        CHECK(v.loc.page > 0);
    }
    close_view(&v, fb);
}

/* Index of the entry titled t, -1. */
static int toc_find(const rd_view_t *v, const char *t)
{
    for (int i = 0; i < v->toc.n; i++)
        if (strcmp(v->toc.v[i].title, t) == 0)
            return i;
    return -1;
}

/* Rows of the contents page on screen that are inverted (black). */
static int inverted_row(kindle_fb_t *fb)
{
    for (int i = 0; i < RD_TOC_PER_PAGE; i++) {
        int y = RD_TOC_HEADER_H + i * RD_TOC_ROW_H;
        /* the current entry's black pill: left of the text, mid-row */
        if (kindle_fb_get_pixel(fb, 48, y + RD_TOC_ROW_H / 2) == KINDLE_BLACK)
            return i;
    }
    return -1;
}

static void open_contents(rd_view_t *v)
{
    rd_view_menu_open(v);
    rd_view_menu_tap(v, 650, 36);
}

/* "position: Chapter N · " logged by a menu open: N, or -1. */
static int menu_chapter_no(rd_view_t *v)
{
    capture_start();
    rd_view_menu_open(v);
    capture_end(menulog, sizeof menulog);
    rd_view_menu_close(v);
    const char *p = strstr(menulog, "position: Chapter ");
    return p ? atoi(p + strlen("position: Chapter ")) : -1;
}

static void test_contents_current_anchors(void)
{
    rd_view_t v;
    kindle_fb_t *fb = open_view(&v, "anchors.epub", 1);
    CHECK(fb != NULL);
    if (!fb)
        return;
    int two = toc_find(&v, "Two"), deep = toc_find(&v, "Deep");
    CHECK(two >= 0 && deep >= 0);
    if (two < 0 || deep < 0) {
        close_view(&v, fb);
        return;
    }
    /* listed locs tie at the file start */
    CHECK(loc_eq(v.toc.v[deep].loc, v.toc.v[two].loc.chapter, v.toc.v[two].loc.page));
    CHECK_EQ_INT(rd_view_toc_current(&v), toc_find(&v, "One"));
    /* only the current chapter's entries get resolved */
    CHECK_EQ_INT(v.toc_resolved[two], 0);
    CHECK_EQ_INT(v.toc_resolved[deep], 0);

    rd_view_jump(&v, (rd_loc_t){1, 0});
    CHECK_EQ_INT(rd_view_toc_current(&v), two);
    CHECK_EQ_INT(v.toc_resolved[two], 1);
    CHECK_EQ_INT(v.toc_resolved[deep], 1);
    CHECK_EQ_INT(menu_chapter_no(&v), 2);
    open_contents(&v);
    CHECK_EQ_INT(v.toc_page, 0);
    CHECK_EQ_INT(inverted_row(fb), two);
    tap(&v, 100, 36); /* Back */

    rd_loc_t d;
    CHECK_EQ_INT(rd_doc_toc_resolve(v.doc, &v.toc.v[deep], &d), 0);
    CHECK(d.chapter == 1 && d.page > 0);
    rd_view_jump(&v, d);
    CHECK_EQ_INT(rd_view_toc_current(&v), deep);
    CHECK_EQ_INT(menu_chapter_no(&v), 3);
    rd_view_jump(&v, (rd_loc_t){1, d.page - 1});
    CHECK_EQ_INT(rd_view_toc_current(&v), two);
    close_view(&v, fb);
}

static void test_contents_current_onefile(void)
{
    rd_view_t v;
    kindle_fb_t *fb = open_view(&v, "onefile.epub", 1);
    CHECK(fb != NULL);
    if (!fb)
        return;
    CHECK_EQ_INT(v.toc.n, 3);
    if (v.toc.n != 3) {
        close_view(&v, fb);
        return;
    }
    /* first page: Alpha, chapter 1 (not 3: every listed loc is {0,0}) */
    CHECK_EQ_INT(rd_view_toc_current(&v), 0);
    CHECK_EQ_INT(menu_chapter_no(&v), 1);
    open_contents(&v);
    CHECK_EQ_INT(v.toc_page, 0);
    CHECK_EQ_INT(inverted_row(fb), 0);
    tap(&v, 100, 36);

    rd_loc_t b, c;
    CHECK_EQ_INT(rd_doc_toc_resolve(v.doc, &v.toc.v[1], &b), 0);
    CHECK_EQ_INT(rd_doc_toc_resolve(v.doc, &v.toc.v[2], &c), 0);
    CHECK(b.page > 0 && c.page > b.page);
    rd_view_jump(&v, b);
    CHECK_EQ_INT(rd_view_toc_current(&v), 1);
    CHECK_EQ_INT(menu_chapter_no(&v), 2);
    rd_view_jump(&v, (rd_loc_t){0, c.page - 1});
    CHECK_EQ_INT(rd_view_toc_current(&v), 1);
    rd_view_jump(&v, c);
    CHECK_EQ_INT(rd_view_toc_current(&v), 2);
    CHECK_EQ_INT(menu_chapter_no(&v), 3);
    open_contents(&v);
    CHECK_EQ_INT(inverted_row(fb), 2);
    /* picking Beta lands on its page */
    tap(&v, 379, 72 + 1 * 80 + 40);
    CHECK(loc_eq(v.loc, b.chapter, b.page));
    close_view(&v, fb);
}

/* The book vanishes between open and A+: neither layout reopens -> error
 * screen, RD_VIEW_EXIT, v->error set, settings untouched. */
static void test_menu_restyle_failure(void)
{
    rd_view_t v;
    fresh_storage();
    char book[512], cmd[1200];
    snprintf(book, sizeof book, "%s/gone.epub", storage);
    snprintf(cmd, sizeof cmd, "cp '%s' '%s'", fix("small.epub"), book);
    CHECK_EQ_INT(system(cmd), 0);
    memset(&v, 0, sizeof v);
    kindle_fb_t *fb = kindle_fb_open_mem(W, H, 0, NULL);
    CHECK(fb != NULL && rd_ui_fonts_load(&v.fonts) == 0);
    char err[256];
    CHECK_EQ_INT(rd_view_open(&v, fb, book, err, sizeof err), 0);
    if (!v.doc) {
        close_view(&v, fb);
        return;
    }
    rd_view_menu_open(&v);
    CHECK_EQ_INT(unlink(book), 0);
    int count = fb->last_refresh.count;
    CHECK_EQ_INT(rd_view_menu_tap(&v, 300, 856), RD_VIEW_EXIT);
    CHECK(v.doc == NULL);
    CHECK(v.error[0] != 0);
    rd_settings_t s;
    rd_settings_load(&s);
    CHECK_EQ_INT(s.size_idx, RD_SIZE_DEFAULT);
    /* the error screen is up: text mid-screen, nothing in the bar */
    CHECK_EQ_INT(fb->last_refresh.count, count + 1);
    CHECK_EQ_INT(fb->last_refresh.mode, KINDLE_REFRESH_GC16);
    CHECK(count_gray(fb, 0, H / 2 - 60, W, H / 2 + 60, 0, 127) > 200);
    CHECK_EQ_INT(count_gray(fb, 0, 0, W, 72, 0, 254), 0);
    close_view(&v, fb); /* safe on the closed view */
}

/* ---- sleep cover helper ------------------------------------------------------ */

static void idle_all(rd_view_t *v)
{
    for (int i = 0; i < 20 && rd_view_idle_pending(v); i++)
        rd_view_idle(v);
}

static int sleep_cover_exists(const rd_view_t *v)
{
    char p[1024];
    snprintf(p, sizeof p, "%s/kindling/covers/%s-sleep.pgm", storage, v->key.hex);
    return access(p, F_OK) == 0;
}

/* The reader starts the sleep-cover helper once per opened book, only after
 * the page-count helper is done, and never when the file is there. */
static void test_sleep_cover_started_once(void)
{
    rd_view_t v;
    setenv("KINDLING_READER_PAGINATE_DELAY_MS", "400", 1);
    kindle_fb_t *fb = open_view(&v, "small.epub", 1);
    CHECK(fb != NULL);
    if (!fb) {
        unsetenv("KINDLING_READER_PAGINATE_DELAY_MS");
        return;
    }
    CHECK(!sleep_cover_exists(&v));
    idle_all(&v);
    rd_view_pages_start(&v);
    CHECK(v.helper > 0);
    CHECK_EQ_INT(v.sleep_helper, 0);
    rd_view_pages_start(&v);
    rd_view_pages_poll(&v, 0);
    CHECK_EQ_INT(v.sleep_helper, 0); /* page counter still running */
    for (int i = 0; i < 2000 && v.sleep_helper <= 0; i++) {
        rd_view_pages_poll(&v, 0);
        rd_view_pages_start(&v);
        if (v.sleep_helper <= 0)
            usleep(10000);
    }
    unsetenv("KINDLING_READER_PAGINATE_DELAY_MS");
    CHECK_EQ_INT(v.helper, 0);
    CHECK(v.have_pages);
    CHECK(v.sleep_helper > 0);
    for (int i = 0; i < 2000 && v.sleep_helper > 0; i++) {
        rd_view_pages_poll(&v, 0);
        if (v.sleep_helper > 0)
            usleep(10000);
    }
    CHECK_EQ_INT(v.sleep_helper, 0);
    CHECK(sleep_cover_exists(&v));
    rd_view_pages_start(&v);
    CHECK_EQ_INT(v.sleep_helper, 0); /* once per view */
    close_view(&v, fb);

    /* reopened with the file there: never started */
    fb = open_view(&v, "small.epub", 0);
    CHECK(fb != NULL);
    if (!fb)
        return;
    idle_all(&v);
    for (int i = 0; i < 5; i++) {
        rd_view_pages_start(&v);
        rd_view_pages_poll(&v, 0);
    }
    CHECK_EQ_INT(v.helper, 0);
    CHECK_EQ_INT(v.sleep_helper, 0);
    close_view(&v, fb);
}

/* A helper still running when the view closes is killed and reaped. */
static void test_sleep_cover_cancelled_on_close(void)
{
    rd_view_t v;
    kindle_fb_t *fb = open_view(&v, "doc.pdf", 1); /* fixed layout: no page counter */
    CHECK(fb != NULL);
    if (!fb)
        return;
    setenv("RD_TEST_SLEEP_COVER_HANG", "1", 1);
    idle_all(&v);
    rd_view_pages_start(&v);
    unsetenv("RD_TEST_SLEEP_COVER_HANG");
    pid_t p = v.sleep_helper;
    CHECK(p > 0);
    close_view(&v, fb);
    CHECK(p <= 0 || waitpid(p, NULL, WNOHANG) == -1); /* reaped */
}

int main(int argc, char **argv)
{
    /* the reader's helpers exec /proc/self/exe: this binary */
    if (argc == 5 && strcmp(argv[1], "--paginate") == 0) {
        int size;
        rd_face_t face;
        if (rd_paginate_args(argv[2], argv[3], &size, &face) != 0)
            return 1;
        return rd_paginate_run(argv[4], size, face);
    }
    if (argc == 4 && strcmp(argv[1], "--sleep-cover") == 0) {
        if (getenv("RD_TEST_SLEEP_COVER_HANG"))
            sleep(30);
        return rd_sleep_cover_run(argv[2], argv[3]);
    }
    fixdir = getenv("READER_FIXTURES");
    if (!fixdir || !getenv("KINDLING_READER_FONTS")) {
        fprintf(stderr, "test_view: READER_FIXTURES / KINDLING_READER_FONTS not set\n");
        return 1;
    }
    unsetenv("KINDLING_DEBUG");
    unsetenv("KINDLING_READER_FULL_EVERY");
    unsetenv("KINDLING_READER_TURN_MODE");
    printf("test_view:\n");
    RUN(test_fonts_load);
    RUN(test_open_shows_first_page);
    RUN(test_turn_uses_prerendered_next);
    RUN(test_turn_waits_for_previous_update);
    RUN(test_turn_by);
    RUN(test_link_tap);
    RUN(test_link_tap_pdf);
    RUN(test_progress_mark);
    RUN(test_edges_no_refresh);
    RUN(test_restore_position);
    RUN(test_fixed_layout);
    RUN(test_broken_page_placeholder);
    RUN(test_blank_page_skip);
    RUN(test_blank_skip_limits);
    RUN(test_close_reopen_clean);
    RUN(test_placeholder_without_font);
    RUN(test_open_errors);
    RUN(test_menu_open_close_restores);
    RUN(test_menu_library_exits);
    RUN(test_menu_size_change_same_chapter);
    RUN(test_menu_face_change_persists);
    RUN(test_menu_fixed_layout);
    RUN(test_menu_light);
    RUN(test_menu_no_contents);
    RUN(test_contents_screen);
    RUN(test_contents_fragment);
    RUN(test_contents_current_anchors);
    RUN(test_contents_current_onefile);
    RUN(test_menu_restyle_failure);
    RUN(test_sleep_cover_started_once);
    RUN(test_sleep_cover_cancelled_on_close);
    if (storage[0]) {
        char cmd[512];
        snprintf(cmd, sizeof cmd, "rm -rf '%s'", storage);
        if (system(cmd) != 0)
            fprintf(stderr, "cannot remove %s\n", storage);
    }
    if (TEST_SUMMARY("test_view"))
        return 1;
    puts("ALL VIEW TESTS PASSED");
    return 0;
}
