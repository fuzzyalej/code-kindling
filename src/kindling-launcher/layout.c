/* layout.c — see layout.h. */
#include "layout.h"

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
