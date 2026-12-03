/* Menu overlay of kindling-reader (direction A, "Pure page"): a top bar
 * (Library · title · Contents) and a bottom sheet (frontlight [−] bar [+],
 * text size A−/A+, typeface Literata/Inter, position text) drawn over the
 * page, which stays
 * visible between them. In the on-screen keyboard's look (kindle_fb_key:
 * white keys, 1 px outline, rounded corners) but black and white only, as
 * the menu is pushed with DU: white fills, black text and 1 px rules, the
 * typeface a segmented key with the active half black.
 *
 * Layout (w x h screen; every target >= 60 px tall):
 *   bar {0,0,w,72}, 1 px rule at its bottom; library {0,0,200,72};
 *   contents {w-200,0,200,72} (zero when !has_contents); title between.
 *   Reflowable sheet {0,h-296,w,296}, 1 px rule at its top: light row
 *   {56,h-280,w-112,64} (label {56,..,150,64} "Light 40%", light_minus
 *   {222,..,72,64}, light_bar between, light_plus {w-128,..,72,64}),
 *   smaller {56,h-200,150,64}, larger {222,h-200,150,64}, literata
 *   {w-356,h-200,150,64}, inter {w-206,h-200,150,64}, position
 *   {56,h-112,w-112,64}. Fixed layout: sheet {0,h-176,w,176}, light row
 *   {56,h-160,w-112,64}, position {56,h-80,w-112,64}, text_controls = 0
 *   and the text rects zero. A thin rule under the light row and above
 *   the position.
 *
 * Light: 10 segments of 10 % in light_bar, the odd 5 % drawn as a left
 * half; − / + step by RD_LIGHT_STEP (5 %, off-grid levels snap: 37 -> 35 /
 * 40); the left half of segment i sets i*10 + 5 %, the right half
 * (i+1)*10 %, one step less if that is already the level. Same rules as
 * the launcher's Settings frontlight row (kl_fl_* in the launcher's util.h).
 *
 * The view side (open/close/taps, refreshes, settings) is in view.h. */
#ifndef KINDLING_READER_MENU_H
#define KINDLING_READER_MENU_H

#include "fonts.h"
#include "kindle-eink.h"
#include "style.h"
#include "util.h" /* kl_fl_*: the launcher's, shared */

typedef enum {
    RD_MENU_CLOSE = 0, /* outside bar and sheet */
    RD_MENU_STAY,      /* inside bar or sheet, not on a control */
    RD_MENU_LIBRARY,
    RD_MENU_CONTENTS,
    RD_MENU_SMALLER,
    RD_MENU_LARGER,
    RD_MENU_LITERATA,
    RD_MENU_INTER,
    RD_MENU_LIGHT_MINUS,
    RD_MENU_LIGHT_PLUS,
    RD_MENU_LIGHT_BAR
} rd_menu_hit_t;

typedef struct {
    kindle_rect_t bar, library, title, contents, sheet, smaller, larger, literata, inter, position;
    kindle_rect_t light, light_label, light_minus, light_bar, light_plus;
    int text_controls, has_contents;
} rd_menu_layout_t;

#define RD_MENU_BAR_H 72
#define RD_MENU_RULE 1
#define RD_LIGHT_STEP KL_FL_STEP
#define RD_LIGHT_SEGS KL_FL_SEGS

void rd_menu_layout(int w, int h, int reflowable, int has_contents, rd_menu_layout_t *m);
rd_menu_hit_t rd_menu_hit(const rd_menu_layout_t *m, int x, int y);
/* New light level (0..100, a multiple of RD_LIGHT_STEP) for hit (one of
 * RD_MENU_LIGHT_*) at x given the current level cur (-1 unknown = 0), or -1
 * for any other hit. */
int rd_menu_light_level(const rd_menu_layout_t *m, rd_menu_hit_t hit, int x, int cur);
/* Segment i (0..RD_LIGHT_SEGS-1) of the light bar, as drawn. */
kindle_rect_t rd_menu_light_segment(const rd_menu_layout_t *m, int i);
/* Draw bar and sheet into fb (nothing else is touched; no refresh).
 * size_idx at either end of the ladder draws that button without its
 * outline (inactive). light: 0..100, or -1 unknown (label "Light", empty
 * bar). A NULL font draws the frames only. */
void rd_menu_draw(kindle_fb_t *fb, const rd_ui_fonts_t *f, const rd_menu_layout_t *m,
                  const char *title, const char *position, int size_idx, rd_face_t face,
                  int light);
/* Redraw only the light row m->light (white fill, label, buttons, bar). */
void rd_menu_draw_light(kindle_fb_t *fb, const rd_ui_fonts_t *f, const rd_menu_layout_t *m,
                        int light);

#endif
