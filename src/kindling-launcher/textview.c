/*
 * textview.c — modal paged text view (script output, logs, credits).
 *
 *   status bar
 *   [◀ Back]  Title                subtitle
 *   line 1 (font_s, wrapped at the screen width minus margins)
 *   ...
 *   [◀ Prev]   Page x / y   [Next ▶]
 *
 * The text is copied and sanitized (textwrap.c), then wrapped once; ◀ ▶
 * and left/right swipes page.
 *
 * Mono variant (ui_text_view_mono, for ASCII art like the credits): lines are
 * never reflowed, drawn in DejaVu Sans Mono at the largest size (<= 20 px)
 * at which the widest line fits the screen width.
 */
#define _GNU_SOURCE
#include "paths.h"
#include "textwrap.h"
#include "ui.h"
#include "util.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char *text;
    size_t len;
    kl_lines_t lines;
    int per_page, pages;
    kl_list_layout_t l;
    int line_h;
    kindle_font_t *font; /* ui->font_s, or own */
    kindle_font_t *own;  /* mono font loaded for this view (freed on close) */
} tv_t;

static int tv_width(void *ctx, const char *s, size_t len)
{
    kindle_font_t *f = ctx;
    char buf[1024];
    if (len >= sizeof buf)
        return INT_MAX / 2; /* far wider than any screen */
    memcpy(buf, s, len);
    buf[len] = '\0';
    return ui_text_width(f, buf);
}

static int tv_nowrap(void *ctx, const char *s, size_t len)
{
    (void)ctx, (void)s, (void)len;
    return 0; /* everything "fits": lines break only at '\n' */
}

/* DejaVu Sans Mono at the largest size <= 20 px where the widest line fits
 * max_w ($KINDLING_MONO_FONT overrides the path). NULL if it can't load. */
static kindle_font_t *tv_mono_font(const tv_t *t, int max_w)
{
    const char *path = kl_env("KINDLING_MONO_FONT", KL_MONO_FONT);
    size_t widest = 0;
    const kl_line_t *wl = NULL;
    for (int i = 0; i < t->lines.n; i++)
        if (t->lines.v[i].len >= widest)
            widest = t->lines.v[i].len, wl = &t->lines.v[i];
    for (int px = 20; px >= 10; px--) {
        kindle_font_t *f = kindle_font_load(path, px);
        if (!f)
            return NULL;
        if (px == 10 || !wl || tv_width(f, t->text + wl->off, wl->len) <= max_w)
            return f;
        kindle_font_free(f);
    }
    return NULL;
}

static int tv_open(tv_t *t, kl_ui_t *ui, const char *text, size_t len, int mono)
{
    memset(t, 0, sizeof *t);
    t->text = malloc(len + 1);
    if (!t->text)
        return -1;
    if (len)
        memcpy(t->text, text, len);
    t->len = kl_text_sanitize(t->text, len);
    t->text[t->len] = '\0';
    if (kl_wrap_text(t->text, t->len, ui->w - 2 * KL_MARGIN, mono ? tv_nowrap : tv_width, ui->font_s,
                     &t->lines) < 0) {
        kl_lines_free(&t->lines);
        free(t->text);
        return -1;
    }
    kindle_rect_t area = {0, KL_STATUS_H, ui->w, ui->h - KL_STATUS_H};
    t->l = kl_list_layout(area, KL_HEADER_H, KL_PAGER_H, KL_ROW_H);
    t->font = ui->font_s;
    if (mono && (t->own = tv_mono_font(t, ui->w - 2 * KL_MARGIN)))
        t->font = t->own;
    t->line_h = ui_line_h(t->font);
    if (t->line_h < 1)
        t->line_h = 1;
    t->per_page = (ui->h - KL_STATUS_H - KL_HEADER_H - KL_PAGER_H) / t->line_h;
    if (t->per_page < 1)
        t->per_page = 1;
    t->pages = kl_page_count(t->lines.n, t->per_page);
    return 0;
}

static void tv_close(tv_t *t)
{
    kl_lines_free(&t->lines);
    kindle_font_free(t->own);
    t->own = NULL;
    free(t->text);
    t->text = NULL;
}

