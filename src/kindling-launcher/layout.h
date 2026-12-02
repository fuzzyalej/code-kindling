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
 *   | [ Home ] [ Get Books ] [ Organize ] [ Settings ] |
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

typedef enum { SCREEN_HOME = 0, SCREEN_GETBOOKS, SCREEN_ORGANIZE, SCREEN_SETTINGS, SCREEN_COUNT } screen_t;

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

/* ---- Settings ---- */
/* Swipe paging: +1 for KINDLE_SWIPE_LEFT (next page), -1 for SWIPE_RIGHT,
 * 0 for anything else (UP/DOWN swipes, taps). */
int kl_swipe_dir(const kindle_event_t *ev);
#define SET_ROW_H 80
/* Settings main screen: six group rows under the header (i 0..5:
 * {0, 104 + 80*i, w, 80}), a rule at y = h - 144 and two buttons at the
 * bottom (0 Reboot, 1 Boot to stock: kl_hsplit({16, h - 136, w-32, 64}, 2,
 * 16, i), i.e. y 888 on the 1024 px screen). */
kindle_rect_t kl_set_main_row(int w, int h, int i);
kindle_rect_t kl_set_main_button(int w, int h, int i);
int kl_set_main_hit(int w, int h, int x, int y); /* 0..5 group, 6 Reboot, 7 Stock, -1 */
/* Stepper buttons at a row's right end: [−] [+], 72 px wide, 8 px inset. */
kindle_rect_t kl_step_plus(kindle_rect_t row);  /* {row.x+row.w-16-72, row.y+8, 72, row.h-16} */
kindle_rect_t kl_step_minus(kindle_rect_t row); /* kl_step_plus shifted left by 72+12 */

/* Modal dialog: centred box; two buttons at its bottom (0 = left/cancel,
 * 1 = right/confirm). */
kindle_rect_t kl_dialog_rect(int w, int h);
kindle_rect_t kl_dialog_button(int w, int h, int i);
int kl_dialog_hit(int w, int h, int x, int y); /* 0, 1 or -1 */

/* ---- Home: shelf tabs, search box, cover grid, pager ---- */
#define KL_TABS_H 64
#define KL_SEARCH_H 64
#define KL_GRID_COLS 3
#define KL_GRID_ROWS 3
#define KL_THUMB_W 48
#define KL_THUMB_H 64
#define KL_THUMB_ROW_H 80
#define KL_TAB_MAX_W 240
#define KL_TAB_ARROW_W 64

typedef struct {
    kindle_rect_t tabs, search, grid, pager;
} kl_home_layout_t;
kl_home_layout_t kl_home_layout(int w, int h);
/* Cell i (row-major) of a cols x rows grid tiling `grid` exactly. */
kindle_rect_t kl_grid_cell(kindle_rect_t grid, int cols, int rows, int i);
int kl_grid_hit(kindle_rect_t grid, int cols, int rows, int x, int y); /* cell or -1 */
kindle_rect_t kl_tile_cover(kindle_rect_t cell); /* KL_COVER_W x KL_COVER_H, centred, 8 px from top */
kindle_rect_t kl_tile_title(kindle_rect_t cell); /* the line under the cover */
/* Greedy pages of tabs w[0..n): pages after the first reserve arrow_w on the
 * left, pages that don't end at n reserve arrow_w on the right; a tab wider
 * than the space gets a page alone. starts[p] = first tab of page p. Returns
 * the page count (>= 1, at most max_pages: later tabs are then unreachable). */
int kl_tabs_paginate(const int *w, int n, int avail, int arrow_w, int *starts, int max_pages);
kindle_rect_t kl_search_clear(kindle_rect_t search); /* clear button, 64 px at the right */

/* ---- Typing screen: search box, result strip, strip pager, keyboard ---- */
typedef struct {
    kindle_rect_t search, strip, strip_pager, kbd;
} kl_typing_layout_t;
kl_typing_layout_t kl_typing_layout(int w, int h);
int kl_strip_rows(const kl_typing_layout_t *t); /* strip.h / KL_THUMB_ROW_H */

/* ---- Choice dialog: title area and n stacked KL_ROW_H buttons ---- */
kindle_rect_t kl_choice_rect(int w, int h, int n);
kindle_rect_t kl_choice_button(int w, int h, int n, int i);
int kl_choice_hit(int w, int h, int n, int x, int y); /* i, -1 outside, -2 inside not on a button */

/* ---- Organize ---- */
kindle_rect_t kl_org_bar(kindle_rect_t content); /* action bar under the header */
kindle_rect_t kl_row_check(kindle_rect_t row);   /* checkbox square at the row's left */

/* ---- Get Books: search row, result rows, pager ---- */
#define KL_GB_ROW_H 104
#define KL_GB_BTN_W 200
typedef struct { kindle_rect_t search, list, pager; } kl_gb_layout_t;
kl_gb_layout_t kl_gb_layout(int w, int h); /* search {0,40,w,64}; pager {0,h-64-64,w,64}; list between */
kindle_rect_t kl_gb_row(const kl_gb_layout_t *g, int i);    /* {0, list.y + 104*i, w, 104} */
int kl_gb_rows(const kl_gb_layout_t *g);                     /* list.h / 104 (7 on 758x1024) */
kindle_rect_t kl_gb_button(kindle_rect_t row);               /* {w-16-200, row.y+26, 200, 52} */
kindle_rect_t kl_gb_search_button(kindle_rect_t search);     /* "Search" key, 160 px at the right */

#endif
