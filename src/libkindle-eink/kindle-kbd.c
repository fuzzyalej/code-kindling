/*
 * On-screen keyboard: QWERTY letters (ASCII) with one-shot shift, a
 * numbers/symbols layer, backspace, space and a done key. See
 * kindle-eink.h for the API and README.md ("Keyboard") for the refresh rules.
 *
 * Geometry: the area is the bottom 3/8 of the screen (384 px of 1024): a
 * light-gray tray with 8 px side / 12 px top and bottom padding, 8 px between
 * keys and 12 px between rows, four rows of (area.h - 24 + 12) / 4 px (keys
 * are 12 px shorter than their row: 81 px on the PW2). Every row spans the
 * same number of half-key units, so rows line up.
 *
 * Look: white keys with a 1 px black outline and 7 px rounded corners;
 * shift, backspace, ?123/ABC and done are filled mid-gray. A pressed key is
 * filled black with a white label.
 */
#include <string.h>

#include "kindle-eink.h"
#include "kindle-internal.h"

#define PAD_X 8
#define PAD_Y 12
#define GAP_X 8
#define GAP_Y 12
#define ROWS 4
#define RADIUS 7
#define LINE 1

#define TRAY       KINDLE_GRAY(13)   /* 0xDD */
#define TRAY_EDGE  KINDLE_GRAY(9)    /* hairline above the tray */
#define SPECIAL    KINDLE_GRAY(11)   /* 0xBB: shift, backspace, layer, done */
#define SHIFT_ON   KINDLE_GRAY(4)    /* shift key while shift is on */

/* Label sizes in percent of the key height (px per em): letters and symbols
 * (cap height ~ 38% of the key), the shift/backspace icons, and the word
 * labels (?123, ABC, space, done). */
#define SIZE_CHAR  52
#define SIZE_ICON  52
#define SIZE_WORD  36

#define LAB_SHIFT "\xe2\x87\xa7"     /* U+21E7 */
#define LAB_BKSP  "\xe2\x8c\xab"     /* U+232B */

/* One-character strings with static storage, so key labels can point here. */
static char ascii1[128 * 2];

static const char *glyph(int c, int upper)
{
    if (upper && c >= 'a' && c <= 'z')
        c -= 'a' - 'A';
    ascii1[c * 2] = (char)c;
    ascii1[c * 2 + 1] = 0;
    return &ascii1[c * 2];
}

/* A row: optional leading indent, then a run of characters, then special keys
 * on each side. Widths are in half-key units. */
typedef struct {
    kindle_key_kind_t kind;
    const char *label;  /* special keys; NULL = done label */
    int w2;
} special_t;

typedef struct {
    int total;               /* half-key units across the whole row */
    int indent;              /* half-key units before the first key */
    special_t left;          /* kind == KINDLE_KEY_CHAR: none */
    const char *chars;       /* NULL for the bottom row */
    int char_w2;
    special_t right[2];      /* bottom row: space + done; else backspace */
    int nright;
} row_t;

static const row_t letters[ROWS] = {
    {20, 0, {KINDLE_KEY_CHAR, NULL, 0}, "qwertyuiop", 2, {{0, NULL, 0}, {0, NULL, 0}}, 0},
    {20, 1, {KINDLE_KEY_CHAR, NULL, 0}, "asdfghjkl", 2, {{0, NULL, 0}, {0, NULL, 0}}, 0},
    {20, 0, {KINDLE_KEY_SHIFT, LAB_SHIFT, 3}, "zxcvbnm", 2,
     {{KINDLE_KEY_BACKSPACE, LAB_BKSP, 3}, {0, NULL, 0}}, 1},
    {20, 0, {KINDLE_KEY_LAYER, "?123", 4}, NULL, 0,
     {{KINDLE_KEY_SPACE, "space", 10}, {KINDLE_KEY_DONE, NULL, 6}}, 2},
};

static const row_t symbols[ROWS] = {
    {20, 0, {KINDLE_KEY_CHAR, NULL, 0}, "1234567890", 2, {{0, NULL, 0}, {0, NULL, 0}}, 0},
    {20, 0, {KINDLE_KEY_CHAR, NULL, 0}, "-/:;()&@\"'", 2, {{0, NULL, 0}, {0, NULL, 0}}, 0},
    {19, 0, {KINDLE_KEY_CHAR, NULL, 0}, ".,?!_+=%", 2,
     {{KINDLE_KEY_BACKSPACE, LAB_BKSP, 3}, {0, NULL, 0}}, 1},
    {20, 0, {KINDLE_KEY_LAYER, "ABC", 4}, NULL, 0,
     {{KINDLE_KEY_SPACE, "space", 10}, {KINDLE_KEY_DONE, NULL, 6}}, 2},
};

