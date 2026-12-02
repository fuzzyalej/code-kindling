/* Page view of kindling-reader (see view.h). No MuPDF calls: everything
 * document-related goes through doc.h. */
#include "view.h"

#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "light.h"
#include "style.h"
#include "util.h"

#define PLACEHOLDER_TEXT "This page could not be shown."
#define PLACEHOLDER_GRAY KINDLE_GRAY(4)

/* ---- log ------------------------------------------------------------------ */

static int debug_on(void)
{
    const char *e = getenv("KINDLING_DEBUG");
    return e && *e && strcmp(e, "0") != 0;
}

void rd_log(const char *fmt, ...)
{
    if (!debug_on())
        return;
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    putchar('\n');
    fflush(stdout);
}

const char *rd_refresh_mode_name(kindle_refresh_mode_t m)
{
    static const char *const names[KINDLE_REFRESH_MODE_COUNT] = {
        "GC16", "DU", "A2", "GL16", "AUTO", "GC16_FAST", "REAGL", "REAGLD",
    };
    return (m >= 0 && m < KINDLE_REFRESH_MODE_COUNT) ? names[m] : "?";
}

/* ---- slots ------------------------------------------------------------------ */

static int loc_eq(rd_loc_t a, rd_loc_t b)
{
    return a.chapter == b.chapter && a.page == b.page;
}

static int slot_has(const rd_slot_t *s, rd_loc_t loc)
{
    return s->valid && loc_eq(s->loc, loc);
}

static void swap_slots(rd_view_t *v)
{
    rd_slot_t t = v->cur;
    v->cur = v->next;
    v->next = t;
}

/* White page with "This page could not be shown." centred in the ui font
 * (just the white page without a font). */
static void draw_placeholder(rd_view_t *v, uint8_t *px)
{
    memset(px, KINDLE_WHITE, (size_t)v->w * (size_t)v->h);
    if (!v->fonts.ui)
        return;
    kindle_fb_t *m = kindle_fb_open_mem(v->w, v->h, 0, px);
    if (!m)
        return;
    kindle_text_metrics_t tm = kindle_font_measure(v->fonts.ui, PLACEHOLDER_TEXT);
    int x = (v->w - tm.width_px) / 2, y = (v->h - tm.height_px) / 2;
    kindle_fb_text_clip(m, x < RD_MARGIN_X ? RD_MARGIN_X : x, y, PLACEHOLDER_TEXT, v->fonts.ui,
                        PLACEHOLDER_GRAY, v->w - 2 * RD_MARGIN_X);
    kindle_fb_close(m);
}

static void render_slot(rd_view_t *v, rd_slot_t *s, rd_loc_t loc)
{
    v->renders++;
    s->failed = rd_doc_render(v->doc, loc, s->px, v->w, v->h) != 0;
    if (s->failed)
        draw_placeholder(v, s->px);
    s->loc = loc;
    s->valid = 1;
}

/* v->next holds loc afterwards. */
static void ensure_next(rd_view_t *v, rd_loc_t loc)
{
    if (!slot_has(&v->next, loc))
        render_slot(v, &v->next, loc);
}

/* Fully white (no ink at all). */
static int slot_blank(const rd_view_t *v, const rd_slot_t *s)
{
    size_t n = (size_t)v->w * (size_t)v->h;
    return !s->failed && n > 0 && s->px[0] == KINDLE_WHITE && memcmp(s->px, s->px + 1, n - 1) == 0;
}

static int blank_known(const rd_view_t *v, rd_loc_t loc)
{
    int n = v->nblank < RD_BLANK_CACHE ? v->nblank : RD_BLANK_CACHE;
    for (int i = 0; i < n; i++)
        if (loc_eq(v->blank[i], loc))
            return 1;
    return 0;
}

static void blank_add(rd_view_t *v, rd_loc_t loc)
{
    /* ring: nblank counts up to 2*RD_BLANK_CACHE, then wraps to
     * RD_BLANK_CACHE (same slot index, still "full") */
    v->blank[v->nblank % RD_BLANK_CACHE] = loc;
    if (++v->nblank >= 2 * RD_BLANK_CACHE)
        v->nblank -= RD_BLANK_CACHE;
}

/* May loc be skipped as a blank page? Reflowable, in a chapter of more
 * than one page (a one-page chapter, e.g. a part title, is always shown),
 * and renders without ink. Renders it into v->next if unknown. */
static int is_blank(rd_view_t *v, rd_loc_t loc)
{
    if (!rd_doc_reflowable(v->doc) || rd_doc_chapter_pages(v->doc, loc.chapter) <= 1)
        return 0;
    if (blank_known(v, loc))
        return 1;
    ensure_next(v, loc);
    if (!slot_blank(v, &v->next))
        return 0;
    blank_add(v, loc);
    return 1;
}

