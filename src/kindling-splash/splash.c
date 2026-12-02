/*
 * kindling-splash — Code Kindling boot splash with live boot steps.
 *
 * Draws the ASCII art of assets/splash.txt (compiled in: art.h) in a
 * built-in 1-bit 12x24 monospace font (font.h, rasterized from DejaVu Sans
 * Mono Bold), black on white, centred. The "[*] " rows of the art are boot
 * steps, filled in as the boot gets there:
 *
 *   kindling-splash [-w]                    draw the splash (runit stage 1)
 *   kindling-splash --step ID RESULT [-w]   record a finished step and
 *                                           update its row in place (DU)
 *   kindling-splash -o OUT.pgm|OUT.png      render the INITIAL state into a
 *                                           file instead of the display
 *   kindling-splash -t                      print the current state as text
 *
 *   -w        wait for the panel update to finish before exiting
 *   -F FB.pgm use a PGM file as the framebuffer (host tests); the refreshes
 *             are appended to FB.pgm.log ("GC16|DU x y w h")
 *
 * -o NAME.png writes an 8-bit grayscale PNG: the early boot splash that the
 * stock eips draws (kindling/splash.png, /usr/sbin/kindling-early-splash).
 * It is the same picture as the first draw of a boot with no steps done,
 * pixel for pixel.
 *
 * Steps, in screen order: kernel (always "ok"; label from uname -r),
 * storage, rootfs (label: the image version, the "git:" line of
 * /etc/kindling-release), e2fsck, amazon, runit, books, launcher. A finished step
 * shows its result, the first unfinished one a cursor "_", the ones after it
 * nothing yet. An unfinished step with a finished one after it shows "--"
 * (never reported, e.g. by an older emergency.sh).
 *
 * Where the finished steps come from (later sources win):
 *   $KINDLING_SPLASH_STEPS  "id=result ..." from the boot switcher
 *                           (emergency.sh). It runs before this image is
 *                           mounted, in the stock system, and passes them
 *                           into the chroot through the environment.
 *   $KINDLING_SPLASH_STATE  (default /run/kindling/splash.state) "id result"
 *                           lines kept by this program
 *   --step ID RESULT
 *
 * No flash after the first one: the whole splash is rendered for the
 * current state and compared with the framebuffer. If every row outside the
 * step rows already matches (the early hook's eips drew our splash.png, or
 * an earlier call drew the splash), only the step rows that differ are
 * written and refreshed with DU, which shows 1-bit pixels exactly.
 * Otherwise the default mode paints the screen with one GC16 refresh, and
 * --step leaves the screen alone (someone else owns it, e.g. the launcher).
 *
 * Never holds up the boot: the state lock is waited for at most 2 s, and an
 * alarm ends the process after 5 s. --step prints nothing.
 * Exit status: 0 done, 1 no framebuffer, 2 bad usage / write error,
 * 3 state lock busy (nothing done).
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/utsname.h>
#include <unistd.h>

#include "kindle-eink.h"
#include "pngwrite.h"

#include "art.h"
#include "font.h"

#ifndef KINDLING_VERSION
#define KINDLING_VERSION "dev"
#endif

#define RELEASE_FILE "/etc/kindling-release"
#define STATE_FILE "/run/kindling/splash.state"
#define LOCK_WAIT_MS 2000
#define ALARM_SECS 5
#define ART_ROWS ((int)(sizeof art_lines / sizeof art_lines[0]))
#define MAX_COLS 120
#define RESULT_MAX 24
#define MIN_DOTS 3

/* ---- boot steps ---------------------------------------------------------- */

enum { STEP_KERNEL, STEP_STORAGE, STEP_ROOTFS, STEP_E2FSCK, STEP_AMAZON, STEP_RUNIT,
       STEP_BOOKS, STEP_LAUNCHER, NSTEPS };

static const struct {
    const char *id;
    const char *label; /* "%s": the kernel release (kernel) or image version (rootfs) */
} steps[NSTEPS] = {
    [STEP_KERNEL] = {"kernel", "kernel %s"},
    [STEP_STORAGE] = {"storage", "user storage"},
    [STEP_ROOTFS] = {"rootfs", "rootfs.ext3 @ %s"},
    [STEP_E2FSCK] = {"e2fsck", "e2fsck"},
    [STEP_AMAZON] = {"amazon", "amazon stack"},
    [STEP_RUNIT] = {"runit", "runit stage 1"},
    [STEP_BOOKS] = {"books", "books"},
    [STEP_LAUNCHER] = {"launcher", "launcher"},
};

