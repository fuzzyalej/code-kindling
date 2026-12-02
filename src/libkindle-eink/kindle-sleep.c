/*
 * kindle-sleep.c — the shared sleep screen (launcher and reader): punk
 * graffiti slogans, a different one on every suspend.
 *
 * The screens are pre-rendered text grids (kindle-sleep-art.h, generated
 * by tools/gen-sleep-art.py from assets/sleep-slogans.txt) drawn with the
 * 1-bit 12x24 cell font of the boot splash (kindle-cellfont.h, a copy of
 * src/kindling-splash/font.h). Pure black and white: crisp on e-ink, no
 * FreeType. Draws into the framebuffer only; the caller refreshes (GC16).
 *
 * Also the pieces of the other sleep screens chosen in Settings: a
 * full-screen PGM (the reader's saved book cover) and the owner band (text
 * in a FreeType font given by the caller).
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "kindle-eink.h"
#include "kindle-cellfont.h"
#include "kindle-sleep-art.h"

int kindle_sleep_count(void)
{
    return SLEEP_ART_COUNT;
}

const char *kindle_sleep_slogan(int i)
{
    return i >= 0 && i < SLEEP_ART_COUNT ? sleep_art_slogans[i] : NULL;
}

int kindle_sleep_state_path(char *buf, size_t n)
{
    const char *p = getenv("KINDLING_SLEEP_STATE");
    int r;
    if (p && *p) {
        r = snprintf(buf, n, "%s", p);
    } else {
        const char *s = getenv("KINDLING_STORAGE");
        r = snprintf(buf, n, "%s/kindling/sleep-slogan", s && *s ? s : "/mnt/storage");
    }
    return r < 0 || (size_t)r >= n ? -1 : 0;
}

/* The index in path, or -1 (missing, unreadable, garbage). */
static int read_index(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return -1;
    char line[32];
    int v = -1;
    if (fgets(line, sizeof line, f)) {
        char *end;
        errno = 0;
        long l = strtol(line, &end, 10);
        if (end != line && !errno && l >= 0 && l < 1000000 && (*end == '\n' || !*end))
            v = (int)l;
    }
    fclose(f);
    return v;
}

static int write_index(const char *path, int v)
{
    char tmp[1100];
    int r = snprintf(tmp, sizeof tmp, "%s.tmp", path);
    if (r < 0 || (size_t)r >= sizeof tmp)
        return -1;
    FILE *f = fopen(tmp, "w");
    if (!f)
        return -1;
    int ok = fprintf(f, "%d\n", v) > 0;
    ok = (fclose(f) == 0) && ok;
    if (!ok || rename(tmp, path) != 0) {
        unlink(tmp);
        return -1;
    }
    return 0;
}

int kindle_sleep_next(const char *state_path)
{
    static int last = -1; /* this process's rotation, if the file fails */
    char buf[1024];
    if (!state_path) {
        if (kindle_sleep_state_path(buf, sizeof buf) == 0)
            state_path = buf;
    }
    int prev = state_path ? read_index(state_path) : -1;
    if (prev < 0)
        prev = last;
    int next = (prev + 1) % SLEEP_ART_COUNT;
    if (state_path)
        write_index(state_path, next);
    last = next;
    return next;
}

/* The fat marker stroke of the lettering: every glyph pixel grown by
 * FAT_X px to the right and FAT_Y px down (2-3 px strokes become 4-5 px:
 * spray paint rather than line art, and bolder on e-ink). */
#define FAT_X 2
#define FAT_Y 1

static void draw_cell(kindle_fb_t *fb, int x, int y, unsigned char ch, int fat)
{
    if (ch <= FONT_FIRST || ch > FONT_LAST) /* space or not drawable */
        return;
    const uint16_t *g = font_glyphs[ch - FONT_FIRST];
    for (int gy = 0; gy < FONT_H; gy++) {
        uint16_t bits = g[gy];
        for (int gx = 0; bits && gx < FONT_W; gx++) {
            /* runs of set bits as one hline each */
            if (!(bits & (0x800u >> gx)))
                continue;
            int run = 0;
            while (gx + run < FONT_W && (bits & (0x800u >> (gx + run)))) {
                bits &= (uint16_t)~(0x800u >> (gx + run));
                run++;
            }
            if (fat) {
                kindle_rect_t r = {x + gx, y + gy, run + FAT_X, 1 + FAT_Y};
                kindle_fb_rect(fb, r, KINDLE_BLACK);
            } else {
                kindle_fb_hline(fb, x + gx, y + gy, run, KINDLE_BLACK);
            }
            gx += run - 1;
        }
    }
}

