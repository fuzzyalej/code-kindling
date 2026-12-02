/*
 * libkindle-eink: FreeType2 text rendering onto the 8bpp framebuffer.
 *
 * Glyphs are rendered as 8-bit coverage (FT_RENDER_MODE_NORMAL) and
 * blended onto the existing logical gray: out = bg + (gray-bg)*cov/255.
 * Glyphs for U+0000..U+00FF are cached per font; others are rendered on
 * demand into a per-font scratch slot (the library is single-threaded).
 */
#include <stdlib.h>
#include <string.h>

#include <ft2build.h>
#include FT_FREETYPE_H

#include "kindle-eink.h"
#include "kindle-internal.h"

#define CACHE_SIZE 256
#define DERIVED_MAX 4

typedef struct {
    int loaded;
    FT_UInt index;
    uint8_t *bmp; /* w*h coverage, row stride w */
    int w, h;
    int left, top; /* bitmap offset from pen / baseline (top: up) */
    int advance;
} glyph_t;

struct kindle_font {
    FT_Library lib;
    FT_Face face;
    int ascent, descent;
    int has_kerning;
    const char *ellipsis;
    glyph_t cache[CACHE_SIZE];
    glyph_t scratch;
    char *path;                          /* for kindle__font_sized */
    int size_px;
    kindle_font_t *derived[DERIVED_MAX]; /* owned, freed with this font */
};

/* ---- UTF-8 ---- */

uint32_t kindle_utf8_next(const char **sp)
{
    const unsigned char *s = (const unsigned char *)*sp;
    unsigned c = s[0];
    if (c == 0)
        return 0;
    if (c < 0x80) {
        *sp += 1;
        return c;
    }
    int len;
    uint32_t cp;
    unsigned lo = 0x80, hi = 0xBF; /* valid range of the 2nd byte */
    if (c >= 0xC2 && c <= 0xDF) {
        len = 2;
        cp = c & 0x1F;
    } else if (c >= 0xE0 && c <= 0xEF) {
        len = 3;
        cp = c & 0x0F;
        if (c == 0xE0)
            lo = 0xA0; /* overlong */
        else if (c == 0xED)
            hi = 0x9F; /* surrogates */
    } else if (c >= 0xF0 && c <= 0xF4) {
        len = 4;
        cp = c & 0x07;
        if (c == 0xF0)
            lo = 0x90; /* overlong */
        else if (c == 0xF4)
            hi = 0x8F; /* > U+10FFFF */
    } else {
        *sp += 1; /* C0, C1, F5..FF, stray continuation */
        return 0xFFFD;
    }
    for (int i = 1; i < len; i++) {
        unsigned b = s[i]; /* NUL fails the range check: no overread */
        if (b < lo || b > hi) {
            *sp += i;
            return 0xFFFD;
        }
        lo = 0x80;
        hi = 0xBF;
        cp = (cp << 6) | (b & 0x3F);
    }
    *sp += len;
    return cp;
}

/* ---- loading ---- */

kindle_font_t *kindle_font_load(const char *path, int size_px)
{
    if (!path || size_px <= 0)
        return NULL;
    kindle_font_t *f = calloc(1, sizeof *f);
    if (!f)
        return NULL;
    if (FT_Init_FreeType(&f->lib)) {
        free(f);
        return NULL;
    }
    if (FT_New_Face(f->lib, path, 0, &f->face) ||
        FT_Set_Pixel_Sizes(f->face, 0, (FT_UInt)size_px)) {
        if (f->face)
            FT_Done_Face(f->face);
        FT_Done_FreeType(f->lib);
        free(f);
        return NULL;
    }
    FT_Size_Metrics *m = &f->face->size->metrics;
    f->ascent = (int)((m->ascender + 63) >> 6);
    f->descent = (int)((-m->descender + 63) >> 6);
    if (f->ascent <= 0)
        f->ascent = size_px;
    if (f->descent < 0)
        f->descent = 0;
    f->has_kerning = FT_HAS_KERNING(f->face) ? 1 : 0;
    f->ellipsis = FT_Get_Char_Index(f->face, 0x2026) ? "\xe2\x80\xa6" : "...";
    f->size_px = size_px;
    f->path = strdup(path); /* NULL only disables kindle__font_sized */
    return f;
}