typedef struct {
    int done[NSTEPS];
    char result[NSTEPS][RESULT_MAX + 1];
} state_t;

static int step_index(const char *id)
{
    for (int i = 0; i < NSTEPS; i++)
        if (strcmp(id, steps[i].id) == 0)
            return i;
    return -1;
}

/* strncpy that always terminates (and that gcc's truncation checks accept). */
static void copy_str(char *dst, size_t n, const char *src)
{
    size_t len = strlen(src);
    if (len >= n)
        len = n - 1;
    memcpy(dst, src, len);
    dst[len] = '\0';
}

static void state_init(state_t *s)
{
    memset(s, 0, sizeof *s);
    /* Whoever draws this runs on a booted kernel. */
    s->done[STEP_KERNEL] = 1;
    strcpy(s->result[STEP_KERNEL], "ok");
}

/* Record id=result (unknown ids and empty results are ignored). Results
 * are printable ASCII (anything else becomes '?'), at most RESULT_MAX. */
static void state_set(state_t *s, const char *id, const char *res, size_t len)
{
    int k = step_index(id);
    if (k < 0 || len == 0)
        return;
    if (len > RESULT_MAX)
        len = RESULT_MAX;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)res[i];
        s->result[k][i] = (c >= 0x20 && c <= 0x7e) ? (char)c : '?';
    }
    s->result[k][len] = '\0';
    s->done[k] = 1;
}

/* $KINDLING_SPLASH_STEPS: "id=result id=result ..." */
static void state_load_env(state_t *s)
{
    const char *v = getenv("KINDLING_SPLASH_STEPS");
    if (!v)
        return;
    char buf[512];
    snprintf(buf, sizeof buf, "%s", v);
    char *save = NULL;
    for (char *tok = strtok_r(buf, " \t\r\n", &save); tok; tok = strtok_r(NULL, " \t\r\n", &save)) {
        char *eq = strchr(tok, '=');
        if (!eq)
            continue;
        *eq = '\0';
        state_set(s, tok, eq + 1, strlen(eq + 1));
    }
}

/* State file: one "id result" line per finished step. */
static void state_load_file(state_t *s, const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = '\0';
        char *sp = strchr(line, ' ');
        if (!sp)
            continue;
        *sp = '\0';
        state_set(s, line, sp + 1, strlen(sp + 1));
    }
    fclose(f);
}

/* Written to a temp file and renamed: readers never see half a file. */
static void state_save_file(const state_t *s, const char *path)
{
    char tmp[PATH_MAX];
    if (snprintf(tmp, sizeof tmp, "%s.tmp.%ld", path, (long)getpid()) >= (int)sizeof tmp)
        return;
    FILE *f = fopen(tmp, "w");
    if (!f)
        return;
    for (int i = 0; i < NSTEPS; i++)
        if (s->done[i])
            fprintf(f, "%s %s\n", steps[i].id, s->result[i]);
    if (fclose(f) != 0 || rename(tmp, path) != 0)
        unlink(tmp);
}

/* Serialise the read-modify-draw of concurrent calls (stage 1 draws in the
 * background while the next step may already be reported). Returns the
 * lock fd, -1 when there is nowhere to lock (no state dir: go on without),
 * or -2 when someone else held it for LOCK_WAIT_MS. */
