/*
 * set_reading.c — Settings > Reading: the reader's defaults, written into the
 * reader's own file (<storage>/kindling/reader/settings.conf, keys SIZE,
 * FACE, FULL_EVERY), one key at a time (kl_conf_file_set keeps the others:
 * the reader rewrites the file with all three, see kindling-reader/store.h).
 *
 *   Text size          Size 3          [−] [+]     SIZE = index 0..5
 *   Typeface           Literata                    cycles Literata <-> Inter
 *   ┌ sample: "The quick brown fox…" in the face and size ┐  (3 rows)
 *   Full refresh every 6 pages                     cycles 1, 3, 6, 10, 20, Never
 *
 * The sample font (rd_font_dir()/<Face>-Regular.ttf at rd_size_px[size]) is
 * loaded when the screen opens or the size/face changes and freed on Back;
 * if it can't be loaded the UI font is used with "(font missing)".
 */
#define _GNU_SOURCE
#include "setgroup.h"
#include "paths.h"
#include "setconf.h"
#include "sleepprefs.h"
#include "../kindling-reader/style.h" /* the reader's size ladder and faces (rd_style.o) */
#include "util.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

enum { ROW_SIZE = 0, ROW_FACE, ROW_SAMPLE, ROW_SAMPLE_ROWS = 3, ROW_FULL = ROW_SAMPLE + 3 };

#define SAMPLE_TEXT "The quick brown fox jumps over the lazy dog."

typedef struct {
    int size_idx;   /* 0..RD_SIZE_COUNT-1 */
    rd_face_t face;
    int full_every; /* -1 unset (6), 0 never, 1..100 */
    kindle_font_t *sample;
    int sample_size_idx;
    rd_face_t sample_face;
} reading_t;

static void reading_load(reading_t *s)
{
    const char *path = kl_reader_settings_path();
    char v[32];
    s->size_idx = RD_SIZE_DEFAULT;
    s->face = RD_FACE_LITERATA;
    s->full_every = -1;
    char *end;
    if (kl_conf_file_get(path, "SIZE", v, sizeof v) == 0) {
        long x = strtol(v, &end, 10);
        if (end != v && !*end)
            s->size_idx = rd_size_clamp((int)(x < -1 ? -1 : x > 99 ? 99 : x));
    }
    rd_face_t f;
    if (kl_conf_file_get(path, "FACE", v, sizeof v) == 0 && rd_face_from_key(v, &f) == 0)
        s->face = f;
    if (kl_conf_file_get(path, "FULL_EVERY", v, sizeof v) == 0) {
        long x = strtol(v, &end, 10);
        if (end != v && !*end && x >= 0 && x <= 100)
            s->full_every = (int)x;
    }
}

static int full_every_value(const reading_t *s)
{
    return s->full_every < 0 ? 6 : s->full_every; /* the reader's default */
}

static void full_every_label(int n, char *buf, size_t len)
{
    if (n == 0)
        snprintf(buf, len, "Never");
    else
        snprintf(buf, len, "%d page%s", n, n == 1 ? "" : "s");
}

static void reading_summary(void *p, char *buf, size_t n)
{
    reading_t *s = p;
    reading_load(s);
    int fe = full_every_value(s);
    char fes[32];
    if (fe == 0)
        snprintf(fes, sizeof fes, "Never");
    else
        snprintf(fes, sizeof fes, "%d pp", fe);
    snprintf(buf, n, "Size %d \xc2\xb7 %s \xc2\xb7 %s", s->size_idx + 1, rd_face_name(s->face), fes);
}

static void sample_free(reading_t *s)
{
    if (s->sample)
        kindle_font_free(s->sample);
    s->sample = NULL;
}

static void sample_load(reading_t *s)
{
    if (s->sample && s->sample_size_idx == s->size_idx && s->sample_face == s->face)
        return;
    sample_free(s);
    char path[PATH_MAX];
    if (kl_snprintf(path, sizeof path, "%s/%s-Regular.ttf", rd_font_dir(),
                    rd_face_name(s->face)) == 0)
        s->sample = kindle_font_load(path, rd_size_px[s->size_idx]);
    s->sample_size_idx = s->size_idx;
    s->sample_face = s->face;
}

static void reading_enter(void *p)
{
    reading_t *s = p;
    sample_free(s);
    reading_load(s);
}

static void draw_size(reading_t *s, kl_ui_t *ui, kindle_rect_t r)
{
    char v[32];
    snprintf(v, sizeof v, "Size %d", s->size_idx + 1);
    set_row_stepper(ui, r, "Text size", v);
}

static void draw_face(reading_t *s, kl_ui_t *ui, kindle_rect_t r)
{
    set_row(ui, r, "Typeface", rd_face_name(s->face), 0, 1);
}

static void draw_full(reading_t *s, kl_ui_t *ui, kindle_rect_t r)
{
    char v[32];
    full_every_label(full_every_value(s), v, sizeof v);
    set_row(ui, r, "Full refresh every", v, 0, 1);
}

static kindle_rect_t sample_rect(const kl_list_layout_t *l)
{
    kindle_rect_t r = kl_list_row(l, ROW_SAMPLE);
    r.h = ROW_SAMPLE_ROWS * SET_ROW_H;
    return r;
}

