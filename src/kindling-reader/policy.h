/* Pure policies of kindling-reader: tap zones, e-ink refresh, progress. */
#ifndef KINDLING_READER_POLICY_H
#define KINDLING_READER_POLICY_H

#include <stddef.h>

#include "doc.h"
#include "kindle-eink.h"
#include "store.h"

typedef enum { RD_ACT_NONE = 0, RD_ACT_PREV, RD_ACT_NEXT, RD_ACT_MENU, RD_ACT_LINK } rd_action_t;
/* Tap zones: left third PREV, centre cell MENU, rest NEXT. Swipe LEFT NEXT,
 * RIGHT PREV; everything else NONE. (RD_ACT_LINK: a tap on an internal link,
 * decided by the view before the zones, see rd_link_hit.) */
rd_action_t rd_page_action(const kindle_event_t *ev, int w, int h);

/* Hit slop around a link's rectangle, px. */
#define RD_LINK_SLOP 8
/* The link a tap at (x, y) hits: one whose rectangle contains the point,
 * else the nearest one within slop px of it (ties: the first); -1 if none. */
int rd_link_hit(const rd_links_t *l, int x, int y, int slop);

typedef enum { RD_SHOW_TURN, RD_SHOW_CHAPTER_START, RD_SHOW_JUMP, RD_SHOW_REDRAW } rd_show_t;
typedef struct { int since_full, full_every; kindle_refresh_mode_t turn_mode; } rd_refresh_t;
#define RD_FULL_EVERY_DEFAULT 6
#define RD_TURN_MODE_DEFAULT KINDLE_REFRESH_GL16 /* GL16: chosen on the device, docs/DEVICE-FACTS.md reader spike */
/* full_every: the setting (rd_settings_t.full_every: -1 default
 * RD_FULL_EVERY_DEFAULT, 0 never (stored as INT_MAX), 1..100; else the
 * default), then $KINDLING_READER_FULL_EVERY (1..100) overrides it;
 * $KINDLING_READER_TURN_MODE (gl16|reagl). */
void rd_refresh_init(rd_refresh_t *r, int full_every);
kindle_refresh_mode_t rd_refresh_pick(rd_refresh_t *r, rd_show_t why, int reflowable);

/* Position in the book, [0,1]: 0 on the first page, 1 on the last (the
 * label reads 100% and the mark is full width there).
 * estimate: (chapter + page / chapter_pages) / nchapters, except the last
 * page of the last chapter, which is 1.
 * exact: (pages before + page) / (total - 1), i.e. page N of N is 1 (a
 * one-page book: 1). */
double rd_progress_estimate(int chapter, int nchapters, int page, int chapter_pages);
double rd_progress_exact(const rd_pages_t *pg, int chapter, int page);
int rd_progress_page_no(const rd_pages_t *pg, int chapter, int page);              /* 1-based */
/* "Chapter C · P%", plus " · page N of M" when total > 0 (the counts are
 * known); the chapter + percentage part is the same in both forms. */
void rd_progress_label(char *buf, size_t n, int chapter_no, double frac, int page_no, int total);
void rd_progress_fixed_label(char *buf, size_t n, int page_no, int total);
int rd_progress_mark_len(double frac, int width);
/* The progress mark: a faint line from the left edge, its length the
 * position in the book, RD_MARK_H px tall with its top RD_MARK_BOTTOM px
 * above the bottom edge. That is inside the bottom page margin
 * (RD_MARGIN_BOTTOM, style.h) and clear of the PW2 bezel, which hides the
 * panel's outer few pixels. Everything that draws the mark or must
 * refresh it uses rd_progress_mark_rect. */
#define RD_MARK_BOTTOM 24
#define RD_MARK_H 3
#define RD_MARK_GRAY KINDLE_GRAY(9)
/* {0, h - RD_MARK_BOTTOM, rd_progress_mark_len(frac, w), RD_MARK_H} */
kindle_rect_t rd_progress_mark_rect(double frac, int w, int h);

#endif
