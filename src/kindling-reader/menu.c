/* Menu overlay of kindling-reader (see menu.h). */
#include "menu.h"

#include <string.h>

#define PAD_X 40     /* text inset of Library / Contents in the bar */
#define BTN_RULE 2   /* button outline */
#define MINUS "\xe2\x88\x92" /* U+2212 */

static const kindle_rect_t ZERO = {0, 0, 0, 0};

void rd_menu_layout(int w, int h, int reflowable, int has_contents, rd_menu_layout_t *m)
{
    memset(m, 0, sizeof *m);
    m->has_contents = has_contents != 0;
    m->bar = (kindle_rect_t){0, 0, w, RD_MENU_BAR_H};
    m->library = (kindle_rect_t){0, 0, 200, RD_MENU_BAR_H};
    m->contents = has_contents ? (kindle_rect_t){w - 200, 0, 200, RD_MENU_BAR_H} : ZERO;
    m->title = (kindle_rect_t){200, 0, w - 400, RD_MENU_BAR_H};
    if (reflowable) {
        m->text_controls = 1;
        m->sheet = (kindle_rect_t){0, h - 216, w, 216};
        m->smaller = (kindle_rect_t){56, h - 200, 150, 64};
        m->larger = (kindle_rect_t){222, h - 200, 150, 64};
        m->literata = (kindle_rect_t){w - 356, h - 200, 150, 64};
        m->inter = (kindle_rect_t){w - 206, h - 200, 150, 64};
        m->position = (kindle_rect_t){56, h - 112, w - 112, 64};
    } else {
        m->sheet = (kindle_rect_t){0, h - 96, w, 96};
        m->position = (kindle_rect_t){56, h - 80, w - 112, 64};
    }
}

rd_menu_hit_t rd_menu_hit(const rd_menu_layout_t *m, int x, int y)
{
    if (kindle_rect_contains(m->library, x, y))
        return RD_MENU_LIBRARY;
    if (m->has_contents && kindle_rect_contains(m->contents, x, y))
        return RD_MENU_CONTENTS;
    if (m->text_controls) {
        if (kindle_rect_contains(m->smaller, x, y))
            return RD_MENU_SMALLER;
        if (kindle_rect_contains(m->larger, x, y))
            return RD_MENU_LARGER;
        if (kindle_rect_contains(m->literata, x, y))
            return RD_MENU_LITERATA;
        if (kindle_rect_contains(m->inter, x, y))
            return RD_MENU_INTER;
    }
    if (kindle_rect_contains(m->bar, x, y) || kindle_rect_contains(m->sheet, x, y))
        return RD_MENU_STAY;
    return RD_MENU_CLOSE;
}

/* Text in r: align -1 left (inset pad), 0 centred, +1 right (inset pad);
 * vertically centred; clipped with an ellipsis to r minus the insets. */
static void text_in(kindle_fb_t *fb, kindle_font_t *font, kindle_rect_t r, const char *s,
                    uint8_t gray, int align, int pad)
{
    if (!font || !s || !*s)
        return;
    kindle_text_metrics_t tm = kindle_font_measure(font, s);
    int avail = r.w - 2 * pad;
    if (avail <= 0)
        return;
    int x = align < 0 ? r.x + pad : align > 0 ? r.x + r.w - pad - tm.width_px
                                              : r.x + (r.w - tm.width_px) / 2;
    if (tm.width_px > avail)
        x = r.x + pad;
    int y = r.y + (r.h - tm.height_px) / 2;
    kindle_fb_text_clip(fb, x, y, s, font, gray, avail);
}

/* A button: outlined (on), plain text (off: end of the ladder) or inverted
 * (selected). */
static void button(kindle_fb_t *fb, kindle_font_t *font, kindle_rect_t r, const char *s,
                   int enabled, int selected)
{
    if (selected) {
        kindle_fb_rect(fb, r, KINDLE_BLACK);
        text_in(fb, font, r, s, KINDLE_WHITE, 0, 8);
        return;
    }
    if (enabled)
        kindle_fb_rect_outline(fb, r, BTN_RULE, KINDLE_BLACK);
    text_in(fb, font, r, s, KINDLE_BLACK, 0, 8);
}

void rd_menu_draw(kindle_fb_t *fb, const rd_ui_fonts_t *f, const rd_menu_layout_t *m,
                  const char *title, const char *position, int size_idx, rd_face_t face)
{
    kindle_font_t *ui = f ? f->ui : NULL, *small = f ? f->ui_small : NULL;
    if (!small)
        small = ui;

    /* top bar */
    kindle_fb_rect(fb, m->bar, KINDLE_WHITE);
    kindle_fb_rect(fb, (kindle_rect_t){m->bar.x, m->bar.y + m->bar.h - RD_MENU_RULE, m->bar.w,
                                       RD_MENU_RULE},
                   KINDLE_BLACK);
    kindle_rect_t bar_in = m->bar;
    bar_in.h -= RD_MENU_RULE;
    kindle_rect_t lib = kindle_rect_intersect(m->library, bar_in);
    text_in(fb, ui, lib, "Library", KINDLE_BLACK, -1, PAD_X);
    if (m->has_contents)
        text_in(fb, ui, kindle_rect_intersect(m->contents, bar_in), "Contents", KINDLE_BLACK, +1,
                PAD_X);
    text_in(fb, small, kindle_rect_intersect(m->title, bar_in), title, KINDLE_BLACK, 0, 8);

    /* bottom sheet */
    kindle_fb_rect(fb, m->sheet, KINDLE_WHITE);
    kindle_fb_rect(fb, (kindle_rect_t){m->sheet.x, m->sheet.y, m->sheet.w, RD_MENU_RULE},
                   KINDLE_BLACK);
    if (m->text_controls) {
        button(fb, small, m->smaller, "A" MINUS, size_idx > 0, 0);
        button(fb, ui, m->larger, "A+", size_idx < RD_SIZE_COUNT - 1, 0);
        button(fb, ui, m->literata, rd_face_name(RD_FACE_LITERATA), 1, face == RD_FACE_LITERATA);
        button(fb, ui, m->inter, rd_face_name(RD_FACE_INTER), 1, face == RD_FACE_INTER);
        /* thin rule between the controls and the position */
        int ry = (m->smaller.y + m->smaller.h + m->position.y) / 2;
        kindle_fb_hline(fb, m->position.x, ry, m->position.w, KINDLE_BLACK);
    }
    text_in(fb, small, m->position, position, KINDLE_BLACK, 0, 0);
}
