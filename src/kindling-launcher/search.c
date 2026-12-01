/*
 * search.c — Home search as you type (kl_typing_layout):
 *
 *   search  the field: the typed text (or "Search…") and a ✕
 *   strip   matches of the selected tab, KL_THUMB_ROW_H rows: thumbnail,
 *           display name, author; paged by swipes and the strip pager
 *   kbd     the on-screen keyboard over the bottom 3/8 (and the nav bar)
 *
 * Refreshes: entering (and a wake) draws the whole typing screen with one GC16;
 * a key is the keyboard's own DU, then the field DU on its rect; the strip is
 * refiltered and redrawn with one GL16 of strip + strip pager only when no key
 * arrived for KL_SEARCH_DEBOUNCE_MS. No full-screen refresh while typing.
 *
 * Leaving: a strip row opens its book (the query is dropped: Home comes back
 * unfiltered after reading); Done keeps the query (Home shows the filtered
 * grid); ✕ clears it.
 */
#define _GNU_SOURCE
#include "ui.h"
#include "util.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static home_action_t act(home_action_type_t t)
{
    home_action_t a;
    a.type = t;
    a.filepath[0] = '\0';
    return a;
}

static void log_matches(const home_t *h)
{
    fprintf(stderr, "kindling-launcher: search: '%s' %d matches\n", h->query, h->view.n);
}

static void refilter_view(home_t *h)
{
    home_filter_view(h);
    log_matches(h);
}

/* ---- strip --------------------------------------------------------------------- */

static kindle_rect_t strip_row(const kl_typing_layout_t *t, int i)
{
    kindle_rect_t r = {t->strip.x, t->strip.y + i * KL_THUMB_ROW_H, t->strip.w, KL_THUMB_ROW_H};
    return r;
}

/* Strip and its pager: adjacent, refreshed together. */
static kindle_rect_t strip_area(const kl_typing_layout_t *t)
{
    kindle_rect_t r = {t->strip.x, t->strip.y, t->strip.w, t->strip.h + t->strip_pager.h};
    return r;
}

static const kl_book_t *strip_book(const home_t *h, int rows, int page, int i)
{
    int idx = page * rows + i;
    if (i < 0 || i >= rows || idx >= h->view.n)
        return NULL;
    return &h->books.v[h->view.v[idx]];
}

static void draw_row(home_t *h, kl_ui_t *ui, kindle_rect_t row, const kl_book_t *b)
{
    kindle_rect_t th = {row.x + KL_MARGIN, row.y + (row.h - KL_THUMB_H) / 2, KL_THUMB_W,
                        KL_THUMB_H};
    char pgm[PATH_MAX];
    const char *pp = NULL;
    if (b->cover == KL_COVER_READY && b->key[0] && h->covers &&
        covers_pgm_path(h->covers, b->key, pgm, sizeof pgm) == 0)
        pp = pgm;
    ui_cover(ui, th, b, pp);

    int x = th.x + th.w + KL_MARGIN;
    int w = row.x + row.w - KL_MARGIN - x;
    char name[512];
    kl_book_display(b, name, sizeof name);
    if (b->author && b->author[0]) {
        kindle_rect_t n = {x, row.y + 8, w, 36}, a = {x, row.y + 44, w, 28};
        ui_text_in(ui, ui->font_m, n, 0, KL_ALIGN_LEFT, name, KINDLE_BLACK);
        ui_text_in(ui, ui->font_s, a, 0, KL_ALIGN_LEFT, b->author, KINDLE_GRAY(5));
    } else {
        kindle_rect_t n = {x, row.y, w, row.h};
        ui_text_in(ui, ui->font_m, n, 0, KL_ALIGN_LEFT, name, KINDLE_BLACK);
    }
    kindle_fb_hline(ui->fb, row.x + KL_MARGIN, row.y + row.h - 1, row.w - 2 * KL_MARGIN,
                    KINDLE_GRAY(12));
}

/* Strip + pager for strip page *page (clamped). No refresh. */
static void draw_strip(home_t *h, kl_ui_t *ui, const kl_typing_layout_t *t, int *page)
{
    int rows = kl_strip_rows(t);
    *page = kl_page_clamp(*page, h->view.n, rows);
    ui_clear(ui, strip_area(t));
    if (h->view.n == 0) {
        char msg[256];
        if (h->query[0])
            snprintf(msg, sizeof msg, "No books match \xe2\x80\x9c%s\xe2\x80\x9d.", h->query);
        else
            snprintf(msg, sizeof msg, "No books.");
        ui_text_wrap(ui, ui->font_m, kl_inset(t->strip, KL_MARGIN), msg, KINDLE_GRAY(3));
    }
    for (int i = 0; i < rows; i++) {
        const kl_book_t *b = strip_book(h, rows, *page, i);
        if (!b)
            break;
        draw_row(h, ui, strip_row(t, i), b);
    }
    /* visible books first in the cover queue; the first row ends in front */
    for (int i = rows - 1; h->covers && i >= 0; i--) {
        const kl_book_t *b = strip_book(h, rows, *page, i);
        if (b && (b->cover == KL_COVER_UNKNOWN || b->cover == KL_COVER_QUEUED))
            covers_prefer(h->covers, b->path);
    }
    ui_pager(ui, t->strip_pager, *page, kl_page_count(h->view.n, rows));
}

