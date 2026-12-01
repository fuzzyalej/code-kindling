/*
 * kindle-sleep.c — the shared sleep screen (launcher and reader): punk
 * graffiti slogans, a different one on every suspend.
 *
 * The screens are pre-rendered text grids (kindle-sleep-art.h, generated
 * by tools/gen-sleep-art.py from assets/sleep-slogans.txt) drawn with the
 * 1-bit 12x24 cell font of the boot splash (kindle-cellfont.h, a copy of
 * src/kindling-splash/font.h). Pure black and white: crisp on e-ink, no
 * FreeType. Draws into the framebuffer only; the caller refreshes (GC16).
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
