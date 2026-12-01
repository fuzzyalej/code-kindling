/* Contents screen of kindling-reader (see toc.h). */
#include "toc.h"

#include <stdio.h>

#define PAGER_H 96
#define PAGER_BOTTOM 128 /* pager top = h - 128 */
#define SIDE 200         /* Back / arrow targets */
#define TEXT_X 56
#define DEPTH_X 32
#define PAD_X 40

static int loc_le(rd_loc_t a, rd_loc_t b)
{
    return a.chapter < b.chapter || (a.chapter == b.chapter && a.page <= b.page);
}

int rd_toc_page_count(int n)
{
    return n <= 0 ? 1 : (n + RD_TOC_PER_PAGE - 1) / RD_TOC_PER_PAGE;
}

static int loc_lt(rd_loc_t a, rd_loc_t b)
{
    return loc_le(a, b) && !(a.chapter == b.chapter && a.page == b.page);
}

int rd_toc_current_at(const rd_toc_t *t, const rd_loc_t *locs, rd_loc_t loc)
{
    int best = -1;
    if (!t)
        return -1;
    for (int i = 0; i < t->n; i++) {
        rd_loc_t li = locs ? locs[i] : t->v[i].loc;
        rd_loc_t lb = best < 0 ? li : locs ? locs[best] : t->v[best].loc;
        /* strictly greater wins: a tie keeps the first index */
        if (loc_le(li, loc) && (best < 0 || loc_lt(lb, li)))
            best = i;
    }
    return best;
}

int rd_toc_current(const rd_toc_t *t, rd_loc_t loc)
{
    return rd_toc_current_at(t, NULL, loc);
}

int rd_toc_chapter_no_at(const rd_toc_t *t, const rd_loc_t *locs, rd_loc_t loc)
{
    if (!t || t->n <= 0)
        return loc.chapter + 1;
    int cur = rd_toc_current_at(t, locs, loc), n = 0;
    for (int i = 0; i <= cur; i++)
        if (t->v[i].depth == 0)
            n++;
    return n > 0 ? n : 1;
}

int rd_toc_chapter_no(const rd_toc_t *t, rd_loc_t loc)
{
    return rd_toc_chapter_no_at(t, NULL, loc);
}

rd_toc_hit_t rd_toc_hit(int w, int h, int page, int n, int x, int y)
{
    rd_toc_hit_t r = {RD_TOC_NONE, -1};
    if (kindle_rect_contains((kindle_rect_t){0, 0, SIDE, RD_TOC_HEADER_H}, x, y)) {
        r.kind = RD_TOC_BACK;
        return r;
    }
    if (kindle_rect_contains((kindle_rect_t){0, h - PAGER_BOTTOM, SIDE, PAGER_H}, x, y)) {
        r.kind = RD_TOC_PREV_PAGE;
        return r;
    }
    if (kindle_rect_contains((kindle_rect_t){w - SIDE, h - PAGER_BOTTOM, SIDE, PAGER_H}, x, y)) {
        r.kind = RD_TOC_NEXT_PAGE;
        return r;
    }
    if (x >= 0 && x < w && y >= RD_TOC_HEADER_H &&
        y < RD_TOC_HEADER_H + RD_TOC_PER_PAGE * RD_TOC_ROW_H && y < h - PAGER_BOTTOM) {
        int e = page * RD_TOC_PER_PAGE + (y - RD_TOC_HEADER_H) / RD_TOC_ROW_H;
        if (page >= 0 && e < n) {
            r.kind = RD_TOC_ENTRY;
            r.entry = e;
        }
    }
    return r;
}

static void text_at(kindle_fb_t *fb, kindle_font_t *font, kindle_rect_t r, int x, const char *s,
                    uint8_t gray, int max_w)
{
    if (!font || !s || max_w <= 0)
        return;
    kindle_text_metrics_t tm = kindle_font_measure(font, s);
    kindle_fb_text_clip(fb, x, r.y + (r.h - tm.height_px) / 2, s, font, gray, max_w);
}

static void text_centred(kindle_fb_t *fb, kindle_font_t *font, kindle_rect_t r, const char *s)
{
    if (!font)
        return;
    kindle_text_metrics_t tm = kindle_font_measure(font, s);
    text_at(fb, font, r, r.x + (r.w - tm.width_px) / 2, s, KINDLE_BLACK, r.w);
}

void rd_toc_draw(kindle_fb_t *fb, const rd_ui_fonts_t *f, const rd_toc_t *t, int page, int current)
{
    int w = kindle_fb_width(fb), h = kindle_fb_height(fb);
    kindle_font_t *ui = f ? f->ui : NULL;
    int n = t ? t->n : 0, pages = rd_toc_page_count(n);
    kindle_fb_clear(fb, KINDLE_WHITE);

    /* header */
    kindle_rect_t head = {0, 0, w, RD_TOC_HEADER_H - 2};
    text_at(fb, ui, head, PAD_X, "Back", KINDLE_BLACK, SIDE - PAD_X);
    text_centred(fb, ui, head, "Contents");
    kindle_fb_rect(fb, (kindle_rect_t){0, RD_TOC_HEADER_H - 2, w, 2}, KINDLE_BLACK);

    /* rows */
    for (int i = 0; i < RD_TOC_PER_PAGE; i++) {
        int e = page * RD_TOC_PER_PAGE + i;
        if (e < 0 || e >= n)
            break;
        kindle_rect_t r = {0, RD_TOC_HEADER_H + i * RD_TOC_ROW_H, w, RD_TOC_ROW_H};
        int depth = t->v[e].depth < 0 ? 0 : t->v[e].depth;
        int x = TEXT_X + DEPTH_X * depth;
        uint8_t ink = KINDLE_BLACK;
        if (e == current) {
            kindle_fb_rect(fb, r, KINDLE_BLACK);
            ink = KINDLE_WHITE;
        } else if (e + 1 != current && i + 1 < RD_TOC_PER_PAGE && e + 1 < n) {
            kindle_fb_hline(fb, TEXT_X, r.y + r.h - 1, w - 2 * TEXT_X, KINDLE_BLACK);
        }
        text_at(fb, ui, r, x, t->v[e].title ? t->v[e].title : "", ink, w - TEXT_X - x);
    }

    /* pager */
    kindle_rect_t pager = {0, h - PAGER_BOTTOM, w, PAGER_H};
    kindle_fb_hline(fb, TEXT_X, pager.y, w - 2 * TEXT_X, KINDLE_BLACK);
    char label[48];
    snprintf(label, sizeof label, "%d of %d", page + 1, pages);
    text_centred(fb, ui, pager, label);
    /* an arrow only where it leads somewhere (a tap there is a no-op anyway) */
    if (page > 0)
        text_centred(fb, ui, (kindle_rect_t){0, pager.y, SIDE, PAGER_H}, "\xe2\x80\xb9");
    if (page < pages - 1)
        text_centred(fb, ui, (kindle_rect_t){w - SIDE, pager.y, SIDE, PAGER_H}, "\xe2\x80\xba");
}