/* From `from`, step in dir, skipping up to max_skips blank reflowable pages.
 * 0: *out is the page to show and v->next holds it; 1: book edge (nothing
 * to show; *skipped tells how many blank pages led there). */
static int seek(rd_view_t *v, rd_loc_t from, int dir, int max_skips, int log, rd_loc_t *out,
                int *skipped)
{
    rd_loc_t t = from;
    int skips = 0;
    for (;;) {
        rd_loc_t n;
        int edge = dir > 0 ? rd_doc_next(v->doc, t, &n) : rd_doc_prev(v->doc, t, &n);
        if (edge || loc_eq(n, t)) {
            if (skipped)
                *skipped = skips;
            return 1;
        }
        t = n;
        if (skips >= max_skips || !is_blank(v, t))
            break;
        skips++;
        if (log)
            rd_log("skip blank: %d/%d", t.chapter, t.page);
    }
    ensure_next(v, t);
    *out = t;
    if (skipped)
        *skipped = skips;
    return 0;
}

/* Put loc into v->cur and v->loc, forward past blank pages: at most
 * RD_BLANK_SKIP_MAX in a row, loc itself included. */
static void place(rd_view_t *v, rd_loc_t loc)
{
    if (is_blank(v, loc)) {
        rd_log("skip blank: %d/%d", loc.chapter, loc.page);
        rd_loc_t o;
        if (seek(v, loc, +1, RD_BLANK_SKIP_MAX - 1, 1, &o, NULL) == 0)
            loc = o;
    }
    if (slot_has(&v->next, loc))
        swap_slots(v);
    else if (!slot_has(&v->cur, loc))
        render_slot(v, &v->cur, loc);
    v->loc = loc;
    v->prerendered = 0;
}

/* ---- position ---------------------------------------------------------------- */

static void save_pos(rd_view_t *v)
{
    if (!v->have_key || !v->doc)
        return;
    int n = rd_doc_chapter_pages(v->doc, v->loc.chapter);
    rd_pos_t p = {v->loc.chapter, v->loc.page, rd_chfrac(v->loc.page, n), v->set.size_idx,
                  v->set.face, RD_LAYOUT_VERSION};
    errno = 0;
    if (rd_pos_save(&v->key, &p) != 0) {
        const char *why = errno ? strerror(errno) : "cannot write";
        fprintf(stderr, "kindling-reader: save failed: %s\n", why);
        rd_log("save failed: %s", why);
    }
}

/* A shown page, never a blank-first one unless nothing else exists. */
static rd_loc_t restore_loc(rd_view_t *v)
{
    rd_loc_t loc = {0, 0};
    rd_pos_t pos;
    int nch = rd_doc_chapters(v->doc);
    if (v->have_key && rd_pos_load(&v->key, &pos) == 0 && pos.chapter >= 0 && pos.chapter < nch) {
        int n = rd_doc_chapter_pages(v->doc, pos.chapter);
        loc.chapter = pos.chapter; /* empty now: the next page after it (below) */
        if (n > 0)
            loc.page = rd_pos_resolve(&pos, RD_LAYOUT_VERSION, v->set.size_idx, v->set.face, n);
    }
    if (!rd_doc_valid(v->doc, loc)) {
        rd_loc_t o, start = {loc.chapter, -1};
        if (rd_doc_next(v->doc, start, &o) == 0 && rd_doc_valid(v->doc, o))
            loc = o;
        else
            loc = (rd_loc_t){0, 0};
    }
    return loc;
}

/* ---- view ------------------------------------------------------------------- */

/* rd_view_open; force: settings to use instead of settings.conf (a restyle
 * whose save failed still applies); show: draw + refresh the page. */