static int state_lock(const char *path)
{
    char lp[PATH_MAX];
    if (snprintf(lp, sizeof lp, "%s.lock", path) >= (int)sizeof lp)
        return -1;
    int fd = open(lp, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    if (fd < 0)
        return -1;
    for (int waited = 0;; waited += 20) {
        if (flock(fd, LOCK_EX | LOCK_NB) == 0)
            return fd;
        if (errno != EWOULDBLOCK && errno != EINTR) {
            close(fd);
            return -1; /* no locking on this filesystem */
        }
        if (waited >= LOCK_WAIT_MS) {
            close(fd);
            return -2;
        }
        usleep(20000);
    }
}

/* ---- what to show ---------------------------------------------------------- */

typedef struct {
    char kernel[65];
    char version[64];
} info_t;

static void info_init(info_t *in)
{
    const char *k = getenv("KINDLING_SPLASH_KERNEL"); /* tests */
    struct utsname u;
    if (k && *k)
        copy_str(in->kernel, sizeof in->kernel, k);
    else if (uname(&u) == 0)
        copy_str(in->kernel, sizeof in->kernel, u.release);
    else
        copy_str(in->kernel, sizeof in->kernel, "?");

    copy_str(in->version, sizeof in->version, KINDLING_VERSION);
    const char *rel = getenv("KINDLING_RELEASE_FILE");
    FILE *f = fopen(rel && *rel ? rel : RELEASE_FILE, "r");
    if (!f)
        return;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        if (strncmp(line, "git: ", 5) == 0) {
            line[strcspn(line, "\r\n")] = '\0';
            if (line[5] && strcmp(line + 5, "unknown") != 0)
                copy_str(in->version, sizeof in->version, line + 5);
            break;
        }
    }
    fclose(f);
}

/* The text grid, from the art: its size, which rows are steps, and the
 * column the step results start in (the art's widest one). */
typedef struct {
    int rows, cols;
    int row_step[ART_ROWS]; /* step index, or -1 for a fixed row */
    int indent[ART_ROWS];
    int result_col;
} layout_t;

static void layout_init(layout_t *L)
{
    int k = 0;
    L->rows = ART_ROWS;
    L->cols = 0;
    L->result_col = 0;
    for (int r = 0; r < ART_ROWS; r++) {
        const char *s = art_lines[r];
        int len = (int)strlen(s);
        if (len > L->cols)
            L->cols = len;
        int ind = (int)strspn(s, " ");
        L->row_step[r] = -1;
        L->indent[r] = ind;
        if (strncmp(s + ind, "[*] ", 4) == 0 && k < NSTEPS) {
            L->row_step[r] = k++;
            const char *last = strrchr(s, ' ');
            if (last && last + 1 - s > L->result_col)
                L->result_col = (int)(last + 1 - s);
        }
    }
    if (L->cols > MAX_COLS)
        L->cols = MAX_COLS;
}

/* Copy src into out (MAX_COLS + 1), replacing {GIT} and {KERNEL}. */
static void expand(char *out, const char *src, const info_t *in)
{
    size_t n = 0;
    while (*src && n < MAX_COLS) {
        const char *rep = NULL;
        if (strncmp(src, "{GIT}", 5) == 0) {
            rep = in->version;
            src += 5;
        } else if (strncmp(src, "{KERNEL}", 8) == 0) {
            rep = in->kernel;
            src += 8;
        }
        if (rep) {
            while (*rep && n < MAX_COLS)
                out[n++] = *rep++;
        } else {
            out[n++] = *src++;
        }
    }
    out[n] = '\0';
}

/* "  [*] label ........ result": dots up to the result column. A label
 * too long for MIN_DOTS is cut; the result is cut at the grid's width. */
static void step_line(char *out, const layout_t *L, int r, int k, const char *res,
                      const info_t *in)
{
    char label[MAX_COLS + 1];
    const char *fmt = steps[k].label, *arg = k == STEP_KERNEL ? in->kernel : in->version;
    const char *pct = strstr(fmt, "%s");
    if (pct)
        snprintf(label, sizeof label, "%.*s%s%s", (int)(pct - fmt), fmt, arg, pct + 2);
    else
        copy_str(label, sizeof label, fmt);

    int prefix = L->indent[r] + 4;
    int lab = (int)strlen(label);
    int maxlab = L->result_col - prefix - MIN_DOTS - 2;
    if (lab > maxlab)
        lab = maxlab > 1 ? maxlab : 1;
    int dots = L->result_col - prefix - lab - 2;
    if (dots < 1)
        dots = 1;
    int n = 0;
    for (int i = 0; i < L->indent[r] && n < MAX_COLS; i++)
        out[n++] = ' ';
    for (const char *p = "[*] "; *p && n < MAX_COLS; p++)
        out[n++] = *p;
    for (int i = 0; i < lab && n < MAX_COLS; i++)
        out[n++] = label[i];
    if (n < MAX_COLS)
        out[n++] = ' ';
    for (int i = 0; i < dots && n < MAX_COLS; i++)
        out[n++] = '.';
    if (n < MAX_COLS)
        out[n++] = ' ';
    for (const char *p = res; *p && n < L->cols && n < MAX_COLS; p++)
        out[n++] = *p;
    out[n] = '\0';
}

