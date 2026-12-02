/* layout.c — see layout.h. */
#include "layout.h"
#include "util.h"

static kindle_rect_t R(int x, int y, int w, int h)
{
    kindle_rect_t r = {x, y, w, h};
    return r;
}

static int contains(kindle_rect_t r, int x, int y)
{
    return r.w > 0 && r.h > 0 && x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

kindle_rect_t kl_status_rect(int w, int h)
{
    (void)h;
    return R(0, 0, w, KL_STATUS_H);
}

kindle_rect_t kl_nav_rect(int w, int h)
{
    return R(0, h - KL_NAV_H, w, KL_NAV_H);
}

kindle_rect_t kl_content_rect(int w, int h)
{
    int ch = h - KL_STATUS_H - KL_NAV_H;
    return R(0, KL_STATUS_H, w, ch > 0 ? ch : 0);
}

kindle_rect_t kl_nav_button(int w, int h, int i)
{
    return kl_hsplit(kl_nav_rect(w, h), SCREEN_COUNT, 0, i);
}

int kl_nav_hit(int w, int h, int x, int y)
{
    for (int i = 0; i < SCREEN_COUNT; i++)
        if (contains(kl_nav_button(w, h, i), x, y))
            return i;
    return -1;
}

kl_list_layout_t kl_list_layout(kindle_rect_t area, int header_h, int pager_h, int row_h)
{
    kl_list_layout_t l = {area, header_h < 0 ? 0 : header_h, pager_h < 0 ? 0 : pager_h,
                          row_h > 0 ? row_h : KL_ROW_H};
    return l;
}

int kl_list_rows(const kl_list_layout_t *l)
{
    int avail = l->area.h - l->header_h - l->pager_h;
    int n = avail / l->row_h;
    return n > 0 ? n : 1;
}

kindle_rect_t kl_list_header(const kl_list_layout_t *l)
{
    return R(l->area.x, l->area.y, l->area.w, l->header_h);
}

kindle_rect_t kl_list_row(const kl_list_layout_t *l, int i)
{
    if (i < 0 || i >= kl_list_rows(l))
        return R(0, 0, 0, 0);
    return R(l->area.x, l->area.y + l->header_h + i * l->row_h, l->area.w, l->row_h);
}

kindle_rect_t kl_list_pager(const kl_list_layout_t *l)
{
    return R(l->area.x, l->area.y + l->area.h - l->pager_h, l->area.w, l->pager_h);
}

int kl_list_row_hit(const kl_list_layout_t *l, int x, int y)
{
    int n = kl_list_rows(l);
    for (int i = 0; i < n; i++)
        if (contains(kl_list_row(l, i), x, y))
            return i;
    return -1;
}

#define PAGER_BTN_W 140

kindle_rect_t kl_pager_prev(kindle_rect_t p)
{
    return R(p.x + KL_MARGIN, p.y + 2, PAGER_BTN_W, p.h - 4);
}

kindle_rect_t kl_pager_next(kindle_rect_t p)
{
    return R(p.x + p.w - KL_MARGIN - PAGER_BTN_W, p.y + 2, PAGER_BTN_W, p.h - 4);
}

kl_pager_hit_t kl_pager_hit(kindle_rect_t p, int x, int y)
{
    if (p.h <= 0)
        return KL_PAGER_NONE;
    /* generous: the whole left/right third of the pager row */
    if (!contains(p, x, y))
        return KL_PAGER_NONE;
    if (x < p.x + p.w / 3)
        return KL_PAGER_PREV;
    if (x >= p.x + p.w - p.w / 3)
        return KL_PAGER_NEXT;
    return KL_PAGER_NONE;
}

kindle_rect_t kl_hsplit(kindle_rect_t r, int n, int gap, int i)
{
    if (n <= 0 || i < 0 || i >= n)
        return R(0, 0, 0, 0);
    int total = r.w - gap * (n - 1);
    int x0 = r.x + i * (total / n + gap);
    int bw = (i == n - 1) ? r.x + r.w - x0 : total / n;
    return R(x0, r.y, bw, r.h);
}

kindle_rect_t kl_inset(kindle_rect_t r, int d)
{
    return R(r.x + d, r.y + d, r.w - 2 * d, r.h - 2 * d);
}

kindle_rect_t kl_dialog_rect(int w, int h)
{
    int dw = w - 2 * 48, dh = 500;
    return R((w - dw) / 2, (h - dh) / 2, dw, dh);
}

kindle_rect_t kl_dialog_button(int w, int h, int i)
{
    kindle_rect_t d = kl_dialog_rect(w, h);
    kindle_rect_t row = R(d.x + 24, d.y + d.h - 24 - 80, d.w - 48, 80);
    return kl_hsplit(row, 2, 24, i);
}

int kl_dialog_hit(int w, int h, int x, int y)
{
    for (int i = 0; i < 2; i++)
        if (contains(kl_dialog_button(w, h, i), x, y))
            return i;
    return -1;
}

kindle_rect_t kl_back_button(kindle_rect_t hd)
{
    return R(hd.x + KL_MARGIN, hd.y + 6, 130, hd.h - 12);
}

#define FL_LABEL_W 236
#define FL_BTN_W 72

kindle_rect_t kl_fl_minus(kindle_rect_t r)
{
    return R(r.x + FL_LABEL_W, r.y + 8, FL_BTN_W, r.h - 16);
}

kindle_rect_t kl_fl_plus(kindle_rect_t r)
{
    return R(r.x + r.w - KL_MARGIN - FL_BTN_W, r.y + 8, FL_BTN_W, r.h - 16);
}

kindle_rect_t kl_fl_bar(kindle_rect_t r)
{
    kindle_rect_t m = kl_fl_minus(r), p = kl_fl_plus(r);
    int x0 = m.x + m.w + 12, x1 = p.x - 12;
    return R(x0, r.y + 8, x1 - x0, r.h - 16);
}

kindle_rect_t kl_fl_segment(kindle_rect_t r, int i)
{
    return kl_hsplit(kl_fl_bar(r), 10, 3, i);
}

static int snap10(int v)
{
    if (v < 0)
        v = 0;
    if (v > 100)
        v = 100;
    return (v + 5) / 10 * 10;
}

int kl_fl_hit(kindle_rect_t r, int x, int y, int cur)
{
    int c = snap10(cur);
    if (contains(kl_fl_minus(r), x, y))
        return c >= 10 ? c - 10 : 0;
    if (contains(kl_fl_plus(r), x, y))
        return c <= 90 ? c + 10 : 100;
    kindle_rect_t bar = kl_fl_bar(r);
    if (!contains(bar, x, y))
        return -1;
    for (int i = 0; i < 10; i++) {
        kindle_rect_t s = kl_fl_segment(r, i);
        /* gaps belong to the segment on their left */
        if (x >= s.x && (x < s.x + s.w + 3 || i == 9))
            return c == (i + 1) * 10 ? i * 10 : (i + 1) * 10;
    }
    return -1;
}

kl_home_layout_t kl_home_layout(int w, int h)
{
    kl_home_layout_t l;
    kindle_rect_t c = kl_content_rect(w, h);
    int y = c.y;
    l.tabs = R(0, y, w, KL_TABS_H);
    y += KL_TABS_H;
    l.search = R(0, y, w, KL_SEARCH_H);
    y += KL_SEARCH_H;
    int gh = c.y + c.h - KL_PAGER_H - y;
    l.grid = R(0, y, w, gh > 0 ? gh : 0);
    l.pager = R(0, c.y + c.h - KL_PAGER_H, w, KL_PAGER_H);
    return l;
}

kindle_rect_t kl_grid_cell(kindle_rect_t g, int cols, int rows, int i)
{
    if (cols <= 0 || rows <= 0 || i < 0 || i >= cols * rows)
        return R(0, 0, 0, 0);
    int c = i % cols, r = i / cols;
    int x0 = g.x + c * g.w / cols, x1 = g.x + (c + 1) * g.w / cols;
    int y0 = g.y + r * g.h / rows, y1 = g.y + (r + 1) * g.h / rows;
    return R(x0, y0, x1 - x0, y1 - y0);
}

int kl_grid_hit(kindle_rect_t g, int cols, int rows, int x, int y)
{
    if (cols <= 0 || rows <= 0)
        return -1;
    for (int i = 0; i < cols * rows; i++)
        if (contains(kl_grid_cell(g, cols, rows, i), x, y))
            return i;
    return -1;
}

kindle_rect_t kl_tile_cover(kindle_rect_t cell)
{
    return R(cell.x + (cell.w - KL_COVER_W) / 2, cell.y + 8, KL_COVER_W, KL_COVER_H);
}

kindle_rect_t kl_tile_title(kindle_rect_t cell)
{
    kindle_rect_t c = kl_tile_cover(cell);
    int y = c.y + c.h + 4;
    int h = cell.y + cell.h - 4 - y;
    return R(cell.x + 4, y, cell.w - 8, h > 0 ? h : 0);
}

int kl_tabs_paginate(const int *w, int n, int avail, int arrow_w, int *starts, int max_pages)
{
    int pages = 0, s = 0;
    do {
        int left = s > 0 ? arrow_w : 0;
        int e = s, used = left;
        while (e < n && used + w[e] <= avail) /* try to finish with no right arrow */
            used += w[e++];
        if (e < n) { /* more follows: reserve the right arrow */
            e = s;
            used = left + arrow_w;
            while (e < n && used + w[e] <= avail)
                used += w[e++];
            if (e == s)
                e = s + 1; /* too wide: alone on its page */
        }
        if (pages < max_pages)
            starts[pages++] = s;
        else
            break;
        s = e;
    } while (s < n);
    return pages;
}

kindle_rect_t kl_search_clear(kindle_rect_t s)
{
    return R(s.x + s.w - 64, s.y, 64, s.h);
}

kl_typing_layout_t kl_typing_layout(int w, int h)
{
    kl_typing_layout_t t;
    t.kbd = kindle_kbd_area(w, h);
    t.search = R(0, KL_STATUS_H, w, KL_SEARCH_H);
    int y = KL_STATUS_H + KL_SEARCH_H;
    int sh = t.kbd.y - KL_PAGER_H - y;
    t.strip = R(0, y, w, sh > 0 ? sh : 0);
    t.strip_pager = R(0, t.kbd.y - KL_PAGER_H, w, KL_PAGER_H);
    return t;
}

int kl_strip_rows(const kl_typing_layout_t *t)
{
    return t->strip.h / KL_THUMB_ROW_H;
}

#define CHOICE_TITLE_H 96
#define CHOICE_GAP 8
#define CHOICE_PAD 24

kindle_rect_t kl_choice_rect(int w, int h, int n)
{
    int dw = w - 2 * 48;
    int dh = CHOICE_TITLE_H + n * (KL_ROW_H + CHOICE_GAP) + CHOICE_PAD - CHOICE_GAP;
    return R((w - dw) / 2, (h - dh) / 2, dw, dh);
}

kindle_rect_t kl_choice_button(int w, int h, int n, int i)
{
    if (i < 0 || i >= n)
        return R(0, 0, 0, 0);
    kindle_rect_t d = kl_choice_rect(w, h, n);
    return R(d.x + CHOICE_PAD, d.y + CHOICE_TITLE_H + i * (KL_ROW_H + CHOICE_GAP), d.w - 2 * CHOICE_PAD,
             KL_ROW_H);
}

int kl_choice_hit(int w, int h, int n, int x, int y)
{
    if (!contains(kl_choice_rect(w, h, n), x, y))
        return -1;
    for (int i = 0; i < n; i++)
        if (contains(kl_choice_button(w, h, n, i), x, y))
            return i;
    return -2;
}

kindle_rect_t kl_org_bar(kindle_rect_t c)
{
    return R(c.x, c.y + KL_HEADER_H, c.w, KL_ROW_H);
}

kindle_rect_t kl_row_check(kindle_rect_t r)
{
    return R(r.x + KL_MARGIN, r.y + (r.h - 40) / 2, 40, 40);
}

/* ---- Settings ---- */

int kl_swipe_dir(const kindle_event_t *ev)
{
    if (!ev || ev->type != KINDLE_EVENT_SWIPE)
        return 0;
    if (ev->swipe.dir == KINDLE_SWIPE_LEFT)
        return 1;
    if (ev->swipe.dir == KINDLE_SWIPE_RIGHT)
        return -1;
    return 0;
}

#define SET_MAIN_TOP (KL_STATUS_H + KL_HEADER_H)
#define SET_MAIN_ROWS 6

kindle_rect_t kl_set_main_row(int w, int h, int i)
{
    (void)h;
    return R(0, SET_MAIN_TOP + SET_ROW_H * i, w, SET_ROW_H);
}

kindle_rect_t kl_set_main_button(int w, int h, int i)
{
    return kl_hsplit(R(KL_MARGIN, h - KL_NAV_H - 72, w - 2 * KL_MARGIN, 64), 2, 16, i);
}

int kl_set_main_hit(int w, int h, int x, int y)
{
    for (int i = 0; i < SET_MAIN_ROWS; i++)
        if (contains(kl_set_main_row(w, h, i), x, y))
            return i;
    for (int i = 0; i < 2; i++)
        if (contains(kl_set_main_button(w, h, i), x, y))
            return 6 + i;
    return -1;
}

kindle_rect_t kl_step_plus(kindle_rect_t row)
{
    return R(row.x + row.w - KL_MARGIN - 72, row.y + 8, 72, row.h - 16);
}

kindle_rect_t kl_step_minus(kindle_rect_t row)
{
    kindle_rect_t p = kl_step_plus(row);
    p.x -= 72 + 12;
    return p;
}

/* ---- Get Books ---- */

kl_gb_layout_t kl_gb_layout(int w, int h)
{
    kl_gb_layout_t g;
    kindle_rect_t c = kl_content_rect(w, h);
    g.search = R(0, c.y, w, KL_SEARCH_H);
    g.pager = R(0, c.y + c.h - KL_PAGER_H, w, KL_PAGER_H);
    int lh = g.pager.y - (c.y + KL_SEARCH_H);
    g.list = R(0, c.y + KL_SEARCH_H, w, lh > 0 ? lh : 0);
    return g;
}

kindle_rect_t kl_gb_row(const kl_gb_layout_t *g, int i)
{
    return R(g->list.x, g->list.y + KL_GB_ROW_H * i, g->list.w, KL_GB_ROW_H);
}

int kl_gb_rows(const kl_gb_layout_t *g)
{
    int n = g->list.h / KL_GB_ROW_H;
    return n > 0 ? n : 1;
}

kindle_rect_t kl_gb_button(kindle_rect_t row)
{
    /* 52 = KL_BTN_H (ui.h): the drawn key; the row is the touch target */
    return R(row.x + row.w - KL_MARGIN - KL_GB_BTN_W, row.y + (row.h - 52) / 2, KL_GB_BTN_W, 52);
}

kindle_rect_t kl_gb_search_button(kindle_rect_t s)
{
    return R(s.x + s.w - KL_MARGIN - 160, s.y, 160, s.h);
}
