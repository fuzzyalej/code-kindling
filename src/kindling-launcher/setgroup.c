/* setgroup.c — shared drawing helpers of the Settings group screens (see setgroup.h). */
#define _GNU_SOURCE
#include "setgroup.h"

#include "util.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

kl_list_layout_t set_layout(const kl_ui_t *ui, int pager)
{
    return kl_list_layout(kl_content_rect(ui->w, ui->h), KL_HEADER_H, pager ? KL_PAGER_H : 0,
                          SET_ROW_H);
}

void set_header(kl_ui_t *ui, const kl_list_layout_t *l, const char *title, const char *subtitle)
{
    ui_clear(ui, l->area);
    ui_header_back(ui, kl_list_header(l), title, subtitle);
}

int set_back_tapped(kl_ui_t *ui, const kl_list_layout_t *l, const kindle_event_t *ev)
{
    if (ev->type != KINDLE_EVENT_TAP)
        return 0;
    kindle_rect_t hd = kl_list_header(l);
    kindle_rect_t b = kl_back_button(hd);
    kindle_rect_t hit = {hd.x, hd.y, b.x + b.w + KL_MARGIN - hd.x, hd.h}; /* >= 60 px tall */
    if (!kindle_rect_contains(hit, ev->tap.x, ev->tap.y))
        return 0;
    ui_press(ui, b);
    return 1;
}

void set_row(kl_ui_t *ui, kindle_rect_t r, const char *label, const char *value, int chevron,
             int enabled)
{
    ui_clear(ui, r);
    int cw = chevron ? 30 : 0;
    int vw = value && *value ? ui_text_width(ui->font_s, value) : 0;
    if (vw > r.w / 2)
        vw = r.w / 2;
    kindle_rect_t lr = {r.x, r.y, r.w - vw - cw - 2 * KL_MARGIN, r.h};
    ui_text_in(ui, ui->font_m, lr, KL_MARGIN, KL_ALIGN_LEFT, label,
               enabled ? KINDLE_BLACK : KINDLE_GRAY(8));
    if (vw) {
        kindle_rect_t vr = {r.x + r.w - KL_MARGIN - cw - vw - 8, r.y, vw + 8, r.h};
        ui_text_in(ui, ui->font_s, vr, 0, KL_ALIGN_RIGHT, value, KINDLE_GRAY(4));
    }
    if (chevron) {
        kindle_rect_t cr = {r.x + r.w - KL_MARGIN - cw, r.y, cw, r.h};
        ui_text_in(ui, ui->font_l, cr, 0, KL_ALIGN_RIGHT, "\xe2\x80\xba", KINDLE_GRAY(5)); /* › */
    }
    ui_row_rule(ui, r);
}

void set_row_toggle(kl_ui_t *ui, kindle_rect_t r, const char *label, int on, const char *detail,
                    int enabled)
{
    char v[160];
    if (detail && *detail)
        snprintf(v, sizeof v, "%s \xc2\xb7 %s", on ? "On" : "Off", detail);
    else
        snprintf(v, sizeof v, "%s", on ? "On" : "Off");
    set_row(ui, r, label, v, 0, enabled);
}

void set_row_stepper(kl_ui_t *ui, kindle_rect_t r, const char *label, const char *value)
{
    ui_clear(ui, r);
    kindle_rect_t m = kl_step_minus(r), p = kl_step_plus(r);
    int vw = value && *value ? ui_text_width(ui->font_m, value) + 2 * KL_MARGIN : 0;
    if (vw > r.w / 3)
        vw = r.w / 3;
    kindle_rect_t lr = {r.x, r.y, m.x - vw - r.x, r.h};
    ui_text_in(ui, ui->font_m, lr, KL_MARGIN, KL_ALIGN_LEFT, label, KINDLE_BLACK);
    if (vw) {
        kindle_rect_t vr = {m.x - vw, r.y, vw, r.h};
        ui_text_in(ui, ui->font_m, vr, KL_MARGIN, KL_ALIGN_RIGHT, value, KINDLE_BLACK);
    }
    ui_button(ui, m, "\xe2\x88\x92", 0); /* − */
    ui_button(ui, p, "+", 0);
    ui_row_rule(ui, r);
}

void set_text_block(kl_ui_t *ui, kindle_rect_t r, const char *text)
{
    ui_clear(ui, r);
    kindle_rect_t t = {r.x + KL_MARGIN, r.y + 8, r.w - 2 * KL_MARGIN, r.h - 16};
    ui_text_wrap(ui, ui->font_s, t, text, KINDLE_GRAY(4));
}

void set_row_push(kl_ui_t *ui, kindle_rect_t r)
{
    if (!ui->render_only)
        kindle_fb_refresh(ui->fb, r, KINDLE_REFRESH_GL16);
}

void set_busy(kl_ui_t *ui, kindle_rect_t r, const char *text)
{
    ui_clear(ui, r);
    kindle_fb_round_rect_outline(ui->fb, kl_inset(r, 8), KINDLE_UI_RADIUS, KINDLE_UI_LINE,
                                 KINDLE_BLACK); /* DU: black only */
    ui_text_in(ui, ui->font_m, r, 20, KL_ALIGN_LEFT, text, KINDLE_BLACK);
    if (!ui->render_only)
        kindle_fb_refresh(ui->fb, r, KINDLE_REFRESH_DU);
}

void set_pause(kl_ui_t *ui, int ms)
{
    if (ui->render_only || !ui->wait)
        return;
    kindle_event_t ev;
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for (;;) {
        clock_gettime(CLOCK_MONOTONIC, &t1);
        long long left = ms - ((long long)(t1.tv_sec - t0.tv_sec) * 1000 +
                               (t1.tv_nsec - t0.tv_nsec) / 1000000);
        if (left <= 0)
            return;
        kl_in_t r = ui->wait(ui, &ev, (int)left);
        if (r == KL_IN_TIMEOUT || r == KL_IN_WAKE)
            return;
        if (r == KL_IN_TICK)
            statusbar_update(ui);
    }
}

kl_action_t set_act(kl_act_type_t t)
{
    kl_action_t a;
    a.type = t;
    a.path[0] = '\0';
    return a;
}