kindle_font_t *kindle__font_sized(kindle_font_t *f, int size_px)
{
    if (!f || size_px <= 0 || size_px == f->size_px || !f->path)
        return f;
    int i;
    for (i = 0; i < DERIVED_MAX && f->derived[i]; i++)
        if (f->derived[i]->size_px == size_px)
            return f->derived[i];
    if (i == DERIVED_MAX)
        return f;
    kindle_font_t *d = kindle_font_load(f->path, size_px);
    if (!d)
        return f;
    f->derived[i] = d;
    return d;
}

void kindle_font_free(kindle_font_t *f)
{
    if (!f)
        return;
    for (int i = 0; i < CACHE_SIZE; i++)
        free(f->cache[i].bmp);
    free(f->scratch.bmp);
    for (int i = 0; i < DERIVED_MAX; i++)
        kindle_font_free(f->derived[i]);
    free(f->path);
    FT_Done_Face(f->face);
    FT_Done_FreeType(f->lib);
    free(f);
}

/* Render code point cp into g (replacing its previous contents). */
static void render_into(kindle_font_t *f, uint32_t cp, glyph_t *g)
{
    free(g->bmp);
    memset(g, 0, sizeof *g);
    g->loaded = 1;
    g->index = FT_Get_Char_Index(f->face, cp);
    if (FT_Load_Glyph(f->face, g->index, FT_LOAD_DEFAULT) ||
        FT_Render_Glyph(f->face->glyph, FT_RENDER_MODE_NORMAL))
        return; /* empty glyph, zero advance */
    FT_GlyphSlot s = f->face->glyph;
    g->advance = (int)((s->advance.x + 32) >> 6);
    g->left = s->bitmap_left;
    g->top = s->bitmap_top;
    FT_Bitmap *b = &s->bitmap;
    if (b->width == 0 || b->rows == 0 || !b->buffer)
        return;
    if (b->pixel_mode != FT_PIXEL_MODE_GRAY && b->pixel_mode != FT_PIXEL_MODE_MONO)
        return;
    g->bmp = malloc((size_t)b->width * b->rows);
    if (!g->bmp)
        return;
    g->w = (int)b->width;
    g->h = (int)b->rows;
    for (int y = 0; y < g->h; y++) {
        const unsigned char *row = b->buffer + (long)y * b->pitch; /* pitch may be < 0 */
        uint8_t *dst = g->bmp + (size_t)y * g->w;
        if (b->pixel_mode == FT_PIXEL_MODE_GRAY) {
            int levels = b->num_grays > 1 ? b->num_grays - 1 : 255;
            for (int x = 0; x < g->w; x++)
                dst[x] = levels == 255 ? row[x] : (uint8_t)(row[x] * 255 / levels);
        } else {
            for (int x = 0; x < g->w; x++)
                dst[x] = (row[x >> 3] & (0x80 >> (x & 7))) ? 255 : 0;
        }
    }
}

static const glyph_t *get_glyph(kindle_font_t *f, uint32_t cp)
{
    if (cp < CACHE_SIZE) {
        glyph_t *g = &f->cache[cp];
        if (!g->loaded)
            render_into(f, cp, g);
        return g;
    }
    render_into(f, cp, &f->scratch);
    return &f->scratch;
}

int kindle__font_cap_px(kindle_font_t *f)
{
    if (!f)
        return 0;
    const glyph_t *g = get_glyph(f, 'H');
    return g->bmp && g->top > 0 ? g->top : f->ascent * 7 / 10;
}

/* ---- layout + drawing ---- */

static void draw_glyph(kindle_fb_t *fb, const glyph_t *g, long long gx, long long gy,
                       kindle_rect_t clip, uint8_t gray)
{
    if (!g->bmp)
        return;
    /* clip in 64-bit: glyph rect [gx, gx+w) x [gy, gy+h) */
    long long x0 = gx, y0 = gy, x1 = gx + g->w, y1 = gy + g->h;
    if (x0 < clip.x) x0 = clip.x;
    if (y0 < clip.y) y0 = clip.y;
    if (x1 > (long long)clip.x + clip.w) x1 = (long long)clip.x + clip.w;
    if (y1 > (long long)clip.y + clip.h) y1 = (long long)clip.y + clip.h;
    if (x1 <= x0 || y1 <= y0)
        return;
    for (long long y = y0; y < y1; y++) {
        const uint8_t *src = g->bmp + (size_t)(y - gy) * g->w;
        uint8_t *dst = kindle__px(fb, (int)x0, (int)y);
        for (long long x = x0; x < x1; x++, dst++) {
            unsigned cov = src[x - gx];
            if (!cov)
                continue;
            unsigned bg = kindle__enc(fb, *dst);
            unsigned out = (bg * (255 - cov) + gray * cov + 127) / 255;
            *dst = kindle__enc(fb, (uint8_t)out);
        }
    }
}

