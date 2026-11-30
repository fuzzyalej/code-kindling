/*
 * home.c — the Library (home) screen: every readable book under the storage
 * root (see library.h for the scan rules), sorted by name, paginated.
 *
 * Input: tap a row = open in KOReader; swipe left/up = next page, swipe
 * right/down = previous page; the on-screen Prev/Next buttons do the same;
 * "Rescan" re-reads the storage.
 */
#define _GNU_SOURCE
#include "paths.h"
#include "ui.h"
#include "util.h"

#include <stdio.h>
#include <string.h>

#define RESCAN_W 140

void home_init(home_t *h)
{
    memset(h, 0, sizeof *h);
}

void home_free(home_t *h)
{
    kl_library_free(&h->books);
}

void home_rescan(home_t *h)
{
    kl_library_scan(kl_storage_root(), &h->books);
    h->scanned = 1;
}

kl_list_layout_t home_layout(const kl_ui_t *ui)
{
    return kl_list_layout(kl_content_rect(ui->w, ui->h), KL_HEADER_H, KL_PAGER_H, KL_ROW_H);
}

static kindle_rect_t rescan_rect(const kl_list_layout_t *l)
{
    kindle_rect_t hr = kl_list_header(l);
    kindle_rect_t r = {hr.x + hr.w - KL_MARGIN - RESCAN_W, hr.y + 6, RESCAN_W, hr.h - 12};
    return r;
}

static void draw_badge(kl_ui_t *ui, int right, int cy, const char *label)
{
    int tw = ui_text_width(ui->font_s, label);
    kindle_rect_t b = {right - tw - 16, cy - 14, tw + 16, 28};
    kindle_fb_rect_outline(ui->fb, b, 2, KINDLE_GRAY(3));
    ui_text_in(ui, ui->font_s, b, 0, KL_ALIGN_CENTER, label, KINDLE_GRAY(3));
}

static void draw_book_row(kl_ui_t *ui, kindle_rect_t r, const kl_book_t *b)
{
    char title[512];
    kl_strlcpy(title, b->name, sizeof title);
    char *dot = strrchr(title, '.');
    if (dot && dot != title)
        *dot = '\0';

    const char *label = kl_format_label(b->fmt);
    int badge_w = ui_text_width(ui->font_s, label) + 16;
    int text_w = r.w - 2 * KL_MARGIN - badge_w - 12;

    int lh_m = ui_line_h(ui->font_m), lh_s = ui_line_h(ui->font_s);
    int top = r.y + (r.h - lh_m - lh_s) / 2;
    ui_text_at(ui, ui->font_m, r.x + KL_MARGIN, top, text_w, title, KINDLE_BLACK);

    char size[32], meta[PATH_MAX + 64];
    kl_human_size(b->size, size, sizeof size);
    if (b->dir[0])
        snprintf(meta, sizeof meta, "%s  \xc2\xb7  %s", size, b->dir);
    else
        snprintf(meta, sizeof meta, "%s", size);
    ui_text_at(ui, ui->font_s, r.x + KL_MARGIN, top + lh_m, text_w, meta, KINDLE_GRAY(5));

    draw_badge(ui, r.x + r.w - KL_MARGIN, r.y + r.h / 2, label);
    kindle_fb_hline(ui->fb, r.x + KL_MARGIN, r.y + r.h - 1, r.w - 2 * KL_MARGIN, KINDLE_GRAY(11));
}

