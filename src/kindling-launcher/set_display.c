/*
 * set_display.c — Settings > Display.
 *
 *   Frontlight 40%     [−] [##########] [+]    writes powerd's control file
 *   Sleep screen       Graffiti                 cycles Graffiti -> Book cover
 *                                               -> Blank (KINDLING_SLEEP_SCREEN)
 *
 * Book cover shows " · none saved yet" while the last book has no
 * <key>-sleep.pgm (the reader saves it; see sleepprefs.h).
 */
#define _GNU_SOURCE
#include "setgroup.h"
#include "paths.h"
#include "sleepscreen.h"
#include "setconf.h"
#include "system.h"
#include "util.h"

#include <limits.h>

#include <stdio.h>
#include <string.h>

enum { ROW_FRONTLIGHT = 0, ROW_SLEEP, ROW_COUNT };

#define SEG_RADIUS 4 /* frontlight segments */

typedef struct {
    int frontlight; /* 0..100, -1 unknown */
    kl_sleep_style_t sleep;
    int cover_saved; /* the last book's -sleep.pgm exists */
} disp_t;

static kl_sleep_style_t sleep_style_get(void)
{
    char v[32];
    return kl_sleep_style_parse(kl_setting_get("KINDLING_SLEEP_SCREEN", v, sizeof v) == 0 ? v
                                                                                        : NULL);
}

/* The sleep screen would show a book cover now (no book open: last-book's). */
static int last_cover_saved(void)
{
    char conf[] = "KINDLING_SLEEP_SCREEN=cover\n", last[PATH_MAX + 32], path[PATH_MAX];
    static kl_sleep_plan_t p;
    const char *lb = NULL;
    if (kl_snprintf(path, sizeof path, "%s/last-book", kl_kindling_dir()) == 0 &&
        kl_read_file(path, last, sizeof last) >= 0)
        lb = last;
    kl_sleep_plan(kl_kindling_dir(), conf, NULL, lb, &p);
    return p.style == KL_SLEEP_COVER;
}

static void disp_summary(void *p, char *buf, size_t n)
{
    (void)p;
    int fl = sys_frontlight_get();
    const char *st = kl_sleep_style_label(sleep_style_get());
    if (fl >= 0)
        snprintf(buf, n, "Light %d%% \xc2\xb7 %s", fl, st);
    else
        snprintf(buf, n, "Light \xc2\xb7 %s", st);
}

static void disp_enter(void *p)
{
    disp_t *s = p;
    s->frontlight = sys_frontlight_get();
    s->sleep = sleep_style_get();
    s->cover_saved = last_cover_saved();
}

static void draw_sleep(disp_t *s, kl_ui_t *ui, kindle_rect_t r)
{
    char v[64];
    snprintf(v, sizeof v, "%s%s", kl_sleep_style_label(s->sleep),
             s->sleep == KL_SLEEP_COVER && !s->cover_saved ? " \xc2\xb7 none saved yet" : "");
    set_row(ui, r, "Sleep screen", v, 0, 1);
}

/* One bar segment: fill 2 = black, 1 = left half black (the odd 5 %),
 * 0 = outline only (kl_fl_seg_fill). */
static void draw_segment(kl_ui_t *ui, kindle_rect_t seg, int fill)
{
    if (fill == 2) {
        kindle_fb_round_rect(ui->fb, seg, SEG_RADIUS, KINDLE_BLACK);
        return;
    }
    kindle_fb_round_rect_outline(ui->fb, seg, SEG_RADIUS, KINDLE_UI_LINE, KINDLE_BLACK);
    if (fill == 1) {
        kindle_rect_t h = {seg.x, seg.y, seg.w / 2, seg.h};
        kindle_fb_round_rect(ui->fb, h, SEG_RADIUS, KINDLE_BLACK);
        /* square inner edge */
        kindle_fb_rect(ui->fb, (kindle_rect_t){h.x + h.w - SEG_RADIUS, h.y, SEG_RADIUS, h.h},
                       KINDLE_BLACK);
    }
}

static void draw_frontlight(disp_t *s, kl_ui_t *ui, kindle_rect_t r)
{
    ui_clear(ui, r);
    char label[48];
    if (s->frontlight >= 0)
        snprintf(label, sizeof label, "Frontlight %d%%", s->frontlight);
    else
        snprintf(label, sizeof label, "Frontlight");
    kindle_rect_t lr = {r.x, r.y, kl_fl_minus(r).x - r.x, r.h};
    ui_text_in(ui, ui->font_m, lr, KL_MARGIN, KL_ALIGN_LEFT, label, KINDLE_BLACK);
    ui_button(ui, kl_fl_minus(r), "\xe2\x88\x92", 0); /* − */
    ui_button(ui, kl_fl_plus(r), "+", 0);
    for (int i = 0; i < KL_FL_SEGS; i++) {
        kindle_rect_t seg = kl_fl_segment(r, i);
        seg.y += 10;
        seg.h -= 20;
        draw_segment(ui, seg, kl_fl_seg_fill(s->frontlight, i));
    }
    ui_row_rule(ui, r);
}