/*
 * Walk text[0..end) (end NULL = whole string). If fb is non-NULL, draw
 * with the pen starting at (x, baseline), clipped to clip. Returns the
 * pen advance; *ink_right receives max(advance, rightmost ink column + 1)
 * relative to x.
 */
static long long run(kindle_font_t *f, const char *text, const char *end,
                     kindle_fb_t *fb, long long x, long long baseline,
                     kindle_rect_t clip, uint8_t gray, long long *ink_right)
{
    long long pen = 0, right = 0;
    FT_UInt prev = 0;
    const char *p = text;
    while (!end || p < end) {
        uint32_t cp = kindle_utf8_next(&p);
        if (!cp)
            break;
        const glyph_t *g = get_glyph(f, cp);
        if (f->has_kerning && prev && g->index) {
            FT_Vector k;
            if (!FT_Get_Kerning(f->face, prev, g->index, FT_KERNING_DEFAULT, &k))
                pen += (k.x + 32) >> 6;
        }
        prev = g->index;
        if (fb)
            draw_glyph(fb, g, x + pen + g->left, baseline - g->top, clip, gray);
        if (g->bmp && pen + g->left + g->w > right)
            right = pen + g->left + g->w;
        pen += g->advance;
    }
    if (pen > right)
        right = pen;
    if (ink_right)
        *ink_right = right;
    return pen;
}

static int clamp_int(long long v)
{
    return v > 0x7fffffff ? 0x7fffffff : v < 0 ? 0 : (int)v;
}

kindle_text_metrics_t kindle_font_measure(kindle_font_t *f, const char *text)
{
    kindle_text_metrics_t m = {0, 0, 0, 0};
    if (!f)
        return m;
    m.ascent = f->ascent;
    m.descent = f->descent;
    m.height_px = f->ascent + f->descent;
    if (text) {
        long long right;
        kindle_rect_t none = {0, 0, 0, 0};
        run(f, text, NULL, NULL, 0, 0, none, 0, &right);
        m.width_px = clamp_int(right);
    }
    return m;
}

void kindle_fb_text(kindle_fb_t *fb, int x, int y, const char *text,
                    kindle_font_t *font, uint8_t gray)
{
    if (!fb || !text || !font)
        return;
    run(font, text, NULL, fb, x, (long long)y + font->ascent, kindle__fb_rect(fb), gray, NULL);
}

int kindle_fb_text_clip(kindle_fb_t *fb, int x, int y, const char *text,
                        kindle_font_t *font, uint8_t gray, int max_width)
{
    if (!fb || !text || !font || max_width <= 0)
        return 0;
    kindle_rect_t clip = {x, 0, max_width, fb->height};
    if (!kindle__clip(&clip, kindle__fb_rect(fb)))
        clip.w = clip.h = 0; /* nothing visible; still compute width */
    long long baseline = (long long)y + font->ascent;
    kindle_rect_t none = {0, 0, 0, 0};
    long long right;

    run(font, text, NULL, NULL, 0, 0, none, 0, &right);
    if (right <= max_width) {
        if (clip.w > 0)
            run(font, text, NULL, fb, x, baseline, clip, gray, NULL);
        return (int)right;
    }

    long long ell_w;
    run(font, font->ellipsis, NULL, NULL, 0, 0, none, 0, &ell_w);
    if (ell_w > max_width)
        return 0;

    /* Longest prefix (on code point boundaries) that fits with "…". */
    const char *cut = text, *p = text;
    long long cut_pen = 0, cut_right = 0;
    while (*p) {
        kindle_utf8_next(&p);
        long long r;
        long long pen = run(font, text, p, NULL, 0, 0, none, 0, &r);
        if (r > max_width || pen + ell_w > max_width)
            break;
        cut = p;
        cut_pen = pen;
        cut_right = r;
    }
    if (clip.w > 0) {
        run(font, text, cut, fb, x, baseline, clip, gray, NULL);
        run(font, font->ellipsis, NULL, fb, (long long)x + cut_pen, baseline, clip, gray, NULL);
    }
    long long w = cut_pen + ell_w;
    if (cut_right > w)
        w = cut_right;
    return clamp_int(w > max_width ? max_width : w);
}
