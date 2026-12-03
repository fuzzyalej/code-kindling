/* Menu overlay of kindling-reader (see menu.h). */
#include "menu.h"

#include <stdio.h>
#include <string.h>

#define BAR_KEY_X 16    /* Library / Contents keys: inset from the screen edge */
#define BAR_KEY_PAD 24  /* label padding inside them */
#define KEY_H 52        /* drawn height of a key (its touch rect may be taller) */
#define MINUS "\xe2\x88\x92" /* U+2212 */
#define LIGHT_BTN_W 72
#define SEG_GAP 3    /* between light segments */
#define SEG_INSET 10 /* light segments are drawn this much shorter top and bottom */
#define SEG_RADIUS 4

static const kindle_rect_t ZERO = {0, 0, 0, 0};

void rd_menu_layout(int w, int h, int reflowable, int has_contents, rd_menu_layout_t *m)
{
    memset(m, 0, sizeof *m);
    m->has_contents = has_contents != 0;
    m->bar = (kindle_rect_t){0, 0, w, RD_MENU_BAR_H};
    m->library = (kindle_rect_t){0, 0, 200, RD_MENU_BAR_H};
    m->contents = has_contents ? (kindle_rect_t){w - 200, 0, 200, RD_MENU_BAR_H} : ZERO;
    m->title = (kindle_rect_t){200, 0, w - 400, RD_MENU_BAR_H};
    int ly = reflowable ? h - 280 : h - 160;
    m->light = (kindle_rect_t){56, ly, w - 112, 64};
    m->light_label = (kindle_rect_t){56, ly, 150, 64};
    m->light_minus = (kindle_rect_t){222, ly, LIGHT_BTN_W, 64};
    m->light_plus = (kindle_rect_t){w - 56 - LIGHT_BTN_W, ly, LIGHT_BTN_W, 64};
    int bx = m->light_minus.x + m->light_minus.w + 16;
    m->light_bar = (kindle_rect_t){bx, ly, m->light_plus.x - 16 - bx, 64};
    if (reflowable) {
        m->text_controls = 1;
        m->sheet = (kindle_rect_t){0, h - 296, w, 296};
        m->smaller = (kindle_rect_t){56, h - 200, 150, 64};
        m->larger = (kindle_rect_t){222, h - 200, 150, 64};
        m->literata = (kindle_rect_t){w - 356, h - 200, 150, 64};
        m->inter = (kindle_rect_t){w - 206, h - 200, 150, 64};
        m->position = (kindle_rect_t){56, h - 112, w - 112, 64};
    } else {
        m->sheet = (kindle_rect_t){0, h - 176, w, 176};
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
    if (kindle_rect_contains(m->light_minus, x, y))
        return RD_MENU_LIGHT_MINUS;
    if (kindle_rect_contains(m->light_plus, x, y))
        return RD_MENU_LIGHT_PLUS;
    if (kindle_rect_contains(m->light_bar, x, y))
        return RD_MENU_LIGHT_BAR;
    if (kindle_rect_contains(m->bar, x, y) || kindle_rect_contains(m->sheet, x, y))
        return RD_MENU_STAY;
    return RD_MENU_CLOSE;
}

static int seg_w(const rd_menu_layout_t *m)
{
    int sw = (m->light_bar.w - SEG_GAP * (RD_LIGHT_SEGS - 1)) / RD_LIGHT_SEGS;
    return sw > 1 ? sw : 1;
}

kindle_rect_t rd_menu_light_segment(const rd_menu_layout_t *m, int i)
{
    kindle_rect_t b = m->light_bar;
    int sw = seg_w(m), x = b.x + i * (sw + SEG_GAP);
    if (i == RD_LIGHT_SEGS - 1)
        sw = b.x + b.w - x; /* the last one takes the rounding */
    return (kindle_rect_t){x, b.y + SEG_INSET, sw, b.h - 2 * SEG_INSET};
}

int rd_menu_light_level(const rd_menu_layout_t *m, rd_menu_hit_t hit, int x, int cur)
{
    switch (hit) {
    case RD_MENU_LIGHT_MINUS:
        return kl_fl_step(cur, -1);
    case RD_MENU_LIGHT_PLUS:
        return kl_fl_step(cur, +1);
    case RD_MENU_LIGHT_BAR: {
        /* gaps belong to the segment on their left (its right half) */
        int i = (x - m->light_bar.x) / (seg_w(m) + SEG_GAP);
        if (i < 0)
            i = 0;
        if (i > RD_LIGHT_SEGS - 1)
            i = RD_LIGHT_SEGS - 1;
        kindle_rect_t s = rd_menu_light_segment(m, i);
        return kl_fl_seg_level(cur, i, x >= s.x + s.w / 2);
    }
    default:
        return -1;
    }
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

/* The drawn key of touch rect r: KEY_H tall, vertically centred. */
static kindle_rect_t key_box(kindle_rect_t r)
{
    if (r.h > KEY_H) {
        r.y += (r.h - KEY_H) / 2;
        r.h = KEY_H;
    }
    return r;
}

/* A button in the keyboard's look (kindle_fb_key): a white key (on), plain
 * text (off: end of the ladder). Black and white only (the menu is DU). */
static void button(kindle_fb_t *fb, kindle_font_t *font, kindle_rect_t r, const char *s,
                   int enabled)
{
    kindle_fb_rect(fb, r, KINDLE_WHITE);
    kindle_rect_t b = key_box(r);
    if (enabled)
        kindle_fb_key(fb, b, KINDLE_WHITE);
    text_in(fb, font, b, s, KINDLE_BLACK, 0, 8);
}

/* Two adjacent touch rects a | b as one segmented key: a rounded outline
 * around both, a hairline between, the selected half black with a white
 * label (sel: 0 = a, 1 = b). */
static void segmented(kindle_fb_t *fb, kindle_font_t *font, kindle_rect_t a, const char *la,
                      kindle_rect_t b, const char *lb, int sel)
{
    kindle_rect_t ka = key_box(a), kb = key_box(b);
    kindle_rect_t all = {ka.x, ka.y, kb.x + kb.w - ka.x, ka.h};
    kindle_fb_rect(fb, a, KINDLE_WHITE);
    kindle_fb_rect(fb, b, KINDLE_WHITE);
    /* the selected half: a rounded fill with its inner side squared off */
    kindle_rect_t s = sel ? kb : ka;
    kindle_fb_round_rect(fb, s, KINDLE_UI_RADIUS, KINDLE_BLACK);
    kindle_fb_rect(fb, (kindle_rect_t){sel ? s.x : s.x + s.w - KINDLE_UI_RADIUS, s.y,
                                       KINDLE_UI_RADIUS, s.h},
                   KINDLE_BLACK);
    kindle_fb_round_rect_outline(fb, all, KINDLE_UI_RADIUS, KINDLE_UI_LINE, KINDLE_BLACK);
    kindle_fb_vline(fb, kb.x, kb.y, kb.h, KINDLE_BLACK);
    text_in(fb, font, ka, la, sel ? KINDLE_BLACK : KINDLE_WHITE, 0, 8);
    text_in(fb, font, kb, lb, sel ? KINDLE_WHITE : KINDLE_BLACK, 0, 8);
}

void rd_menu_draw_light(kindle_fb_t *fb, const rd_ui_fonts_t *f, const rd_menu_layout_t *m,
                        int light)
{
    kindle_font_t *ui = f ? f->ui : NULL, *small = f ? f->ui_small : NULL;
    if (!small)
        small = ui;
    kindle_fb_rect(fb, m->light, KINDLE_WHITE);
    char label[32];
    if (light >= 0)
        snprintf(label, sizeof label, "Light %d%%", light);
    else
        snprintf(label, sizeof label, "Light");
    text_in(fb, small, m->light_label, label, KINDLE_BLACK, -1, 0);
    button(fb, ui, m->light_minus, MINUS, 1);
    button(fb, ui, m->light_plus, "+", 1);
    for (int i = 0; i < RD_LIGHT_SEGS; i++) {
        kindle_rect_t seg = rd_menu_light_segment(m, i);
        int fill = kl_fl_seg_fill(light, i);
        if (fill == 2) {
            kindle_fb_round_rect(fb, seg, SEG_RADIUS, KINDLE_BLACK);
            continue;
        }
        kindle_fb_round_rect_outline(fb, seg, SEG_RADIUS, KINDLE_UI_LINE, KINDLE_BLACK);
        if (fill == 1) { /* the odd 5 %: left half black, inner edge square */
            kindle_rect_t h = {seg.x, seg.y, seg.w / 2, seg.h};
            kindle_fb_round_rect(fb, h, SEG_RADIUS, KINDLE_BLACK);
            kindle_fb_rect(fb, (kindle_rect_t){h.x + h.w - SEG_RADIUS, h.y, SEG_RADIUS, h.h},
                           KINDLE_BLACK);
        }
    }
}

/* A light rule that survives DU (black and white only): every other pixel. */
static void dotted_rule(kindle_fb_t *fb, int x, int y, int w)
{
    for (int i = 0; i < w; i += 2)
        kindle_fb_pixel(fb, x + i, y, KINDLE_BLACK);
}

/* Library / Contents: a key as wide as its label, BAR_KEY_X from the screen
 * edge on its side (right: 1), in touch rect r. */
static void bar_key(kindle_fb_t *fb, kindle_font_t *font, kindle_rect_t r, const char *s,
                    int right)
{
    int w = (font ? kindle_font_measure(font, s).width_px : 80) + 2 * BAR_KEY_PAD;
    if (w > r.w - BAR_KEY_X)
        w = r.w - BAR_KEY_X;
    kindle_rect_t k = key_box(r);
    k.x = right ? r.x + r.w - BAR_KEY_X - w : r.x + BAR_KEY_X;
    k.w = w;
    kindle_fb_key(fb, k, KINDLE_WHITE);
    text_in(fb, font, k, s, KINDLE_BLACK, 0, 8);
}

void rd_menu_draw(kindle_fb_t *fb, const rd_ui_fonts_t *f, const rd_menu_layout_t *m,
                  const char *title, const char *position, int size_idx, rd_face_t face,
                  int light)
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
    bar_key(fb, ui, kindle_rect_intersect(m->library, bar_in), "Library", 0);
    if (m->has_contents)
        bar_key(fb, ui, kindle_rect_intersect(m->contents, bar_in), "Contents", 1);
    text_in(fb, small, kindle_rect_intersect(m->title, bar_in), title, KINDLE_BLACK, 0, 8);

    /* bottom sheet */
    kindle_fb_rect(fb, m->sheet, KINDLE_WHITE);
    kindle_fb_rect(fb, (kindle_rect_t){m->sheet.x, m->sheet.y, m->sheet.w, RD_MENU_RULE},
                   KINDLE_BLACK);
    rd_menu_draw_light(fb, f, m, light);
    /* thin rule under the light row (above the text controls or the position) */
    int next_y = m->text_controls ? m->smaller.y : m->position.y;
    dotted_rule(fb, m->light.x, (m->light.y + m->light.h + next_y) / 2, m->light.w);
    if (m->text_controls) {
        button(fb, small, m->smaller, "A" MINUS, size_idx > 0);
        button(fb, ui, m->larger, "A+", size_idx < RD_SIZE_COUNT - 1);
        segmented(fb, ui, m->literata, rd_face_name(RD_FACE_LITERATA), m->inter,
                  rd_face_name(RD_FACE_INTER), face == RD_FACE_INTER);
        /* thin rule between the controls and the position */
        int ry = (m->smaller.y + m->smaller.h + m->position.y) / 2;
        dotted_rule(fb, m->position.x, ry, m->position.w);
    }
    text_in(fb, small, m->position, position, KINDLE_BLACK, 0, 0);
}
