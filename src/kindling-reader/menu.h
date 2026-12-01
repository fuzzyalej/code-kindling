/* Menu overlay of kindling-reader (direction A, "Pure page"): a top bar
 * (Library · title · Contents) and a bottom sheet (text size A−/A+,
 * typeface Literata/Inter, position text) drawn over the page, which stays
 * visible between them. Black and white only: white fills, black text and
 * 2 px rules, the active typeface inverted.
 *
 * Layout (w x h screen; every target >= 60 px tall):
 *   bar {0,0,w,72}, 2 px rule at its bottom; library {0,0,200,72};
 *   contents {w-200,0,200,72} (zero when !has_contents); title between.
 *   Reflowable sheet {0,h-216,w,216}, 2 px rule at its top: smaller
 *   {56,h-200,150,64}, larger {222,h-200,150,64}, literata
 *   {w-356,h-200,150,64}, inter {w-206,h-200,150,64}, position
 *   {56,h-112,w-112,64}. Fixed layout: sheet {0,h-96,w,96}, position
 *   {56,h-80,w-112,64}, text_controls = 0 and the text rects zero.
 *
 * The view side (open/close/taps, refreshes, settings) is in view.h. */
#ifndef KINDLING_READER_MENU_H
#define KINDLING_READER_MENU_H

#include "fonts.h"
#include "kindle-eink.h"
#include "style.h"

typedef enum {
    RD_MENU_CLOSE = 0, /* outside bar and sheet */
    RD_MENU_STAY,      /* inside bar or sheet, not on a control */
    RD_MENU_LIBRARY,
    RD_MENU_CONTENTS,
    RD_MENU_SMALLER,
    RD_MENU_LARGER,
    RD_MENU_LITERATA,
    RD_MENU_INTER
} rd_menu_hit_t;

typedef struct {
    kindle_rect_t bar, library, title, contents, sheet, smaller, larger, literata, inter, position;
    int text_controls, has_contents;
} rd_menu_layout_t;

#define RD_MENU_BAR_H 72
#define RD_MENU_RULE 2

void rd_menu_layout(int w, int h, int reflowable, int has_contents, rd_menu_layout_t *m);
rd_menu_hit_t rd_menu_hit(const rd_menu_layout_t *m, int x, int y);
/* Draw bar and sheet into fb (nothing else is touched; no refresh).
 * size_idx at either end of the ladder draws that button without its
 * outline (inactive). A NULL font draws the frames only. */
void rd_menu_draw(kindle_fb_t *fb, const rd_ui_fonts_t *f, const rd_menu_layout_t *m,
                  const char *title, const char *position, int size_idx, rd_face_t face);

#endif
