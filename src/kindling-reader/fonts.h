/* UI fonts of kindling-reader: Inter for the menu and messages. (The sleep
 * screen needs none: libkindle-eink draws it with a built-in bitmap font.) */
#ifndef KINDLING_READER_FONTS_H
#define KINDLING_READER_FONTS_H

#include "kindle-eink.h"

#define RD_UI_FONT_PX 26
#define RD_UI_SMALL_PX 22
#define RD_UI_FONT_FILE "Inter-Regular.ttf"

typedef struct {
    kindle_font_t *ui, *ui_small; /* Inter-Regular 26 / 22 px */
} rd_ui_fonts_t;

/* Inter-Regular from rd_font_dir(). 0, or -1 (everything freed) if the UI
 * font is missing. */
int rd_ui_fonts_load(rd_ui_fonts_t *f);
void rd_ui_fonts_free(rd_ui_fonts_t *f); /* NULLs every field */

#endif
