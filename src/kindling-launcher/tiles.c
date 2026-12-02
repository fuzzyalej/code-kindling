/* tiles.c — book covers: the typographic fallback and real cover images. */
#define _GNU_SOURCE
#include "ui.h"
#include "covercache.h"
#include "util.h"

#include <stdlib.h>
#include <string.h>

#define TYPO_PAD 10
#define COVER_RADIUS 4 /* a typographic cover: a card with softened corners */

/* Greedy word wrap of text into centred lines of font f inside w; at most
 * max_lines, the last one holding the rest (so ui_text_in cuts it with an
 * ellipsis). Returns the y below the last line. */
static int draw_centred_wrap(kl_ui_t *ui, kindle_font_t *f, kindle_rect_t r, int max_lines,
                             const char *text, uint8_t gray)
{
    int lh = ui_line_h(f), y = r.y, lines = 0;
    const char *p = text;
    while (*p == ' ')
        p++;
    while (*p && lines < max_lines) {
        const char *end = p, *best = NULL; /* best = end of the longest fitting word run */
        char buf[256];
        for (;;) {
            const char *q = end;
            while (*q && *q != ' ')
                q++;
            size_t n = (size_t)(q - p);
            if (n >= sizeof buf)
                break;
            memcpy(buf, p, n);
            buf[n] = '\0';
            if (best && ui_text_width(f, buf) > r.w)
                break;
            best = q;
            end = q;
            while (*end == ' ')
                end++;
            if (!*q || ui_text_width(f, buf) > r.w)
                break; /* end of text, or a single word wider than the line */
        }
        if (!best)
            best = p + strlen(p);
        size_t n = (size_t)(best - p);
        char line[256];
        if (lines == max_lines - 1)
            n = strlen(p); /* last line: the rest, clipped with an ellipsis */
        if (n >= sizeof line)
            n = sizeof line - 1;
        memcpy(line, p, n);
        line[n] = '\0';
        kl_rstrip(line);
        kindle_rect_t lr = {r.x, y, r.w, lh};
        ui_text_in(ui, f, lr, 0, KL_ALIGN_CENTER, line, gray);
        y += lh;
        lines++;
        p += n;
        while (*p == ' ')
            p++;
    }
    return y;
}

/* 1 if every space-separated word of text is at most w wide in font f. */
static int words_fit(kindle_font_t *f, const char *text, int w)
{
    char word[256];
    const char *p = text;
    while (*p) {
        while (*p == ' ')
            p++;
        size_t n = strcspn(p, " ");
        if (!n)
            break;
        if (n >= sizeof word)
            return 0;
        memcpy(word, p, n);
        word[n] = '\0';
        if (ui_text_width(f, word) > w)
            return 0;
        p += n;
    }
    return 1;
}

void ui_typo_cover(kl_ui_t *ui, kindle_rect_t r, const char *title, const char *author,
                   kl_format_t fmt)
{
    kindle_fb_rect(ui->fb, r, KINDLE_WHITE);
    kindle_fb_round_rect_outline(ui->fb, r, COVER_RADIUS, 2, KINDLE_BLACK);
    const char *label = kl_format_label(fmt);
    int thumb = r.h < KL_COVER_H;
    kindle_font_t *lf = thumb && ui->font_xs ? ui->font_xs : ui->font_s;
    int lh_s = ui_line_h(ui->font_s);
    int lh_l = ui_line_h(lf);

    kindle_rect_t fr = {r.x + 2, r.y + r.h - 6 - lh_l, r.w - 4, lh_l};
    /* never an ellipsised label: drop it if it cannot fit */
    if (ui_text_width(lf, label) <= fr.w)
        ui_text_in(ui, lf, fr, 0, KL_ALIGN_CENTER, label, KINDLE_GRAY(5));
    if (thumb)
        return;

    int bottom = fr.y - 6;
    if (author && *author) {
        kindle_rect_t ar = {r.x + 5, bottom - lh_s, r.w - 10, lh_s};
        ui_text_in(ui, ui->font_s, ar, 0, KL_ALIGN_CENTER, author, KINDLE_GRAY(5));
        bottom = ar.y - 8;
    }
    int top = r.y + 14;
    kindle_rect_t tr = {r.x + TYPO_PAD, top, r.w - 2 * TYPO_PAD, bottom - top};
    if (!title)
        title = "";
    /* a word too wide for the line at font_m: font_s (ellipsis only if still too wide) */
    kindle_font_t *tf = words_fit(ui->font_m, title, tr.w) ? ui->font_m : ui->font_s;
    int lines = (bottom - top) / ui_line_h(tf);
    if (lines < 1)
        lines = 1;
    draw_centred_wrap(ui, tf, tr, lines, title, KINDLE_BLACK);
}

void ui_cover(kl_ui_t *ui, kindle_rect_t r, const kl_book_t *b, const char *pgm_path)
{
    kl_gray_t g = {0, 0, NULL};
    if (!pgm_path || kl_pgm_load(pgm_path, &g) != 0) {
        char buf[512];
        ui_typo_cover(ui, r, kl_book_display(b, buf, sizeof buf), b->author, b->fmt);
        return;
    }
    int dw = g.w, dh = g.h;
    if (dw > r.w || dh > r.h) { /* scale down, keep the aspect ratio */
        if ((long)dw * r.h > (long)dh * r.w) {
            dh = (int)((long)dh * r.w / dw);
            dw = r.w;
        } else {
            dw = (int)((long)dw * r.h / dh);
            dh = r.h;
        }
        if (dw < 1)
            dw = 1;
        if (dh < 1)
            dh = 1;
    }
    uint8_t *px = g.px;
    uint8_t *scaled = NULL;
    if (dw != g.w || dh != g.h) {
        scaled = malloc((size_t)dw * dh);
        if (!scaled) {
            kl_gray_free(&g);
            char buf[512];
            ui_typo_cover(ui, r, kl_book_display(b, buf, sizeof buf), b->author, b->fmt);
            return;
        }
        kl_gray_scale(&g, scaled, dw, dh);
        px = scaled;
    }
    kindle_rect_t ir = {r.x + (r.w - dw) / 2, r.y + (r.h - dh) / 2, dw, dh};
    kindle_fb_rect(ui->fb, r, KINDLE_WHITE);
    kindle_fb_blit(ui->fb, ir, px);
    kindle_fb_rect_outline(ui->fb, ir, 1, KINDLE_GRAY(8));
    free(scaled);
    kl_gray_free(&g);
}
