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
 *   Book languages     English, Spanish  ›         nested screen (Get Books)
 *   Sources            6 of 8 on         ›         nested screen (Get Books)
 *
 * The sample font (rd_font_dir()/<Face>-Regular.ttf at rd_size_px[size]) is
 * loaded when the screen opens or the size/face changes and freed on Back;
 * if it can't be loaded the UI font is used with "(font missing)".
 *
 * Book languages and Sources (Get Books) open a nested screen inside this
 * group (Back returns to Reading): one On/Off row per fk_book_langs[] /
 * fk_sources[] entry; a tap toggles and saves at once. Languages go to
 * settings.conf as KINDLING_BOOK_LANGUAGES='en,es' (codes in table order; the
 * last ticked one can't be turned off), sources to <kindling>/sources.txt
 * (fk_sources_save). The first time a nested screen opens with its key / file
 * missing (and <storage>/kindling there), the presets are written.
 */
#define _GNU_SOURCE
#include "setgroup.h"
#include "paths.h"
#include "setconf.h"
#include "sleepprefs.h"
#include "../kindling-reader/style.h" /* the reader's size ladder and faces (rd_style.o) */
#include "util.h"
#include "srctab.h" /* kindling-fetch's source table and book languages (fk_srctab.o) */

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum { ROW_SIZE = 0, ROW_FACE, ROW_SAMPLE, ROW_SAMPLE_ROWS = 3, ROW_FULL = ROW_SAMPLE + 3,
       ROW_LANGS, ROW_SOURCES };
enum { SUB_NONE = 0, SUB_LANGS, SUB_SOURCES };

#define SAMPLE_TEXT "The quick brown fox jumps over the lazy dog."

typedef struct {
    int size_idx;   /* 0..RD_SIZE_COUNT-1 */
    rd_face_t face;
    int full_every; /* -1 unset (6), 0 never, 1..100 */
    kindle_font_t *sample;
    int sample_size_idx;
    rd_face_t sample_face;
    int sub;                /* SUB_*: the nested screen shown */
    int lang_on[FK_LANG_MAX]; /* per fk_book_langs[] */
    int src_on[FK_SRC_MAX];   /* per fk_sources[] */
} reading_t;

/* ---- Book languages and Sources (Get Books) ---- */

static void langs_load(reading_t *s)
{
    char v[128], codes[FK_LANG_MAX][3];
    int n = 0;
    if (kl_setting_get("KINDLING_BOOK_LANGUAGES", v, sizeof v) == 0)
        n = fk_langs_parse(v, codes, FK_LANG_MAX);
    if (n == 0)
        n = fk_langs_parse(FK_LANGS_DEFAULT, codes, FK_LANG_MAX);
    for (int i = 0; i < FK_LANG_MAX; i++)
        s->lang_on[i] = 0;
    for (int i = 0; i < fk_nbook_langs; i++)
        for (int j = 0; j < n; j++)
            if (!strcmp(codes[j], fk_book_langs[i].code))
                s->lang_on[i] = 1;
}

/* "en,es": the ticked codes in table order. */
static void langs_codes(const int on[FK_LANG_MAX], char *buf, size_t n)
{
    size_t o = 0;
    buf[0] = '\0';
    for (int i = 0; i < fk_nbook_langs && o + 4 < n; i++)
        if (on[i])
            o += (size_t)snprintf(buf + o, n - o, "%s%s", o ? "," : "", fk_book_langs[i].code);
}

static const char *sources_path(char *buf, size_t n)
{
    if (kl_snprintf(buf, n, "%s/sources.txt", kl_kindling_dir()) < 0)
        return NULL;
    return buf;
}

static void sources_load(reading_t *s)
{
    char p[PATH_MAX];
    if (!sources_path(p, sizeof p) || fk_sources_load(p, s->src_on) < 0)
        fk_sources_load("", s->src_on); /* the defaults */
}

static int kindling_dir_exists(void)
{
    struct stat st;
    return stat(kl_kindling_dir(), &st) == 0 && S_ISDIR(st.st_mode);
}

/* First open of a nested screen: write the presets when missing. */
static void presets_write(int sub)
{
    if (!kindling_dir_exists())
        return;
    if (sub == SUB_LANGS) {
        char v[128];
        if (kl_setting_get("KINDLING_BOOK_LANGUAGES", v, sizeof v) < 0 &&
            kl_setting_set("KINDLING_BOOK_LANGUAGES", FK_LANGS_DEFAULT, KL_VAL_TEXT) == 0)
            fprintf(stderr, "kindling-launcher: settings: reading: languages %s (preset)\n",
                    FK_LANGS_DEFAULT);
    } else {
        char p[PATH_MAX];
        int on[FK_SRC_MAX];
        if (sources_path(p, sizeof p) && access(p, F_OK) != 0 && errno == ENOENT &&
            fk_sources_load(p, on) == 0 && fk_sources_save(p, on) == 0)
            fprintf(stderr, "kindling-launcher: settings: reading: sources preset\n");
    }
}

static void langs_value(const reading_t *s, char *buf, size_t n)
{
    size_t o = 0;
    buf[0] = '\0';
    for (int i = 0; i < fk_nbook_langs && o < n; i++)
        if (s->lang_on[i])
            o += (size_t)snprintf(buf + o, n - o, "%s%s", o ? ", " : "", fk_book_langs[i].name);
}

static void sources_value(const reading_t *s, char *buf, size_t n)
{
    int on = 0;
    for (int i = 0; i < fk_nsources; i++)
        on += s->src_on[i] != 0;
    snprintf(buf, n, "%d of %d on", on, fk_nsources);
}

static const char *source_detail(int i)
{
    if (!fk_sources[i].on_default)
        return "Off by default \xc2\xb7 papers";
    return fk_sources[i].can_search ? "Search" : "Browse only";
}

static void draw_sub_row(reading_t *s, kl_ui_t *ui, const kl_list_layout_t *l, int i)
{
    kindle_rect_t r = kl_list_row(l, i);
    if (s->sub == SUB_LANGS)
        set_row_toggle(ui, r, fk_book_langs[i].name, s->lang_on[i], NULL, 1);
    else
        set_row_toggle(ui, r, fk_sources[i].name, s->src_on[i], source_detail(i), 1);
}

static void sub_draw(reading_t *s, kl_ui_t *ui)
{
    kl_list_layout_t l = set_layout(ui, 0);
    if (s->sub == SUB_LANGS) {
        set_header(ui, &l, "Book languages", "Get Books searches in these");
        for (int i = 0; i < fk_nbook_langs; i++)
            draw_sub_row(s, ui, &l, i);
    } else {
        set_header(ui, &l, "Sources", "Where Get Books looks");
        for (int i = 0; i < fk_nsources; i++)
            draw_sub_row(s, ui, &l, i);
    }
}

static void sub_open(reading_t *s, kl_ui_t *ui, int sub)
{
    if (!ui->render_only)
        presets_write(sub);
    s->sub = sub;
    langs_load(s);
    sources_load(s);
    fprintf(stderr, "kindling-launcher: settings: reading: %s\n",
            sub == SUB_LANGS ? "book languages" : "sources");
}

static kl_action_t sub_handle(reading_t *s, kl_ui_t *ui, const kindle_event_t *ev)
{
    kl_list_layout_t l = set_layout(ui, 0);
    if (set_back_tapped(ui, &l, ev)) {
        s->sub = SUB_NONE;
        return set_act(KL_ACT_REDRAW);
    }
    if (ev->type != KINDLE_EVENT_TAP)
        return set_act(KL_ACT_NONE);
    int row = kl_list_row_hit(&l, ev->tap.x, ev->tap.y);
    int n = s->sub == SUB_LANGS ? fk_nbook_langs : fk_nsources;
    if (row < 0 || row >= n)
        return set_act(KL_ACT_NONE);
    kindle_rect_t rr = kl_list_row(&l, row);
    ui_flash(ui, rr);
    if (s->sub == SUB_LANGS) {
        int on[FK_LANG_MAX];
        memcpy(on, s->lang_on, sizeof on);
        on[row] = !on[row];
        char codes[64];
        langs_codes(on, codes, sizeof codes);
        if (!codes[0]) {
            fprintf(stderr, "kindling-launcher: settings: reading: languages: keep at least one\n");
            ui_message(ui, "Book languages", "Keep at least one language.", 4000);
            return set_act(KL_ACT_REDRAW);
        }
        if (kl_setting_set("KINDLING_BOOK_LANGUAGES", codes, KL_VAL_TEXT) < 0) {
            ui_message(ui, "Book languages", "Could not save the book languages.", 6000);
            return set_act(KL_ACT_REDRAW);
        }
        memcpy(s->lang_on, on, sizeof on);
        fprintf(stderr, "kindling-launcher: settings: reading: languages %s\n", codes);
    } else {
        char p[PATH_MAX];
        int on[FK_SRC_MAX];
        int ok = sources_path(p, sizeof p) != NULL &&
                 (mkdir(kl_kindling_dir(), 0755) == 0 || errno == EEXIST) &&
                 fk_sources_load(p, on) == 0;
        if (ok) {
            on[row] = !on[row];
            ok = fk_sources_save(p, on) == 0;
        }
        if (!ok) {
            ui_message(ui, "Sources", "Could not save the sources.", 6000);
            return set_act(KL_ACT_REDRAW);
        }
        memcpy(s->src_on, on, sizeof on);
        fprintf(stderr, "kindling-launcher: settings: reading: source %s %s\n",
                fk_sources[row].id, on[row] ? "on" : "off");
    }
    draw_sub_row(s, ui, &l, row);
    set_row_push(ui, rr);
    return set_act(KL_ACT_NONE);
}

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
    s->sub = SUB_NONE;
    langs_load(s);
    sources_load(s);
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

static void draw_langs(reading_t *s, kl_ui_t *ui, kindle_rect_t r)
{
    char v[128];
    langs_value(s, v, sizeof v);
    set_row(ui, r, "Book languages", v, 1, 1);
}

static void draw_sources(reading_t *s, kl_ui_t *ui, kindle_rect_t r)
{
    char v[32];
    sources_value(s, v, sizeof v);
    set_row(ui, r, "Sources", v, 1, 1);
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
    if (s->sub != SUB_NONE) {
        sub_draw(s, ui);
        return;
    }
    kl_list_layout_t l = set_layout(ui, 0);
    set_header(ui, &l, set_group_reading.name, "Defaults of the reader");
    draw_size(s, ui, kl_list_row(&l, ROW_SIZE));
    draw_face(s, ui, kl_list_row(&l, ROW_FACE));
    draw_sample(s, ui, sample_rect(&l));
    draw_full(s, ui, kl_list_row(&l, ROW_FULL));
    draw_langs(s, ui, kl_list_row(&l, ROW_LANGS));
    draw_sources(s, ui, kl_list_row(&l, ROW_SOURCES));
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
    if (s->sub != SUB_NONE)
        return sub_handle(s, ui, ev);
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
    } else if (row == ROW_LANGS || row == ROW_SOURCES) {
        ui_flash(ui, rr);
        sub_open(s, ui, row == ROW_LANGS ? SUB_LANGS : SUB_SOURCES);
        return set_act(KL_ACT_REDRAW);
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
    static const struct { int sub; const char *name; } subs[] = {
        {SUB_LANGS, "settings-book-languages"}, {SUB_SOURCES, "settings-sources"}};
    for (size_t i = 0; i < KL_ARRAY_LEN(subs); i++) {
        sub_open(s, ui, subs[i].sub);
        sub_draw(s, ui);
        shot(ui, subs[i].name, ctx);
    }
    s->sub = SUB_NONE;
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