void home_draw_typing(home_t *h, kl_ui_t *ui, kindle_kbd_t *k, int strip_page)
{
    kl_typing_layout_t t = kl_typing_layout(ui->w, ui->h);
    kindle_fb_clear(ui->fb, KINDLE_WHITE);
    statusbar_draw(ui);
    home_draw_search_field(ui, t.search, k->text, 1);
    draw_strip(h, ui, &t, &strip_page);
    kindle_kbd_draw(ui->fb, k);
}

/* ---- the modal ------------------------------------------------------------------- */

static void refresh(kl_ui_t *ui, kindle_rect_t r, kindle_refresh_mode_t mode)
{
    if (!ui->render_only)
        kindle_fb_refresh(ui->fb, r, mode);
}

/* Show strip page np if it differs; GL16 of strip + pager. */
static void strip_goto(home_t *h, kl_ui_t *ui, const kl_typing_layout_t *t, int *page, int np)
{
    np = kl_page_clamp(np, h->view.n, kl_strip_rows(t));
    if (np == *page)
        return;
    *page = np;
    draw_strip(h, ui, t, page);
    refresh(ui, strip_area(t), KINDLE_REFRESH_GL16);
}

/* Back to the grid with the current h->query. */
static home_action_t leave(home_t *h)
{
    h->page = 0;
    home_refilter(h);
    log_matches(h);
    return act(HOME_ACTION_REFRESH);
}

home_action_t home_search(home_t *h, kl_ui_t *ui)
{
    static kindle_kbd_t k; /* ~2.5 KB: keep it off the stack */
    kl_typing_layout_t t = kl_typing_layout(ui->w, ui->h);
    int rows = kl_strip_rows(&t), page = 0;
    long long due = -1; /* refilter deadline while keys are coming, -1 = none */

    kindle_kbd_init(&k, t.kbd, ui->font_m, h->query, sizeof h->query - 1, "Done");
    kl_strlcpy(h->query, k.text, sizeof h->query);
    home_draw_typing(h, ui, &k, page);
    ui_full_refresh(ui);
    if (ui->render_only || !ui->wait)
        return act(HOME_ACTION_REFRESH);

    for (;;) {
        int timeout = -1;
        if (due >= 0) {
            long long left = due - now_ms();
            timeout = left > 0 ? (int)left : 0;
        }
        kindle_event_t ev;
        kl_in_t in = ui->wait(ui, &ev, timeout);
        if (in == KL_IN_TICK) {
            statusbar_update(ui);
            continue;
        }
        if (in == KL_IN_WAKE) {
            if (due >= 0) {
                due = -1;
                refilter_view(h);
                page = 0;
            }
            home_draw_typing(h, ui, &k, page);
            ui_full_refresh(ui);
            continue;
        }
        if (in == KL_IN_TIMEOUT) {
            if (due >= 0 && now_ms() >= due) {
                due = -1;
                refilter_view(h);
                page = 0;
                draw_strip(h, ui, &t, &page);
                refresh(ui, strip_area(&t), KINDLE_REFRESH_GL16);
            }
            continue;
        }

        if (ev.type == KINDLE_EVENT_SWIPE) {
            int fwd = ev.swipe.dir == KINDLE_SWIPE_LEFT || ev.swipe.dir == KINDLE_SWIPE_UP;
            strip_goto(h, ui, &t, &page, page + (fwd ? 1 : -1));
            continue;
        }
        if (ev.type != KINDLE_EVENT_TAP)
            continue;
        int x = ev.tap.x, y = ev.tap.y;

        if (kindle_rect_contains(kl_status_rect(ui->w, ui->h), x, y)) {
            statusbar_update(ui);
            continue;
        }
        if (kindle_rect_contains(t.search, x, y)) {
            kindle_rect_t c = kl_search_clear(t.search);
            if (kindle_rect_contains(c, x, y)) {
                ui_flash(ui, c);
                h->query[0] = '\0';
                return leave(h);
            }
            continue;
        }
        if (kindle_rect_contains(t.kbd, x, y)) {
            kindle_kbd_result_t r = kindle_kbd_tap(&k, ui->fb, x, y);
            if (r == KINDLE_KBD_TEXT) {
                kl_strlcpy(h->query, k.text, sizeof h->query);
                home_draw_search_field(ui, t.search, k.text, 1);
                /* DU is black/white only: the gray placeholder needs GL16 */
                refresh(ui, t.search, k.text[0] ? KINDLE_REFRESH_DU : KINDLE_REFRESH_GL16);
                due = now_ms() + KL_SEARCH_DEBOUNCE_MS;
            } else if (r == KINDLE_KBD_DONE) {
                return leave(h);
            }
            continue;
        }
        kl_pager_hit_t ph = kl_pager_hit(t.strip_pager, x, y);
        if (ph != KL_PAGER_NONE) {
            strip_goto(h, ui, &t, &page, page + (ph == KL_PAGER_NEXT ? 1 : -1));
            continue;
        }
        if (kindle_rect_contains(t.strip, x, y)) {
            int i = (y - t.strip.y) / KL_THUMB_ROW_H;
            const kl_book_t *b = strip_book(h, rows, page, i);
            if (!b)
                continue;
            ui_flash(ui, strip_row(&t, i));
            home_action_t a = act(HOME_ACTION_OPEN_FILE);
            kl_strlcpy(a.filepath, b->path, sizeof a.filepath);
            h->query[0] = '\0';
            h->page = 0;
            home_refilter(h); /* b is gone from here on */
            return a;
        }
    }
}
