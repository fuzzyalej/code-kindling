/* Page view of kindling-reader: the current page on screen, the next page
 * prerendered, the progress mark, refresh policy and position saving.
 *
 * Debug log (KINDLING_DEBUG=1, stdout, one line each): "open at C/P",
 * "page: C/P", "refresh: <MODE> full=<0|1>", "skip blank: C/P",
 * "save failed: <reason>", "position: <text>" (each time the menu opens),
 * "pages: total N" (helper done, cache reloaded), "pages: failed" (plus
 * paginate.h's "pages: started" / "pages: cancelled"), "wait: previous
 * update" (a turn waited for the panel, see rd_view_show), "link: URI ->
 * C/P" / "link: URI unresolved" (rd_view_page_action).
 * Later tasks grep these lines. */
#ifndef KINDLING_READER_VIEW_H
#define KINDLING_READER_VIEW_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#include "doc.h"
#include "fonts.h"
#include "kindle-eink.h"
#include "menu.h"
#include "paginate.h"
#include "policy.h"
#include "store.h"
#include "toc.h"

typedef enum { RD_MODE_PAGE = 0, RD_MODE_MENU, RD_MODE_TOC } rd_mode_t;
typedef enum { RD_VIEW_CONTINUE = 0, RD_VIEW_EXIT } rd_view_result_t;
/* A rendered screen (w*h gray, stride w); valid = px holds loc; failed =
 * the render failed and px holds the placeholder. */
typedef struct { rd_loc_t loc; int valid, failed; uint8_t *px; } rd_slot_t;

#define RD_BLANK_SKIP_MAX 2 /* consecutive blank pages skipped by a turn */
#define RD_BLANK_CACHE 8    /* blank pages remembered (no re-render) */
/* A turn's refresh waits for the last update the view submitted (a page,
 * but also menu-close rows or a position-text update: page_marker) while
 * it may still run: GL16 takes ~490 ms on the PW2, GC16 a little longer. A
 * new partial update submitted over a running one is merged with it by the
 * EPDC (text of both pages overlaps). */
#define RD_TURN_WAIT_MS 700

typedef struct rd_view {
    kindle_fb_t *fb;
    rd_ui_fonts_t fonts; /* set by the caller before rd_view_open; owned by the view */
    rd_doc_t *doc;
    const char *path;
    rd_key_t key;
    int have_key;
    rd_settings_t set;
    rd_refresh_t refresh;
    rd_loc_t loc;
    rd_slot_t cur, next;
    rd_pages_t pages;
    int have_pages;
    rd_toc_t toc;
    /* Per-entry locs for "current entry" decisions: toc.v[i].loc, with the
     * #fragment resolved (rd_doc_toc_resolve) once for entries listed in a
     * chapter the reader has been in; NULL if out of memory (listed locs). */
    rd_loc_t *toc_locs;
    unsigned char *toc_resolved;
    char title[256];
    rd_mode_t mode;
    rd_menu_layout_t menu; /* RD_MODE_MENU */
    int light;             /* RD_MODE_MENU: frontlight 0..100, -1 unknown (light.h) */
    int toc_page;          /* RD_MODE_TOC */
    pid_t helper;    /* page-count helper (paginate.h), 0 if none */
    int pages_tried; /* a helper ran (or could not start) for this view */
    pid_t sleep_helper; /* sleep-cover helper (cover.h --sleep-cover), 0 if none */
    int sleep_tried;    /* checked (and maybe started) for this view */
    int w, h;
    int renders;     /* rd_doc_render calls so far (tests) */
    int prerendered; /* rd_view_idle done for loc */
    uint32_t page_marker; /* last update the view submitted, any kind (0: none) */
    rd_links_t links; /* internal links of links_loc (links_valid) */
    rd_loc_t links_loc;
    int links_valid;
    rd_loc_t blank[RD_BLANK_CACHE]; /* pages known to render all white */
    int nblank;
    /* Why the last call returned RD_VIEW_EXIT for a failure ("" for Library):
     * set when a restyle could neither reopen the book with the new settings
     * nor with the old ones (v is closed then, an error screen is on fb).
     * Read it before rd_view_close (which zeroes v). */
    char error[256];
} rd_view_t;