static int open_impl(rd_view_t *v, kindle_fb_t *fb, const char *path, char *err, size_t n,
                     const rd_settings_t *force, int show, int keep_fonts)
{
    if (err && n)
        err[0] = 0;
    v->fb = fb;
    v->path = path;
    v->w = kindle_fb_width(fb);
    v->h = kindle_fb_height(fb);
    v->mode = RD_MODE_PAGE;
    if (force)
        v->set = *force;
    else
        rd_settings_load(&v->set);
    v->set.size_idx = rd_size_clamp(v->set.size_idx);
    if (v->set.face < 0 || v->set.face >= RD_FACE_COUNT)
        v->set.face = RD_FACE_LITERATA;
    rd_refresh_init(&v->refresh, v->set.full_every);

    v->doc = rd_doc_open(path, err, n);
    if (!v->doc)
        goto fail;
    if (v->w <= 0 || v->h <= 0 ||
        rd_doc_layout(v->doc, v->w, v->h, rd_size_px[v->set.size_idx], v->set.face) != 0) {
        if (err && n)
            snprintf(err, n, "cannot lay out the document");
        goto fail;
    }
    size_t sz = (size_t)v->w * (size_t)v->h;
    v->cur.px = malloc(sz);
    v->next.px = malloc(sz);
    if (!v->cur.px || !v->next.px) {
        if (err && n)
            snprintf(err, n, "out of memory");
        goto fail;
    }
    v->have_key = rd_book_key(path, &v->key) == 0;
    if (v->have_key && rd_state_mkdir() != 0)
        fprintf(stderr, "kindling-reader: cannot create the state directory\n");
    if (v->have_key && rd_doc_reflowable(v->doc) &&
        rd_pages_load(&v->key, RD_LAYOUT_VERSION, rd_size_px[v->set.size_idx], v->set.face, v->w,
                      v->h, &v->pages) == 0) {
        v->have_pages = v->pages.nchapters == rd_doc_chapters(v->doc);
        if (!v->have_pages)
            rd_pages_free(&v->pages);
    }
    rd_doc_title(v->doc, path, v->title, sizeof v->title);
    if (rd_doc_toc(v->doc, &v->toc) != 0)
        memset(&v->toc, 0, sizeof v->toc);
    if (v->toc.n > 0) {
        v->toc_locs = malloc((size_t)v->toc.n * sizeof *v->toc_locs);
        v->toc_resolved = calloc((size_t)v->toc.n, 1);
        if (!v->toc_locs || !v->toc_resolved) {
            free(v->toc_locs);
            free(v->toc_resolved);
            v->toc_locs = NULL;
            v->toc_resolved = NULL;
        } else {
            for (int i = 0; i < v->toc.n; i++)
                v->toc_locs[i] = v->toc.v[i].loc;
        }
    }

    place(v, restore_loc(v));
    rd_log("open at %d/%d", v->loc.chapter, v->loc.page);
    if (show)
        rd_view_show(v, RD_SHOW_JUMP);
    return 0;

fail:
    if (keep_fonts)
        memset(&v->fonts, 0, sizeof v->fonts); /* the caller still owns them */
    rd_view_close(v);
    return -1;
}

int rd_view_open(rd_view_t *v, kindle_fb_t *fb, const char *path, char *err, size_t n)
{
    return open_impl(v, fb, path, err, n, NULL, 1, 0);
}

/* v->cur and the progress mark into fb (no refresh). */
static void draw_page(rd_view_t *v)
{
    kindle_fb_blit(v->fb, kindle_fb_bounds(v->fb), v->cur.px);
    kindle_fb_rect(v->fb, rd_progress_mark_rect(rd_view_progress(v), v->w, v->h), RD_MARK_GRAY);
}

static void refresh(rd_view_t *v, kindle_rect_t r, kindle_refresh_mode_t mode, int full)
{
    uint32_t m = kindle_fb_refresh_ex(v->fb, r, mode, full);
    if (m)
        v->page_marker = m; /* every refresh here covers part of the page */
    rd_log("refresh: %s full=%d", rd_refresh_mode_name(mode), full);
}

void rd_view_show(rd_view_t *v, rd_show_t why)
{
    if (!v->doc)
        return;
    if (!slot_has(&v->cur, v->loc)) {
        if (slot_has(&v->next, v->loc))
            swap_slots(v);
        else
            render_slot(v, &v->cur, v->loc);
    }
    draw_page(v);
    if ((why == RD_SHOW_TURN || why == RD_SHOW_CHAPTER_START) &&
        kindle_fb_wait_recent(v->fb, v->page_marker, RD_TURN_WAIT_MS) == 0)
        rd_log("wait: previous update");
    kindle_refresh_mode_t mode = rd_refresh_pick(&v->refresh, why, rd_doc_reflowable(v->doc));
    rd_log("page: %d/%d", v->loc.chapter, v->loc.page);
    refresh(v, kindle_fb_bounds(v->fb), mode, mode == KINDLE_REFRESH_GC16);
    save_pos(v); /* the fsync overlaps the panel update */
}

void rd_view_turn(rd_view_t *v, int dir)
{
    rd_view_turn_by(v, dir);
}