static void disp_draw(void *p, kl_ui_t *ui)
{
    disp_t *s = p;
    kl_list_layout_t l = set_layout(ui, 0);
    set_header(ui, &l, set_group_display.name, NULL);
    draw_frontlight(s, ui, kl_list_row(&l, ROW_FRONTLIGHT));
    draw_sleep(s, ui, kl_list_row(&l, ROW_SLEEP));
    kindle_rect_t note = kl_list_row(&l, ROW_COUNT);
    note.h = 2 * SET_ROW_H;
    set_text_block(ui, note,
                   "Book cover: the book open in the reader, else the last one opened. "
                   "The reader saves a cover the first time it opens a book.");
}

static kl_action_t disp_handle(void *p, kl_ui_t *ui, const kindle_event_t *ev)
{
    disp_t *s = p;
    kl_list_layout_t l = set_layout(ui, 0);
    if (set_back_tapped(ui, &l, ev))
        return set_act(KL_ACT_BACK);
    if (ev->type != KINDLE_EVENT_TAP)
        return set_act(KL_ACT_NONE);
    int row = kl_list_row_hit(&l, ev->tap.x, ev->tap.y);
    if (row == ROW_SLEEP) {
        kindle_rect_t rr = kl_list_row(&l, row);
        ui_flash(ui, rr);
        kl_sleep_style_t next = kl_sleep_style_next(s->sleep);
        if (kl_setting_set("KINDLING_SLEEP_SCREEN", kl_sleep_style_key(next), KL_VAL_WORD) < 0) {
            ui_message(ui, "Sleep screen", "Could not save the setting.", 6000);
            return set_act(KL_ACT_REDRAW);
        }
        s->sleep = next;
        s->cover_saved = last_cover_saved();
        fprintf(stderr, "kindling-launcher: settings: display: sleep screen %s\n",
                kl_sleep_style_key(next));
        draw_sleep(s, ui, rr);
        set_row_push(ui, rr);
        return set_act(KL_ACT_NONE);
    }
    if (row != ROW_FRONTLIGHT)
        return set_act(KL_ACT_NONE);
    kindle_rect_t rr = kl_list_row(&l, row);
    int nl = kl_fl_hit(rr, ev->tap.x, ev->tap.y, s->frontlight < 0 ? 0 : s->frontlight);
    if (nl < 0)
        return set_act(KL_ACT_NONE);
    if (sys_frontlight_set(nl) < 0) {
        ui_message(ui, "Frontlight", "Could not write the frontlight control file.", 6000);
        return set_act(KL_ACT_REDRAW);
    }
    s->frontlight = nl;
    fprintf(stderr, "kindling-launcher: settings: display: frontlight %d\n", nl);
    draw_frontlight(s, ui, rr);
    set_row_push(ui, rr);
    return set_act(KL_ACT_NONE);
}

/* The sleep screens, with and without the owner band (the real settings'
 * one is main.c's "sleep" shot). Owner line from settings.conf, else a sample. */
static void render_sleep_shots(kl_ui_t *ui, kl_shot_fn shot, void *ctx)
{
    static kl_sleep_plan_t real, p;
    char conf[8192], last[4200], path[4200];
    const char *dir = kl_kindling_dir();
    snprintf(path, sizeof path, "%s/settings.conf", dir);
    const char *c = kl_read_file(path, conf, sizeof conf) >= 0 ? conf : NULL;
    snprintf(path, sizeof path, "%s/last-book", dir);
    const char *lb = kl_read_file(path, last, sizeof last) >= 0 ? last : NULL;
    kl_sleep_plan(dir, "KINDLING_SLEEP_SCREEN=cover\n", NULL, lb, &real);
    kl_sleep_plan(dir, c, NULL, lb, &p);
    char owner[sizeof p.owner];
    kl_strlcpy(owner, p.owner, sizeof owner);
    if (!owner[0])
        kl_owner_line("Owner", "+45 00 00 00 00", NULL, owner, sizeof owner);
    static const struct { kl_sleep_style_t style; int band; const char *name; } shots[] = {
        {KL_SLEEP_GRAFFITI, 0, "sleep-graffiti"}, {KL_SLEEP_GRAFFITI, 1, "sleep-graffiti-owner"},
        {KL_SLEEP_COVER, 0, "sleep-cover"},       {KL_SLEEP_COVER, 1, "sleep-cover-owner"},
        {KL_SLEEP_BLANK, 0, "sleep-blank"},       {KL_SLEEP_BLANK, 1, "sleep-blank-owner"},
    };
    for (size_t i = 0; i < KL_ARRAY_LEN(shots); i++) {
        memset(&p, 0, sizeof p);
        p.style = shots[i].style;
        if (p.style == KL_SLEEP_COVER) {
            if (real.style != KL_SLEEP_COVER)
                continue; /* no saved cover in the fixture */
            kl_strlcpy(p.cover, real.cover, sizeof p.cover);
        }
        if (shots[i].band)
            kl_strlcpy(p.owner, owner, sizeof p.owner);
        kl_sleep_draw_plan(ui->fb, ui->font_s, &p);
        shot(ui, shots[i].name, ctx);
    }
}

static void disp_render(void *p, kl_ui_t *ui, kl_shot_fn shot, void *ctx)
{
    disp_enter(p);
    disp_draw(p, ui);
    shot(ui, "settings-display", ctx);
    render_sleep_shots(ui, shot, ctx);
}

const set_group_t set_group_display = {
    .name = "Display",
    .state_size = sizeof(disp_t),
    .summary = disp_summary,
    .enter = disp_enter,
    .draw = disp_draw,
    .handle = disp_handle,
    .render = disp_render,
};
