/* ui.c — drawing helpers and modal dialogs (see ui.h). */
#define _GNU_SOURCE
#include "ui.h"
#include "util.h"

#include <stdio.h>
#include <string.h>

int ui_text_width(kindle_font_t *f, const char *text)
{
    return kindle_font_measure(f, text ? text : "").width_px;
}

int ui_line_h(kindle_font_t *f)
{
    return kindle_font_measure(f, "").height_px;
}

int ui_text_at(kl_ui_t *ui, kindle_font_t *f, int x, int y, int max_w, const char *text,
               uint8_t gray)
{
    if (!text || !*text || max_w <= 0)
        return 0;
    return kindle_fb_text_clip(ui->fb, x, y, text, f, gray, max_w);
}

int ui_text_in(kl_ui_t *ui, kindle_font_t *f, kindle_rect_t r, int pad, kl_align_t a,
               const char *text, uint8_t gray)
{
    if (!text || !*text)
        return 0;
    kindle_text_metrics_t m = kindle_font_measure(f, text);
    int avail = r.w - 2 * pad;
    if (avail <= 0)
        return 0;
    int tw = m.width_px < avail ? m.width_px : avail;
    int x = r.x + pad;
    if (a == KL_ALIGN_CENTER)
        x = r.x + (r.w - tw) / 2;
    else if (a == KL_ALIGN_RIGHT)
        x = r.x + r.w - pad - tw;
    int y = r.y + (r.h - m.height_px) / 2;
    return kindle_fb_text_clip(ui->fb, x, y, text, f, gray, avail);
}

/* Length in bytes of the longest prefix of s[0..len) that fits max_w,
 * breaking after a space if possible. Always >= 1 code point. */
static size_t wrap_fit(kindle_font_t *f, const char *s, size_t len, int max_w)
{
    char buf[512];
    size_t best_space = 0, last_fit = 0;
    const char *p = s;
    while ((size_t)(p - s) < len) {
        const char *q = p;
        if (!kindle_utf8_next(&q))
            break;
        size_t cand = (size_t)(q - s);
        if (cand >= sizeof buf)
            break;
        memcpy(buf, s, cand);
        buf[cand] = '\0';
        if (kindle_font_measure(f, buf).width_px > max_w)
            break;
        last_fit = cand;
        if (*p == ' ')
            best_space = cand;
        p = q;
    }
    if (last_fit == len)
        return len;
    if (best_space)
        return best_space;
    if (last_fit)
        return last_fit;
    const char *q = s;
    kindle_utf8_next(&q);
    return q > s ? (size_t)(q - s) : 1;
}

int ui_text_wrap(kl_ui_t *ui, kindle_font_t *f, kindle_rect_t r, const char *text, uint8_t gray)
{
    int lh = ui_line_h(f);
    int y = r.y;
    const char *p = text ? text : "";
    while (*p && y + lh <= r.y + r.h) {
        const char *nl = strchr(p, '\n');
        size_t plen = nl ? (size_t)(nl - p) : strlen(p);
        if (plen == 0) {
            y += lh;
        }
        while (plen > 0 && y + lh <= r.y + r.h) {
            size_t n = wrap_fit(f, p, plen, r.w);
            char line[512];
            size_t cl = n < sizeof line ? n : sizeof line - 1;
            memcpy(line, p, cl);
            line[cl] = '\0';
            kl_rstrip(line);
            kindle_fb_text_clip(ui->fb, r.x, y, line, f, gray, r.w);
            y += lh;
            p += n;
            plen -= n;
            while (plen > 0 && *p == ' ') {
                p++;
                plen--;
            }
        }
        if (!nl)
            break;
        p = nl + 1;
    }
    return y;
}

void ui_clear(kl_ui_t *ui, kindle_rect_t r)
{
    kindle_fb_rect(ui->fb, r, KINDLE_WHITE);
}

void ui_button(kl_ui_t *ui, kindle_rect_t r, const char *label, int inverted)
{
    kindle_fb_rect(ui->fb, r, inverted ? KINDLE_BLACK : KINDLE_WHITE);
    kindle_fb_rect_outline(ui->fb, r, 2, KINDLE_BLACK);
    ui_text_in(ui, ui->font_m, r, 8, KL_ALIGN_CENTER, label, inverted ? KINDLE_WHITE : KINDLE_BLACK);
}

void ui_flash(kl_ui_t *ui, kindle_rect_t r)
{
    if (ui->render_only)
        return;
    r = kindle_rect_intersect(r, kindle_fb_bounds(ui->fb));
    for (int y = r.y; y < r.y + r.h; y++)
        for (int x = r.x; x < r.x + r.w; x++)
            kindle_fb_pixel(ui->fb, x, y, (uint8_t)(255 - kindle_fb_get_pixel(ui->fb, x, y)));
    kindle_fb_refresh(ui->fb, r, KINDLE_REFRESH_DU);
}