void rd_view_turn_by(rd_view_t *v, int n)
{
    if (!v->doc || n == 0)
        return;
    int dir = n > 0 ? +1 : -1, steps = n > 0 ? n : -n;
    rd_loc_t from = v->loc, mid = from, t;
    /* all but the last step: walk only (nothing rendered, no blank check) */
    for (int i = 1; i < steps; i++) {
        rd_loc_t o;
        int edge = dir > 0 ? rd_doc_next(v->doc, mid, &o) : rd_doc_prev(v->doc, mid, &o);
        if (edge || loc_eq(o, mid))
            break;
        mid = o;
    }
    int skips = 0;
    if (seek(v, mid, dir, RD_BLANK_SKIP_MAX, 1, &t, &skips) != 0) {
        if (loc_eq(mid, from))
            return; /* edge: nothing drawn, nothing refreshed */
        t = mid;    /* the edge came during the walk: show its last page */
        skips = 0;
        ensure_next(v, t);
    }
    swap_slots(v); /* next held t */
    v->loc = t;
    v->prerendered = 0;
    /* A chapter start is page 0 of a new chapter, or the first page after
     * the blank pages that open it. */
    int start = dir > 0 && t.chapter != from.chapter && t.page <= skips;
    rd_view_show(v, start ? RD_SHOW_CHAPTER_START : RD_SHOW_TURN);
}

/* 0 shown, -1 nothing to show (nothing drawn). */
static int jump_impl(rd_view_t *v, rd_loc_t loc)
{
    if (!v->doc)
        return -1;
    if (!rd_doc_valid(v->doc, loc)) {
        rd_loc_t o, start = {loc.chapter, -1};
        if (rd_doc_next(v->doc, start, &o) != 0 || !rd_doc_valid(v->doc, o))
            return -1;
        loc = o;
    }
    place(v, loc);
    rd_view_show(v, RD_SHOW_JUMP);
    return 0;
}

void rd_view_jump(rd_view_t *v, rd_loc_t loc)
{
    (void)jump_impl(v, loc);
}

int rd_view_idle_pending(const rd_view_t *v)
{
    return v->doc && !v->prerendered;
}

static const rd_links_t *cur_links(rd_view_t *v);

void rd_view_idle(rd_view_t *v)
{
    if (!rd_view_idle_pending(v))
        return;
    v->prerendered = 1;
    rd_loc_t t;
    (void)seek(v, v->loc, +1, RD_BLANK_SKIP_MAX, 0, &t, NULL);
    (void)cur_links(v);
}

/* ---- page-count helper -------------------------------------------------------- */

static int pages_wanted(const rd_view_t *v)
{
    return v->doc && !v->helper && !v->pages_tried && !v->have_pages && v->have_key &&
           rd_doc_reflowable(v->doc) && v->w == RD_PAGINATE_W && v->h == RD_PAGINATE_H;
}

/* The sleep-cover helper, once per view (see view.h). */
static void sleep_cover_start(rd_view_t *v)
{
    if (v->sleep_tried || !v->doc || !v->have_key || v->helper > 0 || v->sleep_helper > 0 ||
        pages_wanted(v))
        return;
    v->sleep_tried = 1;
    char dir[PATH_MAX], out[PATH_MAX], pgm[PATH_MAX];
    struct stat st;
    if (rd_kindling_dir(dir, sizeof dir) != 0 || stat(dir, &st) != 0 || !S_ISDIR(st.st_mode) ||
        kl_snprintf(out, sizeof out, "%s/covers", dir) != 0 ||
        kl_snprintf(pgm, sizeof pgm, "%s/%s-sleep.pgm", out, v->key.hex) != 0)
        return;
    if (access(pgm, F_OK) == 0)
        return; /* saved before */
    if (mkdir(out, 0755) != 0 && errno != EEXIST)
        return;
    const char *const argv[] = {"kindling-reader", "--sleep-cover", v->path, out, NULL};
    v->sleep_helper = rd_helper_start(argv, "sleep-cover");
}

void rd_view_pages_start(rd_view_t *v)
{
    if (rd_view_idle_pending(v))
        return;
    if (pages_wanted(v)) {
        v->pages_tried = 1;
        v->helper = rd_paginate_start(v->path, v->set.size_idx, v->set.face);
    }
    sleep_cover_start(v);
}

static void draw_menu(rd_view_t *v, const char *position);