/* v zeroed by the caller, who may set v->fonts first.
 * Loads settings, opens + lays out the document (fb size), restores the
 * position (.pos via rd_pos_resolve, else the start; past a blank page) and
 * shows it (GC16). 0, or -1 with a message in err (v is then closed). */
int rd_view_open(rd_view_t *v, kindle_fb_t *fb, const char *path, char *err, size_t n);
/* +1 / -1, skipping up to RD_BLANK_SKIP_MAX blank reflowable pages in a row
 * (never the only page of a chapter); no-op (nothing drawn or refreshed) at
 * the edges, also when only blank pages lie before the edge. */
void rd_view_turn(rd_view_t *v, int dir);
/* n pages forward (n > 0) or back (n < 0) in one step: coalesced turn
 * gestures. Only the target page is rendered; one refresh. Stops at the
 * book edges; no-op (nothing drawn) when n is 0 or the page would not
 * change. rd_view_turn(v, d) is rd_view_turn_by(v, d).
 * Blank pages: the first |n|-1 steps are a plain walk (rd_doc_next/prev,
 * nothing rendered), so a blank page on the way counts as a step and is
 * not skipped; only the last step skips blank pages, like a single turn
 * (up to RD_BLANK_SKIP_MAX in a row). A burst that crosses a Gutenberg
 * blank chapter opening therefore lands one page short per blank page
 * crossed, compared with the same turns made one by one (e.g. P with P+1
 * blank, +2: single turns show P+2 then P+3, netted shows P+2). If the
 * book edge comes before the last step lands (during the walk, or only
 * blank pages lie between the walk's end and the edge), the page the walk
 * reached is shown, even if it is blank. Skipping per step would render every page walked over (the
 * blank check renders), which the netting exists to avoid. */
void rd_view_turn_by(rd_view_t *v, int n);
/* Go to loc and show it (RD_SHOW_JUMP). A blank loc is skipped forward, at
 * most RD_BLANK_SKIP_MAX pages in a row including loc itself, never when
 * loc's chapter has a single page. */
void rd_view_jump(rd_view_t *v, rd_loc_t loc);
/* Draw the current screen, refresh per rd_refresh_pick, then save the position.
 * A turn (RD_SHOW_TURN / RD_SHOW_CHAPTER_START) first waits for the last
 * update the view submitted (page_marker: a page, or the menu-close /
 * position rows) if it was submitted less than RD_TURN_WAIT_MS ago and is
 * still running (kindle_fb_wait_recent; "wait: previous update"); the page
 * is rendered before that wait. Nothing else ever waits. */
void rd_view_show(rd_view_t *v, rd_show_t why);
/* Prerender the page a forward turn would show into v->next, and load the
 * current page's internal links. */
void rd_view_idle(rd_view_t *v);
/* 1 if rd_view_idle has work to do. */
int rd_view_idle_pending(const rd_view_t *v);
/* ---- page-count helper (paginate.h) ----
 * Wanted for a reflowable book with a key, no cached counts for the current
 * (layout, size, face, RD_PAGINATE_W x RD_PAGINATE_H) and a view of exactly
 * that size; at most one attempt per opened view (a restyle reopens the
 * view: a new attempt for the new key). */
/* Start the helper if wanted, once the page is shown and the next page is
 * prerendered (!rd_view_idle_pending). Then, with no page-count helper
 * wanted or running, once per view: the sleep-cover helper
 * (`--sleep-cover BOOK <kindling>/covers`, rd_helper_start: "sleep-cover:
 * started") if the book has a key, <kindling> (= $KINDLING_STORAGE/kindling)
 * exists and covers/<key>-sleep.pgm does not (covers/ is created). */
void rd_view_pages_start(rd_view_t *v);
/* Reap a finished helper: on success reload the cache (have_pages: exact
 * label and progress mark from the next draw; "pages: total N"; with draw
 * set, an open menu redraws its position text: "position: <text>", DU on
 * that rect only), else "pages: failed" (the percentage label stays).
 * draw = 0 (suspended: the sleep screen is up) touches neither fb nor
 * panel; the wake redraw shows the new numbers. No-op without a helper. */
void rd_view_pages_poll(rd_view_t *v, int draw);
/* Also reaps a finished sleep-cover helper: "sleep-cover: done" (exit 0) or
 * "sleep-cover: failed". */
/* Kill and reap running helpers, both kinds (no-op without one;
 * "sleep-cover: cancelled"). */