void kindle_sleep_draw(kindle_fb_t *fb, int slogan)
{
    int w = kindle_fb_width(fb), h = kindle_fb_height(fb);
    kindle_fb_clear(fb, KINDLE_WHITE);
    int i = ((slogan % SLEEP_ART_COUNT) + SLEEP_ART_COUNT) % SLEEP_ART_COUNT;
    int x0 = (w - SLEEP_ART_COLS * FONT_W) / 2;
    int y0 = (h - SLEEP_ART_ROWS * FONT_H) / 2;
    for (int r = 0; r < SLEEP_ART_ROWS; r++) {
        const char *s = sleep_art[i][r];
        int fat = r >= sleep_art_fat[i][0] && r <= sleep_art_fat[i][1];
        for (int c = 0; s[c] && c < SLEEP_ART_COLS; c++)
            draw_cell(fb, x0 + c * FONT_W, y0 + r * FONT_H, (unsigned char)s[c], fat);
    }
}

/* ---- Full-screen PGM, owner band ------------------------------------------ */

/* Next header number of a PGM (skips whitespace and # comments); -1 on error. */
static long pgm_num(FILE *f)
{
    int c = fgetc(f);
    for (;;) {
        while (c == ' ' || c == '\t' || c == '\n' || c == '\r')
            c = fgetc(f);
        if (c != '#')
            break;
        while (c != '\n' && c != EOF)
            c = fgetc(f);
    }
    if (c < '0' || c > '9')
        return -1;
    long v = 0;
    while (c >= '0' && c <= '9') {
        v = v * 10 + (c - '0');
        if (v > 100000)
            return -1;
        c = fgetc(f);
    }
    /* exactly one whitespace byte ends the number (the last one before the data) */
    if (c != ' ' && c != '\t' && c != '\n' && c != '\r')
        return -1;
    return v;
}

int kindle_sleep_draw_pgm(kindle_fb_t *fb, const char *path)
{
    if (!fb || !path)
        return -1;
    FILE *f = fopen(path, "rb");
    if (!f)
        return -1;
    int w = kindle_fb_width(fb), h = kindle_fb_height(fb);
    uint8_t *data = NULL;
    int rc = -1;
    if (fgetc(f) != 'P' || fgetc(f) != '5')
        goto out;
    long pw = pgm_num(f), ph = pgm_num(f), maxv = pgm_num(f);
    if (pw != w || ph != h || maxv != 255)
        goto out;
    size_t n = (size_t)w * (size_t)h;
    data = malloc(n);
    if (!data || fread(data, 1, n, f) != n)
        goto out;
    kindle_rect_t all = {0, 0, w, h};
    kindle_fb_blit(fb, all, data);
    rc = 0;
out:
    free(data);
    fclose(f);
    return rc;
}

void kindle_sleep_owner_band(kindle_fb_t *fb, kindle_font_t *font, const char *text)
{
    if (!fb || !font || !text || !*text)
        return;
    int w = kindle_fb_width(fb), h = kindle_fb_height(fb);
    int top = h - KINDLE_SLEEP_BAND_H;
    kindle_rect_t band = {0, top, w, KINDLE_SLEEP_BAND_H};
    kindle_fb_rect(fb, band, KINDLE_WHITE);
    kindle_rect_t rule = {0, top, w, 2};
    kindle_fb_rect(fb, rule, KINDLE_BLACK);
    kindle_text_metrics_t m = kindle_font_measure(font, text);
    int maxw = w - 32;
    int tw = m.width_px < maxw ? m.width_px : maxw;
    int x = (w - tw) / 2;
    int y = top + 2 + (KINDLE_SLEEP_BAND_H - 2 - m.height_px) / 2;
    kindle_fb_text_clip(fb, x, y, text, font, KINDLE_BLACK, maxw);
}