static void tv_draw(tv_t *t, kl_ui_t *ui, const char *title, const char *subtitle, int page)
{
    kindle_fb_clear(ui->fb, KINDLE_WHITE);
    statusbar_draw(ui);
    ui_header_back(ui, kl_list_header(&t->l), title, subtitle);
    int y = KL_STATUS_H + KL_HEADER_H;
    char buf[1024];
    for (int i = 0; i < t->per_page; i++) {
        int k = page * t->per_page + i;
        if (k >= t->lines.n)
            break;
        size_t len = t->lines.v[k].len;
        if (len >= sizeof buf)
            len = sizeof buf - 1;
        memcpy(buf, t->text + t->lines.v[k].off, len);
        buf[len] = '\0';
        ui_text_at(ui, t->font, KL_MARGIN, y + i * t->line_h, ui->w - 2 * KL_MARGIN, buf,
                   KINDLE_BLACK);
    }
    ui_pager(ui, kl_list_pager(&t->l), page, t->pages);
    fprintf(stderr, "kindling-launcher: textview: %s page %d/%d\n", title, page + 1, t->pages);
}

static int tv_render(kl_ui_t *ui, const char *title, const char *subtitle, const char *text,
                     size_t len, int page, int mono)
{
    tv_t t;
    if (tv_open(&t, ui, text, len, mono) < 0)
        return 0;
    if (page < 0)
        page = 0;
    if (page > t.pages - 1)
        page = t.pages - 1;
    tv_draw(&t, ui, title, subtitle, page);
    int n = t.pages;
    tv_close(&t);
    return n;
}

void ui_text_view_render(kl_ui_t *ui, const char *title, const char *subtitle, const char *text,
                         size_t len, int page)
{
    tv_render(ui, title, subtitle, text, len, page, 0);
}

int ui_text_view_mono_render(kl_ui_t *ui, const char *title, const char *subtitle, const char *text,
                             size_t len, int page)
{
    return tv_render(ui, title, subtitle, text, len, page, 1);
}

static void tv_run(kl_ui_t *ui, const char *title, const char *subtitle, const char *text,
                   size_t len, int at_end, int mono)
{
    tv_t t;
    if (tv_open(&t, ui, text, len, mono) < 0) {
        ui_message(ui, title, "Not enough memory to show this text.", 8000);
        return;
    }
    int page = at_end ? t.pages - 1 : 0;
    tv_draw(&t, ui, title, subtitle, page);
    ui_full_refresh(ui);
    while (ui->wait) {
        kindle_event_t ev;
        kl_in_t r = ui->wait(ui, &ev, 600000);
        if (r == KL_IN_TIMEOUT || r == KL_IN_WAKE)
            break;
        if (r == KL_IN_TICK) {
            statusbar_update(ui);
            continue;
        }
        if (r != KL_IN_EVENT)
            continue;
        int np = page;
        if (ev.type == KINDLE_EVENT_SWIPE) {
            np = page + kl_swipe_dir(&ev);
        } else if (ev.type == KINDLE_EVENT_TAP) {
            int x = ev.tap.x, y = ev.tap.y;
            kindle_rect_t hd = kl_list_header(&t.l);
            kindle_rect_t back = kl_back_button(hd);
            kindle_rect_t back_hit = {hd.x, hd.y, back.x + back.w + KL_MARGIN - hd.x, hd.h};
            if (kindle_rect_contains(back_hit, x, y)) {
                ui_press(ui, back);
                break;
            }
            kl_pager_hit_t ph = kl_pager_hit(kl_list_pager(&t.l), x, y);
            if (ph == KL_PAGER_NEXT)
                np = page + 1;
            else if (ph == KL_PAGER_PREV)
                np = page - 1;
        }
        if (np < 0)
            np = 0;
        if (np > t.pages - 1)
            np = t.pages - 1;
        if (np != page) {
            page = np;
            tv_draw(&t, ui, title, subtitle, page);
            ui_full_refresh(ui);
        }
    }
    tv_close(&t);
}

void ui_text_view(kl_ui_t *ui, const char *title, const char *subtitle, const char *text,
                  size_t len, int at_end)
{
    tv_run(ui, title, subtitle, text, len, at_end, 0);
}

void ui_text_view_mono(kl_ui_t *ui, const char *title, const char *subtitle, const char *text,
                       size_t len)
{
    tv_run(ui, title, subtitle, text, len, 0, 1);
}