void rd_view_pages_poll(rd_view_t *v, int draw)
{
    if (v->sleep_helper > 0) {
        int r = rd_paginate_poll(&v->sleep_helper);
        if (r != 0)
            rd_log("sleep-cover: %s", r > 0 ? "done" : "failed");
    }
    if (v->helper <= 0)
        return;
    int r = rd_paginate_poll(&v->helper);
    if (r == 0)
        return;
    if (r > 0 && v->doc && !v->have_pages &&
        rd_pages_load(&v->key, RD_LAYOUT_VERSION, rd_size_px[v->set.size_idx], v->set.face, v->w,
                      v->h, &v->pages) == 0) {
        v->have_pages = v->pages.nchapters == rd_doc_chapters(v->doc);
        if (!v->have_pages)
            rd_pages_free(&v->pages);
    }
    if (!v->have_pages) {
        rd_log("pages: failed");
        return;
    }
    rd_log("pages: total %d", v->pages.total);
    if (draw && v->mode == RD_MODE_MENU) {
        /* the open menu switches to "page X of Y": its sheet redrawn in fb
         * (identical but for the position text), only that rect DU */
        char pos[128];
        rd_view_position(v, pos, sizeof pos);
        rd_log("position: %s", pos);
        draw_menu(v, pos);
        refresh(v, v->menu.position, KINDLE_REFRESH_DU, 0);
    }
}

void rd_view_pages_cancel(rd_view_t *v)
{
    rd_paginate_cancel(&v->helper);
    rd_helper_cancel(&v->sleep_helper, "sleep-cover");
}

void rd_view_close(rd_view_t *v)
{
    rd_view_pages_cancel(v); /* before the memset below forgets its pid */
    if (v->doc && v->cur.valid)
        save_pos(v);
    rd_toc_free(&v->toc);
    rd_links_free(&v->links);
    free(v->toc_locs);
    free(v->toc_resolved);
    if (v->have_pages)
        rd_pages_free(&v->pages);
    v->have_pages = 0;
    rd_doc_close(v->doc);
    v->doc = NULL;
    free(v->cur.px);
    free(v->next.px);
    rd_ui_fonts_free(&v->fonts);
    memset(v, 0, sizeof *v); /* as before rd_view_open: no stale slot, blank cache or loc */
}

double rd_view_progress(const rd_view_t *v)
{
    if (!v->doc)
        return 0;
    if (rd_doc_reflowable(v->doc) && v->have_pages)
        return rd_progress_exact(&v->pages, v->loc.chapter, v->loc.page);
    return rd_progress_estimate(v->loc.chapter, rd_doc_chapters(v->doc), v->loc.page,
                                rd_doc_cached_pages(v->doc, v->loc.chapter));
}

/* ---- position text ----------------------------------------------------------- */

int rd_view_toc_current(rd_view_t *v)
{
    if (!v->doc || v->toc.n <= 0)
        return -1;
    if (!v->toc_locs)
        return rd_toc_current(&v->toc, v->loc);
    for (int i = 0; i < v->toc.n; i++) {
        if (v->toc_resolved[i] || v->toc.v[i].loc.chapter != v->loc.chapter)
            continue; /* never resolve entries of other chapters */
        rd_loc_t r;
        if (rd_doc_toc_resolve(v->doc, &v->toc.v[i], &r) == 0 && r.chapter >= 0 && r.page >= 0)
            v->toc_locs[i] = r;
        v->toc_resolved[i] = 1;
    }
    return rd_toc_current_at(&v->toc, v->toc_locs, v->loc);
}

void rd_view_position(rd_view_t *v, char *buf, size_t n)
{
    if (!n)
        return;
    buf[0] = 0;
    if (!v->doc)
        return;
    if (!rd_doc_reflowable(v->doc)) {
        long before = 0, total = 0;
        int nch = rd_doc_chapters(v->doc);
        for (int c = 0; c < nch; c++) {
            int p = rd_doc_chapter_pages(v->doc, c);
            if (p <= 0)
                continue;
            total += p;
            if (c < v->loc.chapter)
                before += p;
        }
        rd_progress_fixed_label(buf, n, (int)(before + v->loc.page + 1), (int)total);
        return;
    }
    (void)rd_view_toc_current(v); /* resolves this chapter's entries into toc_locs */
    int chapter_no = rd_toc_chapter_no_at(&v->toc, v->toc_locs, v->loc);
    if (v->have_pages)
        rd_progress_label(buf, n, chapter_no, rd_view_progress(v),
                          rd_progress_page_no(&v->pages, v->loc.chapter, v->loc.page),
                          v->pages.total);
    else
        rd_progress_label(buf, n, chapter_no, rd_view_progress(v), 0, 0);
}

/* ---- menu --------------------------------------------------------------------- */

static void draw_menu(rd_view_t *v, const char *position)
{
    rd_menu_draw(v->fb, &v->fonts, &v->menu, v->title, position, v->set.size_idx, v->set.face,
                 v->light);
}

