/* Pure policies of kindling-reader (see policy.h). No MuPDF calls. */
#include "policy.h"

#include <math.h>
#include <stdio.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

rd_action_t rd_page_action(const kindle_event_t *ev, int w, int h)
{
    if (!ev)
        return RD_ACT_NONE;
    if (ev->type == KINDLE_EVENT_TAP) {
        int x = ev->tap.x, y = ev->tap.y;
        if (x < w / 3)
            return RD_ACT_PREV;
        if (x < 2 * w / 3 && y >= h / 3 && y < 2 * h / 3)
            return RD_ACT_MENU;
        return RD_ACT_NEXT;
    }
    if (ev->type == KINDLE_EVENT_SWIPE) {
        if (ev->swipe.dir == KINDLE_SWIPE_LEFT)
            return RD_ACT_NEXT;
        if (ev->swipe.dir == KINDLE_SWIPE_RIGHT)
            return RD_ACT_PREV;
    }
    return RD_ACT_NONE;
}

/* Distance (px, per axis) from v to the half-open span [a, b). */
static long span_dist(int v, int a, int b)
{
    if (v < a)
        return (long)a - v;
    if (v >= b)
        return (long)v - b + 1;
    return 0;
}

int rd_link_hit(const rd_links_t *l, int x, int y, int slop)
{
    if (!l || l->n <= 0 || !l->v)
        return -1;
    int best = -1;
    long best_d = 0;
    for (int i = 0; i < l->n; i++) {
        const rd_link_t *k = &l->v[i];
        long dx = span_dist(x, k->x0, k->x1), dy = span_dist(y, k->y0, k->y1);
        if (dx > slop || dy > slop)
            continue;
        long d = dx * dx + dy * dy;
        if (d > (long)slop * slop)
            continue;
        if (best < 0 || d < best_d) {
            best = i;
            best_d = d;
        }
    }
    return best;
}

void rd_refresh_init(rd_refresh_t *r, int full_every)
{
    r->since_full = 0;
    r->full_every = RD_FULL_EVERY_DEFAULT;
    if (full_every == 0)
        r->full_every = INT_MAX; /* never: since_full never gets there */
    else if (full_every >= 1 && full_every <= RD_FULL_EVERY_MAX)
        r->full_every = full_every;
    r->turn_mode = RD_TURN_MODE_DEFAULT;
    const char *e = getenv("KINDLING_READER_FULL_EVERY");
    if (e && *e) {
        char *end;
        long v = strtol(e, &end, 10);
        if (*end == '\0' && v >= 1 && v <= 100)
            r->full_every = (int)v;
    }
    e = getenv("KINDLING_READER_TURN_MODE");
    if (e) {
        if (strcmp(e, "gl16") == 0)
            r->turn_mode = KINDLE_REFRESH_GL16;
        else if (strcmp(e, "reagl") == 0)
            r->turn_mode = KINDLE_REFRESH_REAGL;
    }
}

kindle_refresh_mode_t rd_refresh_pick(rd_refresh_t *r, rd_show_t why, int reflowable)
{
    if (!reflowable || why != RD_SHOW_TURN) {
        r->since_full = 0;
        return KINDLE_REFRESH_GC16;
    }
    if (++r->since_full >= r->full_every) {
        r->since_full = 0;
        return KINDLE_REFRESH_GC16;
    }
    return r->turn_mode;
}

static double clamp01(double v)
{
    return v < 0 ? 0 : v > 1 ? 1 : v;
}

double rd_progress_estimate(int chapter, int nchapters, int page, int chapter_pages)
{
    if (nchapters <= 0)
        return 0;
    if (chapter == nchapters - 1 && chapter_pages > 0 && page >= chapter_pages - 1)
        return 1; /* the book's last page: 100%, the mark full width */
    double within = chapter_pages > 0 ? (double)page / chapter_pages : 0;
    return clamp01((chapter + within) / nchapters);
}

static long pages_before(const rd_pages_t *pg, int chapter)
{
    long sum = 0;
    for (int i = 0; i < chapter && i < pg->nchapters; i++)
        sum += pg->pages[i];
    return sum;
}

double rd_progress_exact(const rd_pages_t *pg, int chapter, int page)
{
    if (!pg || !pg->pages || pg->total <= 0)
        return 0;
    if (pg->total == 1)
        return 1;
    return clamp01((double)(pages_before(pg, chapter) + page) / (pg->total - 1));
}

int rd_progress_page_no(const rd_pages_t *pg, int chapter, int page)
{
    if (!pg || !pg->pages)
        return 1;
    return (int)(pages_before(pg, chapter) + page + 1);
}

void rd_progress_label(char *buf, size_t n, int chapter_no, double frac, int page_no, int total)
{
    int pct = (int)floor(clamp01(frac) * 100);
    if (total <= 0)
        snprintf(buf, n, "Chapter %d \xc2\xb7 %d%%", chapter_no, pct);
    else
        snprintf(buf, n, "Chapter %d \xc2\xb7 %d%% \xc2\xb7 page %d of %d", chapter_no, pct, page_no,
                 total);
}

void rd_progress_fixed_label(char *buf, size_t n, int page_no, int total)
{
    snprintf(buf, n, "Page %d of %d", page_no, total);
}

int rd_progress_mark_len(double frac, int width)
{
    long v = lround(frac * width);
    return v < 0 ? 0 : v > width ? width : (int)v;
}

kindle_rect_t rd_progress_mark_rect(double frac, int w, int h)
{
    return (kindle_rect_t){0, h - RD_MARK_BOTTOM, rd_progress_mark_len(frac, w), RD_MARK_H};
}