/* The sample, wrapped in the reader's face and size inside a light frame. */
static void draw_sample(reading_t *s, kl_ui_t *ui, kindle_rect_t r)
{
    ui_clear(ui, r);
    sample_load(s);
    kindle_rect_t box = {r.x + KL_MARGIN, r.y + 8, r.w - 2 * KL_MARGIN, r.h - 16};
    kindle_fb_round_rect_outline(ui->fb, box, KL_CARD_RADIUS, KINDLE_UI_LINE, KINDLE_UI_EDGE);
    kindle_font_t *f = s->sample ? s->sample : ui->font_m;
    const char *text = s->sample ? SAMPLE_TEXT : SAMPLE_TEXT " (font missing)";
    kindle_rect_t t = {box.x + 24, box.y + 16, box.w - 48, box.h - 32};
    ui_text_wrap(ui, f, t, text, KINDLE_BLACK);
    ui_row_rule(ui, r);
}

static void reading_draw(void *p, kl_ui_t *ui)
{
    reading_t *s = p;
    kl_list_layout_t l = set_layout(ui, 0);
    set_header(ui, &l, set_group_reading.name, "Defaults of the reader");
    draw_size(s, ui, kl_list_row(&l, ROW_SIZE));
    draw_face(s, ui, kl_list_row(&l, ROW_FACE));
    draw_sample(s, ui, sample_rect(&l));
    draw_full(s, ui, kl_list_row(&l, ROW_FULL));
}

/* mkdir <kindling>/reader, then the one key. 0 / -1 (message shown). */
static int reading_set(kl_ui_t *ui, const char *key, const char *value)
{
    char dir[PATH_MAX];
    if (kl_snprintf(dir, sizeof dir, "%s/reader", kl_kindling_dir()) == 0 &&
        (mkdir(kl_kindling_dir(), 0755) == 0 || errno == EEXIST) &&
        (mkdir(dir, 0755) == 0 || errno == EEXIST) &&
        kl_conf_file_set(kl_reader_settings_path(), key, value, KL_VAL_WORD) == 0) {
        fprintf(stderr, "kindling-launcher: settings: reading: %s=%s\n", key, value);
        return 0;
    }
    ui_message(ui, "Reading", "Could not save the reader's settings.", 6000);
    return -1;
}

static kl_action_t reading_handle(void *p, kl_ui_t *ui, const kindle_event_t *ev)
{
    reading_t *s = p;
    kl_list_layout_t l = set_layout(ui, 0);
    if (set_back_tapped(ui, &l, ev)) {
        sample_free(s);
        return set_act(KL_ACT_BACK);
    }
    if (ev->type != KINDLE_EVENT_TAP)
        return set_act(KL_ACT_NONE);
    int row = kl_list_row_hit(&l, ev->tap.x, ev->tap.y);
    kindle_rect_t rr = kl_list_row(&l, row < 0 ? 0 : row);
    char v[32];
    if (row == ROW_SIZE) {
        int d = 0;
        if (kindle_rect_contains(kl_step_plus(rr), ev->tap.x, ev->tap.y))
            d = +1;
        else if (kindle_rect_contains(kl_step_minus(rr), ev->tap.x, ev->tap.y))
            d = -1;
        int ni = rd_size_clamp(s->size_idx + d);
        if (!d || ni == s->size_idx)
            return set_act(KL_ACT_NONE);
        ui_press(ui, d > 0 ? kl_step_plus(rr) : kl_step_minus(rr));
        snprintf(v, sizeof v, "%d", ni);
        if (reading_set(ui, "SIZE", v) < 0)
            return set_act(KL_ACT_REDRAW);
        s->size_idx = ni;
    } else if (row == ROW_FACE) {
        ui_flash(ui, rr);
        rd_face_t nf = (rd_face_t)((s->face + 1) % RD_FACE_COUNT);
        if (reading_set(ui, "FACE", rd_face_key(nf)) < 0)
            return set_act(KL_ACT_REDRAW);
        s->face = nf;
    } else if (row == ROW_FULL) {
        ui_flash(ui, rr);
        int nf = kl_full_every_next(full_every_value(s));
        snprintf(v, sizeof v, "%d", nf);
        if (reading_set(ui, "FULL_EVERY", v) < 0)
            return set_act(KL_ACT_REDRAW);
        s->full_every = nf;
        draw_full(s, ui, rr);
        set_row_push(ui, rr);
        return set_act(KL_ACT_NONE);
    } else {
        return set_act(KL_ACT_NONE);
    }
    /* size or face: that row and the sample */
    if (row == ROW_SIZE)
        draw_size(s, ui, rr);
    else
        draw_face(s, ui, rr);
    set_row_push(ui, rr);
    kindle_rect_t sr = sample_rect(&l);
    draw_sample(s, ui, sr);
    set_row_push(ui, sr);
    return set_act(KL_ACT_NONE);
}

static void reading_render(void *p, kl_ui_t *ui, kl_shot_fn shot, void *ctx)
{
    reading_t *s = p;
    reading_enter(s);
    reading_draw(s, ui);
    shot(ui, "settings-reading", ctx);
    sample_free(s);
}

const set_group_t set_group_reading = {
    .name = "Reading",
    .state_size = sizeof(reading_t),
    .summary = reading_summary,
    .enter = reading_enter,
    .draw = reading_draw,
    .handle = reading_handle,
    .render = reading_render,
};