void rd_view_menu_open(rd_view_t *v)
{
    if (!v->doc)
        return;
    char pos[128];
    rd_menu_layout(v->w, v->h, rd_doc_reflowable(v->doc), v->toc.n > 0, &v->menu);
    rd_view_position(v, pos, sizeof pos);
    rd_log("position: %s", pos);
    v->light = rd_light_get(); /* the launcher or a reboot may have changed it */
    draw_menu(v, pos);
    v->mode = RD_MODE_MENU;
    refresh(v, v->menu.bar, KINDLE_REFRESH_DU, 0);
    refresh(v, v->menu.sheet, KINDLE_REFRESH_DU, 0);
}

/* Rows of v->cur (bar and sheet span the full width) back into r. */
static void restore_rows(rd_view_t *v, kindle_rect_t r)
{
    r = kindle_rect_intersect(r, kindle_fb_bounds(v->fb));
    if (r.w != v->w || r.h <= 0)
        return;
    kindle_fb_blit(v->fb, r, v->cur.px + (size_t)r.y * (size_t)v->w);
}

void rd_view_menu_close(rd_view_t *v)
{
    if (!v->doc || v->mode != RD_MODE_MENU)
        return;
    restore_rows(v, v->menu.bar);
    restore_rows(v, v->menu.sheet);
    kindle_rect_t mark = rd_progress_mark_rect(rd_view_progress(v), v->w, v->h);
    kindle_fb_rect(v->fb, kindle_rect_intersect(mark, v->menu.sheet), RD_MARK_GRAY);
    kindle_fb_rect(v->fb, kindle_rect_intersect(mark, v->menu.bar), RD_MARK_GRAY);
    v->mode = RD_MODE_PAGE;
    refresh(v, v->menu.bar, KINDLE_REFRESH_GL16, 0);
    refresh(v, v->menu.sheet, KINDLE_REFRESH_GL16, 0);
}

/* White screen with "This book could not be reopened." and the reason,
 * GC16 (the last thing shown before the reader exits). */
static void error_screen(kindle_fb_t *fb, const rd_ui_fonts_t *f, const char *why)
{
    int w = kindle_fb_width(fb), h = kindle_fb_height(fb);
    kindle_fb_clear(fb, KINDLE_WHITE);
    const char *lines[2] = {"This book could not be reopened.", why};
    kindle_font_t *fonts[2] = {f->ui, f->ui_small ? f->ui_small : f->ui};
    int y = h / 2 - 40;
    for (int i = 0; i < 2; i++) {
        if (!fonts[i] || !lines[i] || !*lines[i])
            continue;
        kindle_text_metrics_t tm = kindle_font_measure(fonts[i], lines[i]);
        int x = (w - tm.width_px) / 2;
        kindle_fb_text_clip(fb, x < RD_MARGIN_X ? RD_MARGIN_X : x, y, lines[i], fonts[i],
                            KINDLE_BLACK, w - 2 * RD_MARGIN_X);
        y += tm.height_px + 16;
    }
    kindle_fb_refresh_ex(fb, kindle_fb_bounds(fb), KINDLE_REFRESH_GC16, 1);
    rd_log("refresh: GC16 full=1");
}

/* New size/face: save the position, close + reopen (relayout; .pos
 * restores the place), save the settings once that worked, page + menu in
 * one GC16. Failure: back to the old settings; failing that, error screen
 * and RD_VIEW_EXIT (v closed, v->error set). */
static rd_view_result_t restyle(rd_view_t *v, rd_settings_t ns)
{
    save_pos(v); /* with the old size/face: the reopen derives the page from chfrac */
    rd_settings_t old = v->set;
    kindle_fb_t *fb = v->fb;
    const char *path = v->path;
    rd_ui_fonts_t fonts = v->fonts;
    int light = v->light;
    memset(&v->fonts, 0, sizeof v->fonts); /* kept across the reopen */
    rd_view_close(v);
    v->fonts = fonts;
    v->light = light;
    char err[256];
    if (open_impl(v, fb, path, err, sizeof err, &ns, 0, 1) == 0) {
        if (rd_settings_save(&ns) != 0)
            fprintf(stderr, "kindling-reader: cannot save settings\n");
    } else {
        fprintf(stderr, "kindling-reader: %s: %s\n", path, err);
        v->fonts = fonts;
        char err2[256];
        if (open_impl(v, fb, path, err2, sizeof err2, &old, 0, 1) != 0) {
            fprintf(stderr, "kindling-reader: %s: %s\n", path, err2);
            error_screen(fb, &fonts, err);
            rd_ui_fonts_free(&fonts);
            snprintf(v->error, sizeof v->error, "%s", err[0] ? err : "cannot reopen the book");
            return RD_VIEW_EXIT;
        }
    }
    char pos[128];
    rd_menu_layout(v->w, v->h, rd_doc_reflowable(v->doc), v->toc.n > 0, &v->menu);
    rd_view_position(v, pos, sizeof pos);
    draw_page(v);
    draw_menu(v, pos);
    v->mode = RD_MODE_MENU;
    v->refresh.since_full = 0;
    rd_log("page: %d/%d", v->loc.chapter, v->loc.page);
    refresh(v, kindle_fb_bounds(fb), KINDLE_REFRESH_GC16, 1);
    save_pos(v);
    return RD_VIEW_CONTINUE;
}

