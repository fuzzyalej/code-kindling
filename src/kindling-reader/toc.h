/* Contents screen of kindling-reader: the flattened outline (doc.h), ten
 * rows per page.
 *
 * Layout (w x h): header {0,0,w,72}: "Back" {0,0,200,72}, "Contents"
 * centred, 2 px rule at its bottom. Rows {0, 72 + i*80, w, 80}, i < 10,
 * title at x = 56 + 32*depth, the current entry inverted. Pager
 * {0,h-128,w,96}: "‹" {0,h-128,200,96}, "N of M" centred, "›"
 * {w-200,h-128,200,96}. Pure except rd_toc_draw. */
#ifndef KINDLING_READER_TOC_H
#define KINDLING_READER_TOC_H

#include "doc.h"
#include "fonts.h"
#include "kindle-eink.h"

#define RD_TOC_PER_PAGE 10
#define RD_TOC_HEADER_H 72
#define RD_TOC_ROW_H 80

typedef enum { RD_TOC_NONE = 0, RD_TOC_BACK, RD_TOC_PREV_PAGE, RD_TOC_NEXT_PAGE, RD_TOC_ENTRY } rd_toc_kind_t;
typedef struct { rd_toc_kind_t kind; int entry; } rd_toc_hit_t; /* entry: RD_TOC_ENTRY only, else -1 */

int rd_toc_page_count(int n);                         /* >= 1 */
/* Index of the entry with the greatest loc at or before loc; ties go to the
 * FIRST such index (listed locs are file starts, so a chapter and its
 * sections, or every entry of a one-file book, can share a loc). -1 if none
 * or no toc. locs: per-entry locations to compare (e.g. with the current
 * chapter's fragments resolved), NULL = the listed e->loc. */
int rd_toc_current_at(const rd_toc_t *t, const rd_loc_t *locs, rd_loc_t loc);
int rd_toc_current(const rd_toc_t *t, rd_loc_t loc); /* locs = NULL */
/* 1-based number of depth-0 entries among entries 0..current (current =
 * rd_toc_current_at); at least 1. No toc (NULL or n == 0): loc.chapter + 1. */
int rd_toc_chapter_no_at(const rd_toc_t *t, const rd_loc_t *locs, rd_loc_t loc);
int rd_toc_chapter_no(const rd_toc_t *t, rd_loc_t loc); /* locs = NULL */
/* What (x,y) hits on contents page `page` of a list of n entries. The
 * pager arrows hit even at the ends (the caller ignores them there). */
rd_toc_hit_t rd_toc_hit(int w, int h, int page, int n, int x, int y);
/* Whole screen (white), no refresh. current: entry index or -1. The pager
 * arrow is hidden on the first (‹) / last (›) page. */
void rd_toc_draw(kindle_fb_t *fb, const rd_ui_fonts_t *f, const rd_toc_t *t, int page, int current);

#endif