static void layout(kindle_kbd_t *k)
{
    const row_t *rows = k->layer == KINDLE_KBD_SYMBOLS ? symbols : letters;
    int rowh = (k->area.h - 2 * PAD_Y + GAP_Y) / ROWS;
    k->nkeys = 0;
    for (int ri = 0; ri < ROWS; ri++) {
        const row_t *row = &rows[ri];
        int nchars = row->chars ? (int)strlen(row->chars) : 0;
        int n = nchars + row->nright + (row->left.kind != KINDLE_KEY_CHAR);
        int avail = k->area.w - 2 * PAD_X - GAP_X * (n - 1);
        int cum = row->indent, idx = 0;
        int y = k->area.y + PAD_Y + ri * rowh;

        for (int i = 0; i < n; i++) {
            kindle_key_t *key = &k->keys[k->nkeys];
            int w2;
            if (i == 0 && row->left.kind != KINDLE_KEY_CHAR) {
                key->kind = row->left.kind;
                key->label = row->left.label;
                key->text = NULL;
                w2 = row->left.w2;
            } else if (idx < nchars) {
                int c = (unsigned char)row->chars[idx++];
                key->kind = KINDLE_KEY_CHAR;
                key->label = key->text = glyph(c, k->shift);
                w2 = row->char_w2;
            } else {
                const special_t *sp = &row->right[i - (row->left.kind != KINDLE_KEY_CHAR) - nchars];
                key->kind = sp->kind;
                key->label = sp->label ? sp->label : k->done_label;
                key->text = NULL;
                w2 = sp->w2;
            }
            int x0 = cum * avail / row->total;
            int x1 = (cum + w2) * avail / row->total;
            key->r.x = k->area.x + PAD_X + x0 + i * GAP_X;
            key->r.w = x1 - x0;
            key->r.y = y;
            key->r.h = rowh - GAP_Y;
            cum += w2;
            k->nkeys++;
        }
    }
}

kindle_rect_t kindle_kbd_area(int screen_w, int screen_h)
{
    int h = screen_h * 3 / 8;
    kindle_rect_t r = {0, screen_h - h, screen_w, h};
    return r;
}

void kindle_kbd_init(kindle_kbd_t *k, kindle_rect_t area, kindle_font_t *font,
                     const char *initial, size_t max, const char *done_label)
{
    memset(k, 0, sizeof *k);
    k->area = area;
    k->font = font;
    k->done_label = done_label ? done_label : "Done";
    k->max = max < KINDLE_KBD_TEXT_MAX ? max : KINDLE_KBD_TEXT_MAX - 1;
    if (initial) {
        size_t n = strlen(initial);
        if (n > k->max) {
            n = k->max;
            /* back up to a code point boundary */
            while (n > 0 && ((unsigned char)initial[n] & 0xC0) == 0x80)
                n--;
        }
        memcpy(k->text, initial, n);
        k->text[n] = 0;
    }
    layout(k);
}

int kindle_kbd_hit(const kindle_kbd_t *k, int x, int y)
{
    for (int i = 0; i < k->nkeys; i++)
        if (kindle_rect_contains(k->keys[i].r, x, y))
            return i;
    return -1;
}

kindle_kbd_result_t kindle_kbd_press(kindle_kbd_t *k, int key)
{
    if (key < 0 || key >= k->nkeys)
        return KINDLE_KBD_NONE;
    const kindle_key_t *kk = &k->keys[key];
    size_t len = strlen(k->text);

    switch (kk->kind) {
    case KINDLE_KEY_CHAR:
    case KINDLE_KEY_SPACE: {
        const char *add = kk->kind == KINDLE_KEY_SPACE ? " " : kk->text;
        size_t n = strlen(add);
        if (len + n > k->max)
            return KINDLE_KBD_NONE;
        memcpy(k->text + len, add, n + 1);
        if (k->shift && kk->kind == KINDLE_KEY_CHAR) {
            k->shift = 0;
            layout(k);
        }
        return KINDLE_KBD_TEXT;
    }
    case KINDLE_KEY_BACKSPACE:
        if (len == 0)
            return KINDLE_KBD_NONE;
        do
            len--;
        while (len > 0 && ((unsigned char)k->text[len] & 0xC0) == 0x80);
        k->text[len] = 0;
        return KINDLE_KBD_TEXT;
    case KINDLE_KEY_SHIFT:
        k->shift = !k->shift;
        layout(k);
        return KINDLE_KBD_LAYOUT;
    case KINDLE_KEY_LAYER:
        k->layer = k->layer == KINDLE_KBD_LETTERS ? KINDLE_KBD_SYMBOLS : KINDLE_KBD_LETTERS;
        k->shift = 0;
        layout(k);
        return KINDLE_KBD_LAYOUT;
    case KINDLE_KEY_DONE:
        return KINDLE_KBD_DONE;
    }
    return KINDLE_KBD_NONE;
}