static void build_text(char text[][MAX_COLS + 1], const layout_t *L, const state_t *s,
                       const info_t *in)
{
    int last_done = -1;
    for (int k = 0; k < NSTEPS; k++)
        if (s->done[k])
            last_done = k;
    for (int r = 0; r < L->rows; r++) {
        int k = L->row_step[r];
        if (k < 0) {
            expand(text[r], art_lines[r], in);
        } else if (s->done[k]) {
            step_line(text[r], L, r, k, s->result[k], in);
        } else if (k < last_done) {
            step_line(text[r], L, r, k, "--", in);
        } else if (k == last_done + 1) {
            step_line(text[r], L, r, k, "_", in);
        } else {
            text[r][0] = '\0';
        }
    }
}

/* ---- pixels --------------------------------------------------------------- */

typedef struct {
    int x0, y0; /* top-left of the text grid */
} geom_t;

static geom_t geometry(const kindle_fb_t *fb, const layout_t *L)
{
    geom_t g;
    g.x0 = (kindle_fb_width(fb) - L->cols * FONT_W) / 2;
    g.y0 = (kindle_fb_height(fb) - L->rows * FONT_H) / 2;
    if (g.x0 < 0)
        g.x0 = 0;
    if (g.y0 < 0)
        g.y0 = 0;
    return g;
}

/* Black glyph pixels onto a memory canvas (logical gray, not inverted). */
static void draw_char(kindle_fb_t *c, int x, int y, unsigned char ch)
{
    if (ch < FONT_FIRST || ch > FONT_LAST)
        ch = '?';
    const uint16_t *g = font_glyphs[ch - FONT_FIRST];
    for (int gy = 0; gy < FONT_H; gy++) {
        int py = y + gy;
        if (!g[gy] || py < 0 || py >= c->height)
            continue;
        uint8_t *row = c->pixels + (size_t)py * (size_t)c->stride;
        for (int gx = 0; gx < FONT_W; gx++) {
            int px = x + gx;
            if ((g[gy] & ((1u << (FONT_W - 1)) >> gx)) && px >= 0 && px < c->width)
                row[px] = KINDLE_BLACK;
        }
    }
}

static void render(kindle_fb_t *c, const layout_t *L, char text[][MAX_COLS + 1])
{
    geom_t g = geometry(c, L);
    kindle_fb_clear(c, KINDLE_WHITE);
    for (int r = 0; r < L->rows; r++)
        for (int i = 0; text[r][i] && i < L->cols; i++)
            if (text[r][i] != ' ')
                draw_char(c, g.x0 + i * FONT_W, g.y0 + r * FONT_H, (unsigned char)text[r][i]);
}

/* Do framebuffer rows [y, y+h) hold the canvas rows (logical gray)? */
static int rows_equal(const kindle_fb_t *fb, const kindle_fb_t *c, int y, int h, uint8_t *tmp)
{
    const int w = kindle_fb_width(fb);
    for (int yy = y; yy < y + h; yy++) {
        if (yy < 0 || yy >= kindle_fb_height(fb))
            continue;
        const uint8_t *want = c->pixels + (size_t)yy * (size_t)c->stride;
        const uint8_t *have = fb->pixels + (size_t)yy * (size_t)fb->stride;
        if (fb->invert) {
            for (int x = 0; x < w; x++)
                tmp[x] = (uint8_t)(255 - want[x]);
            want = tmp;
        }
        if (memcmp(have, want, (size_t)w) != 0)
            return 0;
    }
    return 1;
}

static FILE *refresh_log; /* -F: where the refreshes are recorded */

static void refresh(kindle_fb_t *fb, kindle_rect_t r, kindle_refresh_mode_t mode)
{
    kindle_fb_refresh(fb, r, mode);
    if (refresh_log)
        fprintf(refresh_log, "%s %d %d %d %d\n", mode == KINDLE_REFRESH_GC16 ? "GC16" : "DU",
                r.x, r.y, r.w, r.h);
}

