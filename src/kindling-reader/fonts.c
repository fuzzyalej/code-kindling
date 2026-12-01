/* UI fonts of kindling-reader (see fonts.h). */
#include "fonts.h"

#include <stdio.h>
#include <string.h>

#include "style.h"
#include "util.h"

int rd_ui_fonts_load(rd_ui_fonts_t *f)
{
    memset(f, 0, sizeof *f);
    char path[1024];
    if (kl_snprintf(path, sizeof path, "%s/%s", rd_font_dir(), RD_UI_FONT_FILE) == 0) {
        f->ui = kindle_font_load(path, RD_UI_FONT_PX);
        f->ui_small = kindle_font_load(path, RD_UI_SMALL_PX);
    }
    if (!f->ui || !f->ui_small) {
        fprintf(stderr, "kindling-reader: cannot load UI font %s\n", path);
        rd_ui_fonts_free(f);
        return -1;
    }
    return 0;
}

void rd_ui_fonts_free(rd_ui_fonts_t *f)
{
    if (!f)
        return;
    kindle_font_free(f->ui);
    kindle_font_free(f->ui_small);
    memset(f, 0, sizeof *f);
}