void home_draw(home_t *h, kl_ui_t *ui)
{
    if (!h->scanned)
        home_rescan(h);
    kl_list_layout_t l = home_layout(ui);
    ui_clear(ui, l.area);

    int rows = kl_list_rows(&l);
    h->page = kl_page_clamp(h->page, h->books.n, rows);
    int pages = kl_page_count(h->books.n, rows);

    char sub[64];
    if (h->books.truncated)
        snprintf(sub, sizeof sub, "first %d books", h->books.n);
    else
        snprintf(sub, sizeof sub, "%d book%s", h->books.n, h->books.n == 1 ? "" : "s");
    kindle_rect_t hr = kl_list_header(&l);
    kindle_rect_t title_r = {hr.x, hr.y, hr.w - RESCAN_W - KL_MARGIN, hr.h};
    ui_header(ui, title_r, "Library", sub);
    kindle_fb_hline(ui->fb, hr.x, hr.y + hr.h - 2, hr.w, KINDLE_BLACK);
    kindle_fb_hline(ui->fb, hr.x, hr.y + hr.h - 1, hr.w, KINDLE_BLACK);
    ui_button(ui, rescan_rect(&l), "Rescan", 0);

    if (h->books.n == 0) {
        kindle_rect_t m = kl_inset(kl_list_row(&l, 1), KL_MARGIN);
        m.h = rows * l.row_h / 2;
        ui_text_wrap(ui, ui->font_m, m,
                     "No books found.\n\n"
                     "Copy EPUB, PDF, CBZ, CBR, DJVU, MOBI, FB2 or TXT files to the "
                     "Kindle's storage (for example the documents folder) with scp, "
                     "or reboot to stock and use USB. Then tap Rescan.",
                     KINDLE_GRAY(3));
    } else {
        for (int i = 0; i < rows; i++) {
            int idx = h->page * rows + i;
            if (idx >= h->books.n)
                break;
            draw_book_row(ui, kl_list_row(&l, i), &h->books.v[idx]);
        }
    }
    ui_pager(ui, kl_list_pager(&l), h->page, pages);
}

static home_action_t act(home_action_type_t t)
{
    home_action_t a;
    a.type = t;
    a.filepath[0] = '\0';
    return a;
}

static home_action_t page_by(home_t *h, kl_ui_t *ui, int delta)
{
    kl_list_layout_t l = home_layout(ui);
    int rows = kl_list_rows(&l);
    int np = kl_page_clamp(h->page + delta, h->books.n, rows);
    if (np == h->page)
        return act(HOME_ACTION_NONE);
    h->page = np;
    return act(delta > 0 ? HOME_ACTION_NEXT_PAGE : HOME_ACTION_PREV_PAGE);
}

home_action_t home_handle_event(home_t *h, kl_ui_t *ui, const kindle_event_t *ev)
{
    kl_list_layout_t l = home_layout(ui);
    if (ev->type == KINDLE_EVENT_SWIPE) {
        switch (ev->swipe.dir) {
        case KINDLE_SWIPE_LEFT:
        case KINDLE_SWIPE_UP:
            return page_by(h, ui, +1);
        case KINDLE_SWIPE_RIGHT:
        case KINDLE_SWIPE_DOWN:
            return page_by(h, ui, -1);
        }
        return act(HOME_ACTION_NONE);
    }
    if (ev->type != KINDLE_EVENT_TAP)
        return act(HOME_ACTION_NONE);
    int x = ev->tap.x, y = ev->tap.y;

    if (kindle_rect_contains(rescan_rect(&l), x, y)) {
        ui_flash(ui, rescan_rect(&l));
        home_rescan(h);
        return act(HOME_ACTION_REFRESH);
    }
    kl_pager_hit_t ph = kl_pager_hit(kl_list_pager(&l), x, y);
    if (ph == KL_PAGER_PREV)
        return page_by(h, ui, -1);
    if (ph == KL_PAGER_NEXT)
        return page_by(h, ui, +1);

    int row = kl_list_row_hit(&l, x, y);
    if (row >= 0) {
        int idx = h->page * kl_list_rows(&l) + row;
        if (idx < h->books.n) {
            ui_flash(ui, kl_list_row(&l, row));
            home_action_t a = act(HOME_ACTION_OPEN_FILE);
            kl_strlcpy(a.filepath, h->books.v[idx].path, sizeof a.filepath);
            return a;
        }
    }
    return act(HOME_ACTION_NONE);
}