enum { MODE_DRAW, MODE_STEP };

/* Bring the screen to the canvas: in place (DU on the changed step rows)
 * if the splash is already up, else (MODE_DRAW only) one full GC16.
 * Returns -1 if the splash is not up (nothing done), -2 for the full
 * redraw, else the number of step rows updated in place (0: up to date). */
static int update(kindle_fb_t *fb, const kindle_fb_t *c, const layout_t *L, int mode)
{
    const int w = kindle_fb_width(fb), h = kindle_fb_height(fb);
    geom_t g = geometry(fb, L);
    uint8_t *tmp = malloc((size_t)w);
    if (!tmp)
        return 0;

    /* Everything outside the step rows (margins included) must match. */
    int up = 1, y = 0;
    for (int r = 0; r <= L->rows && up; r++) {
        int band_top = r < L->rows ? g.y0 + r * FONT_H : h;
        if (r < L->rows && L->row_step[r] < 0)
            continue;
        up = rows_equal(fb, c, y, band_top - y, tmp);
        y = band_top + FONT_H;
    }

    int changed = -1;
    if (up) {
        changed = 0;
        int run = -1; /* first row of the pending refresh run */
        for (int r = 0; r <= L->rows; r++) {
            int dirty = r < L->rows && L->row_step[r] >= 0 &&
                        !rows_equal(fb, c, g.y0 + r * FONT_H, FONT_H, tmp);
            if (dirty) {
                kindle_rect_t band = {0, g.y0 + r * FONT_H, w, FONT_H};
                band = kindle_rect_intersect(band, kindle_fb_bounds(fb));
                kindle_fb_blit(fb, band, c->pixels + (size_t)band.y * (size_t)c->stride);
                changed++;
                if (run < 0)
                    run = r;
            } else if (run >= 0) {
                kindle_rect_t rr = {0, g.y0 + run * FONT_H, w, (r - run) * FONT_H};
                refresh(fb, rr, KINDLE_REFRESH_DU);
                run = -1;
            }
        }
    } else if (mode == MODE_DRAW) {
        kindle_fb_blit(fb, kindle_fb_bounds(fb), c->pixels);
        refresh(fb, kindle_fb_bounds(fb), KINDLE_REFRESH_GC16);
        changed = -2;
    }
    free(tmp);
    return changed;
}

/* ---- files ------------------------------------------------------------------ */

static uint8_t fb_gray(void *ctx, int x, int y)
{
    return kindle_fb_get_pixel((const kindle_fb_t *)ctx, x, y);
}

static int ends_with(const char *s, const char *suffix)
{
    size_t ls = strlen(s), lx = strlen(suffix);
    return ls >= lx && strcmp(s + ls - lx, suffix) == 0;
}

static int write_png(const kindle_fb_t *fb, const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f)
        return -1;
    int rc = png_write_gray8(f, kindle_fb_width(fb), kindle_fb_height(fb), fb_gray, (void *)fb);
    if (fclose(f) != 0)
        rc = -1;
    return rc;
}

static int write_pgm(const kindle_fb_t *fb, const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f)
        return -1;
    const int w = kindle_fb_width(fb), h = kindle_fb_height(fb);
    fprintf(f, "P5\n%d %d\n255\n", w, h);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            fputc(kindle_fb_get_pixel(fb, x, y), f);
    return fclose(f);
}

/* -F: a binary PGM (P5, maxval 255) as the framebuffer. */
static kindle_fb_t *read_pgm(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    int w = 0, h = 0, max = 0;
    kindle_fb_t *fb = NULL;
    if (fscanf(f, "P5 %d %d %d", &w, &h, &max) == 3 && max == 255 && w > 0 && h > 0 &&
        w <= 4096 && h <= 4096 && fgetc(f) != EOF) {
        fb = kindle_fb_open_mem(w, h, 0, NULL);
        if (fb && fread(fb->pixels, 1, (size_t)w * (size_t)h, f) != (size_t)w * (size_t)h) {
            kindle_fb_close(fb);
            fb = NULL;
        }
    }
    fclose(f);
    return fb;
}

