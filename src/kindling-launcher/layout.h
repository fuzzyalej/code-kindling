/*
 * layout.h — screen geometry and hit testing (pure, unit-tested).
 *
 *   +--------------------------------------+  y = 0
 *   | status bar (KL_STATUS_H)             |
 *   +--------------------------------------+  y = KL_STATUS_H
 *   | content                              |
 *   |   header (KL_HEADER_H, optional)     |
 *   |   rows   (KL_ROW_H each)             |
 *   |   pager  (KL_PAGER_H, optional)      |
 *   +--------------------------------------+  y = h - KL_NAV_H
 *   | [ Home ]  [ Files ]  [ Settings ]    |
 *   +--------------------------------------+  y = h
 *
 * All touch targets are >= 60 px tall.
 */
#ifndef KL_LAYOUT_H
#define KL_LAYOUT_H

#include "kindle-eink.h"

#define KL_STATUS_H 40
#define KL_NAV_H 64
#define KL_ROW_H 64
#define KL_HEADER_H 64
#define KL_PAGER_H 64
#define KL_MARGIN 16

typedef enum { SCREEN_HOME = 0, SCREEN_FILES, SCREEN_SETTINGS, SCREEN_COUNT } screen_t;

kindle_rect_t kl_status_rect(int w, int h);
kindle_rect_t kl_nav_rect(int w, int h);
/* Area between status bar and nav bar. */
kindle_rect_t kl_content_rect(int w, int h);
/* Nav button i (0..SCREEN_COUNT-1). */
kindle_rect_t kl_nav_button(int w, int h, int i);
/* Which nav button contains (x,y), or -1. */
int kl_nav_hit(int w, int h, int x, int y);

/* A vertical list inside `area`: optional header on top, optional pager at
 * the bottom, rows of row_h in between. */
typedef struct {
    kindle_rect_t area;
    int header_h, pager_h, row_h;
} kl_list_layout_t;

kl_list_layout_t kl_list_layout(kindle_rect_t area, int header_h, int pager_h, int row_h);
int kl_list_rows(const kl_list_layout_t *l);           /* rows per page (>= 1) */
kindle_rect_t kl_list_header(const kl_list_layout_t *l);
kindle_rect_t kl_list_row(const kl_list_layout_t *l, int i);
kindle_rect_t kl_list_pager(const kl_list_layout_t *l);
/* Row index under (x,y) or -1. */
int kl_list_row_hit(const kl_list_layout_t *l, int x, int y);

/* Pager: [ < ]  Page x / y  [ > ] */
typedef enum { KL_PAGER_NONE = 0, KL_PAGER_PREV, KL_PAGER_NEXT } kl_pager_hit_t;
kindle_rect_t kl_pager_prev(kindle_rect_t pager);
kindle_rect_t kl_pager_next(kindle_rect_t pager);
kl_pager_hit_t kl_pager_hit(kindle_rect_t pager, int x, int y);

/* Split rect r horizontally into n equal buttons with gap px between them;
 * returns button i. */
kindle_rect_t kl_hsplit(kindle_rect_t r, int n, int gap, int i);
/* r shrunk by d on every side. */
kindle_rect_t kl_inset(kindle_rect_t r, int d);

/* "Back" button inside a header row (left side). */
kindle_rect_t kl_back_button(kindle_rect_t header);

/* Frontlight row: [-] [10-segment bar] [+] to the right of the label. */
kindle_rect_t kl_fl_minus(kindle_rect_t row);
kindle_rect_t kl_fl_plus(kindle_rect_t row);
kindle_rect_t kl_fl_bar(kindle_rect_t row);
kindle_rect_t kl_fl_segment(kindle_rect_t row, int i); /* i = 0..9 */
/* New level (0..100, multiples of 10) for a tap at (x,y) given the current
 * level, or -1 if the tap missed the controls. -/+ step by 10; segment i
 * sets (i+1)*10, or i*10 if that is already the level (so the first
 * segment toggles 10 <-> 0). */
int kl_fl_hit(kindle_rect_t row, int x, int y, int cur);

/* Modal dialog: centred box; two buttons at its bottom (0 = left/cancel,
 * 1 = right/confirm). */
kindle_rect_t kl_dialog_rect(int w, int h);
kindle_rect_t kl_dialog_button(int w, int h, int i);
int kl_dialog_hit(int w, int h, int x, int y); /* 0, 1 or -1 */

#endif