void ui_header(kl_ui_t *ui, kindle_rect_t r, const char *title, const char *subtitle)
{
    ui_clear(ui, r);
    int sub_w = 0;
    if (subtitle && *subtitle) {
        sub_w = ui_text_width(ui->font_s, subtitle) + KL_MARGIN;
        if (sub_w > r.w / 2)
            sub_w = r.w / 2;
        kindle_rect_t sr = {r.x + r.w - sub_w - KL_MARGIN, r.y, sub_w + KL_MARGIN, r.h};
        ui_text_in(ui, ui->font_s, sr, KL_MARGIN, KL_ALIGN_RIGHT, subtitle, KINDLE_GRAY(5));
    }
    kindle_rect_t tr = {r.x, r.y, r.w - sub_w - KL_MARGIN, r.h};
    ui_text_in(ui, ui->font_l, tr, KL_MARGIN, KL_ALIGN_LEFT, title, KINDLE_BLACK);
    kindle_fb_hline(ui->fb, r.x, r.y + r.h - 2, r.w, KINDLE_BLACK);
    kindle_fb_hline(ui->fb, r.x, r.y + r.h - 1, r.w, KINDLE_BLACK);
}

void ui_header_back(kl_ui_t *ui, kindle_rect_t r, const char *title, const char *subtitle)
{
    kindle_rect_t b = kl_back_button(r);
    kindle_rect_t rest = {b.x + b.w, r.y, r.x + r.w - (b.x + b.w), r.h};
    ui_header(ui, rest, title, subtitle);
    kindle_fb_rect(ui->fb, (kindle_rect_t){r.x, r.y, b.x + b.w - r.x, r.h - 2}, KINDLE_WHITE);
    ui_button(ui, b, "\xe2\x97\x80 Back", 0);
    kindle_fb_hline(ui->fb, r.x, r.y + r.h - 2, r.w, KINDLE_BLACK);
    kindle_fb_hline(ui->fb, r.x, r.y + r.h - 1, r.w, KINDLE_BLACK);
}

void ui_pager(kl_ui_t *ui, kindle_rect_t r, int page, int pages)
{
    ui_clear(ui, r);
    if (r.h <= 0)
        return;
    kindle_fb_hline(ui->fb, r.x, r.y, r.w, KINDLE_GRAY(10));
    char buf[48];
    snprintf(buf, sizeof buf, "Page %d / %d", page + 1, pages < 1 ? 1 : pages);
    ui_text_in(ui, ui->font_s, r, 0, KL_ALIGN_CENTER, buf, KINDLE_BLACK);
    if (page > 0)
        ui_button(ui, kl_pager_prev(r), "\xe2\x97\x80 Prev", 0); /* ◀ */
    if (page < pages - 1)
        ui_button(ui, kl_pager_next(r), "Next \xe2\x96\xb6", 0); /* ▶ */
}

void ui_nav(kl_ui_t *ui, screen_t active)
{
    static const char *const labels[SCREEN_COUNT] = {"Home", "Files", "Settings"};
    kindle_rect_t nav = kl_nav_rect(ui->w, ui->h);
    ui_clear(ui, nav);
    for (int i = 0; i < SCREEN_COUNT; i++) {
        kindle_rect_t b = kl_nav_button(ui->w, ui->h, i);
        int on = (int)active == i;
        if (on)
            kindle_fb_rect(ui->fb, kl_inset(b, 6), KINDLE_BLACK);
        ui_text_in(ui, ui->font_m, b, 4, KL_ALIGN_CENTER, labels[i], on ? KINDLE_WHITE : KINDLE_BLACK);
        if (i > 0)
            kindle_fb_vline(ui->fb, b.x, b.y + 10, b.h - 20, KINDLE_GRAY(8));
    }
    kindle_fb_hline(ui->fb, nav.x, nav.y, nav.w, KINDLE_BLACK);
    kindle_fb_hline(ui->fb, nav.x, nav.y + 1, nav.w, KINDLE_BLACK);
}

void ui_full_refresh(kl_ui_t *ui)
{
    if (ui->render_only)
        return;
    kindle_fb_refresh(ui->fb, kindle_fb_bounds(ui->fb), KINDLE_REFRESH_GC16);
}

void ui_partial_refresh(kl_ui_t *ui, kindle_rect_t r)
{
    if (ui->render_only)
        return;
    kindle_fb_refresh(ui->fb, r, KINDLE_REFRESH_GL16);
}