rd_view_result_t rd_view_menu_tap(rd_view_t *v, int x, int y)
{
    if (!v->doc || v->mode != RD_MODE_MENU)
        return RD_VIEW_CONTINUE;
    rd_settings_t ns = v->set;
    rd_menu_hit_t hit = rd_menu_hit(&v->menu, x, y);
    switch (hit) {
    case RD_MENU_CLOSE:
        rd_view_menu_close(v);
        return RD_VIEW_CONTINUE;
    case RD_MENU_STAY:
        return RD_VIEW_CONTINUE;
    case RD_MENU_LIBRARY:
        return RD_VIEW_EXIT;
    case RD_MENU_CONTENTS:
        rd_view_toc_open(v);
        return RD_VIEW_CONTINUE;
    case RD_MENU_SMALLER:
        ns.size_idx--;
        break;
    case RD_MENU_LARGER:
        ns.size_idx++;
        break;
    case RD_MENU_LITERATA:
        ns.face = RD_FACE_LITERATA;
        break;
    case RD_MENU_INTER:
        ns.face = RD_FACE_INTER;
        break;
    case RD_MENU_LIGHT_MINUS:
    case RD_MENU_LIGHT_PLUS:
    case RD_MENU_LIGHT_BAR: {
        int nl = rd_menu_light_level(&v->menu, hit, x, v->light);
        if (nl < 0 || nl == v->light)
            return RD_VIEW_CONTINUE;
        if (rd_light_set(nl) != 0) {
            fprintf(stderr, "kindling-reader: cannot write the frontlight control file\n");
            return RD_VIEW_CONTINUE;
        }
        v->light = nl;
        rd_log("light: %d", nl);
        rd_menu_draw_light(v->fb, &v->fonts, &v->menu, nl);
        refresh(v, v->menu.light, KINDLE_REFRESH_DU, 0);
        return RD_VIEW_CONTINUE;
    }
    }
    if (ns.size_idx < 0 || ns.size_idx >= RD_SIZE_COUNT ||
        (ns.size_idx == v->set.size_idx && ns.face == v->set.face))
        return RD_VIEW_CONTINUE; /* end of the ladder / same face */
    return restyle(v, ns);
}

/* ---- contents ------------------------------------------------------------------ */

static void draw_toc(rd_view_t *v)
{
    rd_toc_draw(v->fb, &v->fonts, &v->toc, v->toc_page, rd_view_toc_current(v));
    refresh(v, kindle_fb_bounds(v->fb), KINDLE_REFRESH_GC16, 1);
}

void rd_view_toc_open(rd_view_t *v)
{
    if (!v->doc)
        return;
    int cur = rd_view_toc_current(v);
    v->toc_page = cur < 0 ? 0 : cur / RD_TOC_PER_PAGE;
    v->mode = RD_MODE_TOC;
    draw_toc(v);
}

void rd_view_toc_page(rd_view_t *v, int delta)
{
    if (!v->doc || v->mode != RD_MODE_TOC)
        return;
    int p = v->toc_page + delta;
    if (delta == 0 || p < 0 || p >= rd_toc_page_count(v->toc.n))
        return;
    v->toc_page = p;
    draw_toc(v);
}

rd_view_result_t rd_view_toc_tap(rd_view_t *v, int x, int y)
{
    if (!v->doc || v->mode != RD_MODE_TOC)
        return RD_VIEW_CONTINUE;
    rd_toc_hit_t hit = rd_toc_hit(v->w, v->h, v->toc_page, v->toc.n, x, y);
    switch (hit.kind) {
    case RD_TOC_NONE:
        break;
    case RD_TOC_BACK:
        v->mode = RD_MODE_PAGE;
        rd_view_show(v, RD_SHOW_REDRAW);
        break;
    case RD_TOC_PREV_PAGE:
        rd_view_toc_page(v, -1);
        break;
    case RD_TOC_NEXT_PAGE:
        rd_view_toc_page(v, +1);
        break;
    case RD_TOC_ENTRY: {
        const rd_toc_entry_t *e = &v->toc.v[hit.entry];
        rd_loc_t loc;
        if (rd_doc_toc_resolve(v->doc, e, &loc) != 0)
            loc = e->loc;
        if (!rd_doc_valid(v->doc, loc))
            loc = (rd_loc_t){e->loc.chapter, 0};
        v->mode = RD_MODE_PAGE;
        if (jump_impl(v, loc) != 0)
            rd_view_show(v, RD_SHOW_REDRAW); /* nothing there: back to the page */
        break;
    }
    }
    return RD_VIEW_CONTINUE;
}