/* Gray-filled (special) key: its normal look needs a gray-capable refresh. */
static int is_special(const kindle_key_t *kk)
{
    return kk->kind != KINDLE_KEY_CHAR && kk->kind != KINDLE_KEY_SPACE;
}

void kindle_kbd_draw_key(kindle_fb_t *fb, const kindle_kbd_t *k, int key, int inverted)
{
    if (key < 0 || key >= k->nkeys)
        return;
    const kindle_key_t *kk = &k->keys[key];
    uint8_t bg = KINDLE_WHITE, fg = KINDLE_BLACK;
    if (inverted) {
        bg = KINDLE_BLACK;
        fg = KINDLE_WHITE;
    } else if (kk->kind == KINDLE_KEY_SHIFT && k->shift) {
        bg = SHIFT_ON;
        fg = KINDLE_WHITE;
    } else if (is_special(kk)) {
        bg = SPECIAL;
    }

    /* the tray shows through the rounded corners */
    kindle_fb_rect(fb, kk->r, TRAY);
    kindle_fb_round_rect(fb, kk->r, RADIUS, bg);
    kindle_fb_round_rect_outline(fb, kk->r, RADIUS, LINE, KINDLE_BLACK);
    int pct = kk->kind == KINDLE_KEY_CHAR ? SIZE_CHAR
            : kk->kind == KINDLE_KEY_SHIFT || kk->kind == KINDLE_KEY_BACKSPACE ? SIZE_ICON
            : SIZE_WORD;
    kindle_font_t *font = kindle__font_sized(k->font, kk->r.h * pct / 100);
    kindle_text_metrics_t m = kindle_font_measure(font, kk->label);
    int maxw = kk->r.w - 8;
    int tw = m.width_px < maxw ? m.width_px : maxw;
    /* Centre the band from the cap height down to half the descender: the
     * cap height alone makes p/y/q/j look low, ascent + descent puts every
     * label high. One rule for all keys, so a row shares one baseline. */
    int band_up = kindle__font_cap_px(font), band_down = m.descent / 2;
    int baseline = kk->r.y + (kk->r.h - band_up - band_down) / 2 + band_up;
    kindle_fb_text_clip(fb, kk->r.x + (kk->r.w - tw) / 2, baseline - m.ascent,
                        kk->label, font, fg, maxw);
}

void kindle_kbd_draw(kindle_fb_t *fb, const kindle_kbd_t *k)
{
    kindle_fb_rect(fb, k->area, TRAY);
    kindle_fb_hline(fb, k->area.x, k->area.y, k->area.w, TRAY_EDGE);
    for (int i = 0; i < k->nkeys; i++)
        kindle_kbd_draw_key(fb, k, i, 0);
}

kindle_kbd_result_t kindle_kbd_tap(kindle_kbd_t *k, kindle_fb_t *fb, int x, int y)
{
    int key = kindle_kbd_hit(k, x, y);
    if (key < 0)
        return KINDLE_KBD_NONE;
    kindle_rect_t r = k->keys[key].r;
    kindle_key_kind_t kind = k->keys[key].kind;
    int special = is_special(&k->keys[key]);
    int shift_before = k->shift;

    /* Shift and ?123/ABC (and a letter while shift is on) relabel the
     * keyboard: the new labels are the feedback, so no DU invert of the key
     * first (a DU then a refresh of the whole area over the same pixels
     * looked like a two-stage stutter). */
    int relabels = kind == KINDLE_KEY_SHIFT || kind == KINDLE_KEY_LAYER ||
                   (k->shift && kind == KINDLE_KEY_CHAR);
    if (!relabels) {
        kindle_kbd_draw_key(fb, k, key, 1);
        kindle_fb_refresh(fb, r, KINDLE_REFRESH_DU);
    }
    kindle_kbd_result_t res = kindle_kbd_press(k, key);
    /* labels changed: layer/shift toggled, or shift consumed by a letter */
    if (res == KINDLE_KBD_LAYOUT || k->shift != shift_before) {
        /* one flashing GC16 (FULL) of the keyboard area only: every pixel
         * is driven through black/white to its new level, so the old labels,
         * the DU-snapped edges of earlier presses and the pressed key all
         * clear in a single, uniform update. A non-flashing GL16 over ~40
         * changed glyphs left ghosts and settled unevenly. */
        kindle_kbd_draw(fb, k);
        kindle_fb_refresh(fb, k->area, KINDLE_REFRESH_GC16);
    } else {
        /* white keys are black/white only (DU); a gray special key needs GL16 */
        kindle_kbd_draw_key(fb, k, key, 0);
        kindle_fb_refresh(fb, r, special ? KINDLE_REFRESH_GL16 : KINDLE_REFRESH_DU);
    }
    return res;
}