void rd_view_pages_cancel(rd_view_t *v);

/* Cancel the helper (rd_view_pages_cancel), save the position, free
 * everything (also the fonts) and zero *v: it can be reopened (set v->fonts
 * again, then rd_view_open) with no stale state. */
void rd_view_close(rd_view_t *v);
double rd_view_progress(const rd_view_t *v); /* [0,1] */
/* Menu position text: rd_progress_label (chapter number from the outline,
 * rd_view_toc_current; exact page numbers once have_pages, else a
 * percentage), or for fixed layout rd_progress_fixed_label with the exact
 * page number. */
void rd_view_position(rd_view_t *v, char *buf, size_t n);
/* Current contents entry: resolves the fragments of the entries listed in
 * the current chapter only (already laid out: cheap; once per entry), then
 * rd_toc_current_at. -1 if none. */
int rd_view_toc_current(rd_view_t *v);

/* ---- menu and contents (menu.h, toc.h) ----
 * Menu open: bar and sheet drawn over the page, DU partial on each (never
 * waits for the update). Close: v->cur (plus the progress mark) blitted back
 * into both rects, GL16 partial on each. */
void rd_view_menu_open(rd_view_t *v);
void rd_view_menu_close(rd_view_t *v);
/* A tap in RD_MODE_MENU. Library -> RD_VIEW_EXIT (the caller closes the
 * view). A−/A+ (no-op at the ends of the ladder) and Literata/Inter (no-op
 * for the current face): save the position, rd_view_close + reopen with the
 * new settings on the same fb/path/fonts (the .pos restore keeps the chapter
 * and chfrac), save the settings only once that worked, then page + menu in
 * one GC16. If the reopen fails: reopen with the old settings (nothing
 * saved; page + old menu, GC16); if that fails too: an error screen (GC16),
 * v closed, v->error set, RD_VIEW_EXIT. Contents -> the contents screen.
 * Light −/+/bar: rd_light_set the new level (menu.h rd_menu_light_level;
 * the menu reads the level with rd_light_get when it opens), then only the
 * light row is redrawn, DU ("light: N" in the log; a failed write is logged
 * and the row stays). */
rd_view_result_t rd_view_menu_tap(rd_view_t *v, int x, int y);
/* Contents screen at the page holding the current entry; GC16. */
void rd_view_toc_open(rd_view_t *v);
/* Contents page by delta (no-op past the ends); GC16. */
void rd_view_toc_page(rd_view_t *v, int delta);
/* A tap in RD_MODE_TOC: Back -> the page (GC16); arrows -> page; an entry
 * -> rd_doc_toc_resolve (e->loc if that fails; {chapter, 0} if not a valid
 * page), jump there (GC16), mode PAGE. */
rd_view_result_t rd_view_toc_tap(rd_view_t *v, int x, int y);
/* What a gesture does on the page (RD_MODE_PAGE): a tap on an internal
 * link of the current page (rd_link_hit, RD_LINK_SLOP) that resolves
 * (rd_doc_link_resolve) is RD_ACT_LINK, before the tap zones and the
 * centre menu cell; else rd_page_action, so a tap on a link that does not
 * resolve (a missing #fragment, a file outside the spine) turns the page
 * or opens the menu as usual ("link: URI unresolved" in the log). The
 * page's links are loaded once per page (rd_view_idle preloads them); each
 * link is resolved the first time a tap hits it and the result is kept. */
rd_action_t rd_view_page_action(rd_view_t *v, const kindle_event_t *ev);
/* Follow the internal link under the tap (x, y): its target (resolved as
 * in rd_view_page_action; {chapter, 0} if the page is not valid), jump
 * there like a Contents entry (GC16, position saved); "link: URI -> C/P".
 * 0 jumped, -1 no resolving link there (nothing happens) or nothing to
 * show. */
int rd_view_follow_link(rd_view_t *v, int x, int y);
/* One gesture in the current mode. PAGE: rd_view_page_action (links,
 * turns, centre -> menu). MENU: taps. TOC: taps, swipe LEFT/RIGHT -> next/previous page. */
rd_view_result_t rd_view_event(rd_view_t *v, const kindle_event_t *ev);

/* KINDLING_DEBUG=1: printf to stdout + newline, flushed. */
void rd_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
const char *rd_refresh_mode_name(kindle_refresh_mode_t m);

#endif