void ui_dialog_draw(kl_ui_t *ui, const char *title, const char *msg, const char *left,
                    const char *right)
{
    kindle_rect_t d = kl_dialog_rect(ui->w, ui->h);
    kindle_fb_rect(ui->fb, (kindle_rect_t){d.x + 6, d.y + 6, d.w, d.h}, KINDLE_GRAY(4)); /* shadow */
    kindle_fb_rect(ui->fb, d, KINDLE_WHITE);
    kindle_fb_rect_outline(ui->fb, d, 3, KINDLE_BLACK);
    kindle_rect_t tr = {d.x, d.y + 16, d.w, 48};
    ui_text_in(ui, ui->font_l, tr, 24, KL_ALIGN_LEFT, title, KINDLE_BLACK);
    kindle_fb_hline(ui->fb, d.x + 24, d.y + 72, d.w - 48, KINDLE_GRAY(8));
    int btn_top = (left || right) ? kl_dialog_button(ui->w, ui->h, 0).y : d.y + d.h - 16;
    kindle_rect_t mr = {d.x + 24, d.y + 88, d.w - 48, btn_top - 12 - (d.y + 88)};
    ui_text_wrap(ui, ui->font_m, mr, msg, KINDLE_BLACK);
    if (left && right) {
        ui_button(ui, kl_dialog_button(ui->w, ui->h, 0), left, 0);
        ui_button(ui, kl_dialog_button(ui->w, ui->h, 1), right, 1);
    } else if (left || right) {
        kindle_rect_t b0 = kl_dialog_button(ui->w, ui->h, 0), b1 = kl_dialog_button(ui->w, ui->h, 1);
        kindle_rect_t one = {b0.x, b0.y, b1.x + b1.w - b0.x, b0.h};
        ui_button(ui, one, left ? left : right, 0);
    }
}

static void dialog_refresh(kl_ui_t *ui)
{
    if (ui->render_only)
        return;
    kindle_rect_t d = kl_dialog_rect(ui->w, ui->h);
    d.w += 6;
    d.h += 6;
    kindle_fb_refresh(ui->fb, d, KINDLE_REFRESH_GC16);
}

int ui_confirm(kl_ui_t *ui, const char *title, const char *msg, const char *cancel, const char *ok)
{
    ui_dialog_draw(ui, title, msg, cancel, ok);
    dialog_refresh(ui);
    if (!ui->wait)
        return 0;
    for (;;) {
        kindle_event_t ev;
        kl_in_t r = ui->wait(ui, &ev, 120000);
        if (r == KL_IN_TIMEOUT || r == KL_IN_WAKE)
            return 0; /* caller redraws everything */
        if (r == KL_IN_TICK) {
            statusbar_update(ui);
            continue;
        }
        if (ev.type != KINDLE_EVENT_TAP)
            continue;
        int hit = kl_dialog_hit(ui->w, ui->h, ev.tap.x, ev.tap.y);
        if (hit >= 0) {
            ui_flash(ui, kl_dialog_button(ui->w, ui->h, hit));
            return hit;
        }
        if (!kindle_rect_contains(kl_dialog_rect(ui->w, ui->h), ev.tap.x, ev.tap.y))
            return 0; /* tap outside = cancel */
    }
}

void ui_message(kl_ui_t *ui, const char *title, const char *msg, int timeout_ms)
{
    ui_dialog_draw(ui, title, msg, "OK", NULL);
    dialog_refresh(ui);
    if (!ui->wait)
        return;
    for (;;) {
        kindle_event_t ev;
        kl_in_t r = ui->wait(ui, &ev, timeout_ms);
        if (r == KL_IN_TIMEOUT || r == KL_IN_WAKE)
            return;
        if (r == KL_IN_TICK) {
            statusbar_update(ui);
            continue;
        }
        if (ev.type == KINDLE_EVENT_TAP)
            return;
    }
}

void ui_notice(kl_ui_t *ui, const char *title, const char *msg)
{
    kindle_fb_clear(ui->fb, KINDLE_WHITE);
    kindle_rect_t tr = {0, ui->h / 2 - 120, ui->w, 60};
    ui_text_in(ui, ui->font_l, tr, KL_MARGIN, KL_ALIGN_CENTER, title, KINDLE_BLACK);
    kindle_rect_t mr = {64, ui->h / 2 - 40, ui->w - 128, 300};
    ui_text_wrap(ui, ui->font_m, mr, msg, KINDLE_BLACK);
    ui_full_refresh(ui);
}

void ui_draw_sleep(kl_ui_t *ui)
{
    kindle_fb_clear(ui->fb, KINDLE_WHITE);
    kindle_rect_t box = {80, ui->h / 2 - 140, ui->w - 160, 280};
    kindle_fb_rect_outline(ui->fb, box, 4, KINDLE_BLACK);
    kindle_rect_t t = {box.x, box.y + 50, box.w, 60};
    ui_text_in(ui, ui->font_l, t, 16, KL_ALIGN_CENTER, "Sleeping", KINDLE_BLACK);
    kindle_rect_t m = {box.x, box.y + 130, box.w, 40};
    ui_text_in(ui, ui->font_m, m, 16, KL_ALIGN_CENTER, "Press the power button to wake", KINDLE_GRAY(4));
    kindle_rect_t b = {0, ui->h - 80, ui->w, 40};
    ui_text_in(ui, ui->font_s, b, 16, KL_ALIGN_CENTER, "Code Kindling", KINDLE_GRAY(6));
    ui_full_refresh(ui);
}