/* ---- links --------------------------------------------------------------------- */

/* The current page's internal links, loaded once per page (none on error). */
static const rd_links_t *cur_links(rd_view_t *v)
{
    if (v->links_valid && loc_eq(v->links_loc, v->loc))
        return &v->links;
    rd_links_free(&v->links);
    if (v->doc)
        (void)rd_doc_links(v->doc, v->loc, v->w, v->h, &v->links);
    v->links_loc = v->loc;
    v->links_valid = 1;
    return &v->links;
}

/* The link under (x, y) if it resolves: its index, *to = the target
 * ({chapter, 0} if that page is not valid); -1 if no link there or it does
 * not resolve. Each link is resolved once per page (cached in the link). */
static int link_at(rd_view_t *v, int x, int y, rd_loc_t *to)
{
    if (!v->doc)
        return -1;
    const rd_links_t *l = cur_links(v);
    int i = rd_link_hit(l, x, y, RD_LINK_SLOP);
    if (i < 0)
        return -1;
    rd_link_t *e = &l->v[i];
    if (e->resolved == 0) {
        rd_loc_t loc;
        if (rd_doc_link_resolve(v->doc, e->uri, &loc) != 0) {
            rd_log("link: %s unresolved", e->uri);
            e->resolved = -1;
        } else {
            if (!rd_doc_valid(v->doc, loc))
                loc = (rd_loc_t){loc.chapter, 0};
            e->to = loc;
            e->resolved = 1;
        }
    }
    if (e->resolved < 0)
        return -1;
    if (to)
        *to = e->to;
    return i;
}

int rd_view_follow_link(rd_view_t *v, int x, int y)
{
    rd_loc_t loc;
    int i = link_at(v, x, y, &loc);
    if (i < 0)
        return -1;
    rd_log("link: %s -> %d/%d", v->links.v[i].uri, loc.chapter, loc.page);
    v->mode = RD_MODE_PAGE;
    return jump_impl(v, loc);
}

rd_action_t rd_view_page_action(rd_view_t *v, const kindle_event_t *ev)
{
    if (ev && ev->type == KINDLE_EVENT_TAP && link_at(v, ev->tap.x, ev->tap.y, NULL) >= 0)
        return RD_ACT_LINK;
    return rd_page_action(ev, v->w, v->h);
}

rd_view_result_t rd_view_event(rd_view_t *v, const kindle_event_t *ev)
{
    if (!v->doc || !ev)
        return RD_VIEW_CONTINUE;
    switch (v->mode) {
    case RD_MODE_PAGE:
        switch (rd_view_page_action(v, ev)) {
        case RD_ACT_PREV:
            rd_view_turn(v, -1);
            break;
        case RD_ACT_NEXT:
            rd_view_turn(v, +1);
            break;
        case RD_ACT_MENU:
            rd_view_menu_open(v);
            break;
        case RD_ACT_LINK:
            (void)rd_view_follow_link(v, ev->tap.x, ev->tap.y);
            break;
        case RD_ACT_NONE:
            break;
        }
        return RD_VIEW_CONTINUE;
    case RD_MODE_MENU:
        if (ev->type == KINDLE_EVENT_TAP)
            return rd_view_menu_tap(v, ev->tap.x, ev->tap.y);
        return RD_VIEW_CONTINUE;
    case RD_MODE_TOC:
        if (ev->type == KINDLE_EVENT_TAP)
            return rd_view_toc_tap(v, ev->tap.x, ev->tap.y);
        if (ev->type == KINDLE_EVENT_SWIPE && ev->swipe.dir == KINDLE_SWIPE_LEFT)
            rd_view_toc_page(v, +1);
        else if (ev->type == KINDLE_EVENT_SWIPE && ev->swipe.dir == KINDLE_SWIPE_RIGHT)
            rd_view_toc_page(v, -1);
        return RD_VIEW_CONTINUE;
    }
    return RD_VIEW_CONTINUE;
}
