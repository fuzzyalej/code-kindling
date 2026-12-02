/* libkindle-eink internal helpers shared between translation units. */
#ifndef KINDLE_INTERNAL_H
#define KINDLE_INTERNAL_H

#include "kindle-eink.h"

/* Clip r to clip (both half-open). Uses 64-bit math so huge or negative
 * values cannot overflow. Returns 0 (and leaves r untouched) if empty. */
static inline int kindle__clip(kindle_rect_t *r, kindle_rect_t clip)
{
    if (r->w <= 0 || r->h <= 0 || clip.w <= 0 || clip.h <= 0)
        return 0;
    long long x0 = r->x, y0 = r->y;
    long long x1 = x0 + r->w, y1 = y0 + r->h;
    long long cx0 = clip.x, cy0 = clip.y;
    long long cx1 = cx0 + clip.w, cy1 = cy0 + clip.h;
    if (x0 < cx0) x0 = cx0;
    if (y0 < cy0) y0 = cy0;
    if (x1 > cx1) x1 = cx1;
    if (y1 > cy1) y1 = cy1;
    if (x1 <= x0 || y1 <= y0)
        return 0;
    r->x = (int)x0;
    r->y = (int)y0;
    r->w = (int)(x1 - x0);
    r->h = (int)(y1 - y0);
    return 1;
}

static inline kindle_rect_t kindle__fb_rect(const kindle_fb_t *fb)
{
    kindle_rect_t r = {0, 0, fb->width, fb->height};
    return r;
}

/* Unchecked pixel access; caller guarantees 0 <= x < width, 0 <= y < height. */
static inline uint8_t *kindle__px(const kindle_fb_t *fb, int x, int y)
{
    return fb->pixels + (size_t)y * (size_t)fb->stride + (size_t)x;
}

static inline uint8_t kindle__enc(const kindle_fb_t *fb, uint8_t gray)
{
    return fb->invert ? (uint8_t)(255 - gray) : gray;
}

/* kindle-font.c: f at another pixel size, loaded from f's file on first use
 * and owned by f (freed by kindle_font_free(f); at most 4 sizes per font).
 * Returns f itself for its own size or if loading fails. */
kindle_font_t *kindle__font_sized(kindle_font_t *f, int size_px);
/* Height of 'H' above the baseline in px (the cap height). */
int kindle__font_cap_px(kindle_font_t *f);

#endif