static int usage(const char *argv0)
{
    fprintf(stderr,
            "usage: %s [-w] [-F FB.pgm]               draw the splash\n"
            "       %s --step ID RESULT [-w] [-F FB.pgm]\n"
            "       %s -o OUT.pgm|OUT.png             initial splash into a file\n"
            "       %s -t                             current splash as text\n"
            "steps: kernel storage rootfs e2fsck amazon runit books launcher\n",
            argv0, argv0, argv0, argv0);
    return 2;
}

int main(int argc, char **argv)
{
    const char *out = NULL, *fbfile = NULL, *step_id = NULL, *step_res = NULL;
    int wait = 0, text_mode = 0;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--step") == 0 && i + 2 < argc) {
            step_id = argv[++i];
            step_res = argv[++i];
        } else if (strcmp(a, "-w") == 0) {
            wait = 1;
        } else if (strcmp(a, "-t") == 0) {
            text_mode = 1;
        } else if (strcmp(a, "-o") == 0 && i + 1 < argc) {
            out = argv[++i];
        } else if (strcmp(a, "-F") == 0 && i + 1 < argc) {
            fbfile = argv[++i];
        } else {
            return usage(argv[0]);
        }
    }
    if ((step_id && (step_index(step_id) < 0 || !*step_res)) ||
        (step_id && (out || text_mode)) || (out && text_mode))
        return usage(argv[0]);

    layout_t L;
    layout_init(&L);
    info_t in;
    info_init(&in);
    state_t st;
    state_init(&st);
    static char text[ART_ROWS][MAX_COLS + 1];

    if (out) {
        /* The initial state only: this is the next boot's first picture. */
        kindle_fb_t *c = kindle_fb_open_mem(KINDLE_MOCK_WIDTH, KINDLE_MOCK_HEIGHT, 0, NULL);
        if (!c)
            return 2;
        build_text(text, &L, &st, &in);
        render(c, &L, text);
        int rc = ends_with(out, ".png") ? write_png(c, out) : write_pgm(c, out);
        if (rc != 0)
            perror(out);
        kindle_fb_close(c);
        return rc != 0 ? 2 : 0;
    }

    const char *spath = getenv("KINDLING_SPLASH_STATE");
    if (!spath || !*spath)
        spath = STATE_FILE;
    if (text_mode) {
        state_load_env(&st);
        state_load_file(&st, spath);
        build_text(text, &L, &st, &in);
        for (int r = 0; r < L.rows; r++)
            printf("%s\n", text[r]);
        return 0;
    }

    alarm(ALARM_SECS); /* default action: terminate. Never hold up the boot. */
    int lock = state_lock(spath);
    if (lock == -2)
        return 3;
    state_load_env(&st);
    state_load_file(&st, spath);
    if (step_id)
        state_set(&st, step_id, step_res, strlen(step_res));
    state_save_file(&st, spath);

    int rc = 0;
    kindle_fb_t *fb = fbfile ? read_pgm(fbfile) : kindle_fb_open();
    if (!fb) {
        if (!step_id)
            perror("kindling-splash: framebuffer");
        rc = 1;
    } else {
        kindle_fb_t *c = kindle_fb_open_mem(kindle_fb_width(fb), kindle_fb_height(fb), 0, NULL);
        if (c) {
            char logpath[PATH_MAX];
            if (fbfile && snprintf(logpath, sizeof logpath, "%s.log", fbfile) < (int)sizeof logpath)
                refresh_log = fopen(logpath, "a");
            build_text(text, &L, &st, &in);
            render(c, &L, text);
            int done = update(fb, c, &L, step_id ? MODE_STEP : MODE_DRAW);
            if (wait)
                kindle_fb_wait(fb);
            if (fbfile && (done > 0 || done == -2) && write_pgm(fb, fbfile) != 0)
                rc = 2;
            /* One line for stage 1's boot.log: did the early splash save us
             * the second flash? */
            if (!step_id) {
                if (done == -2)
                    printf("kindling-splash: full redraw (GC16)\n");
                else
                    printf("kindling-splash: splash already up, %d step row(s) updated (DU)\n", done);
            }
            if (refresh_log)
                fclose(refresh_log);
            kindle_fb_close(c);
        }
        kindle_fb_close(fb);
    }
    if (lock >= 0)
        close(lock);
    return rc;
}
