/* entry.c — full-screen text entry: header with Cancel, the field and a
 * one-line message at the top, the on-screen keyboard at the bottom. */
#define _GNU_SOURCE
#include "ui.h"
#include "util.h"

#include <string.h>

#define FIELD_H 80
#define MSG_H 40

static kindle_rect_t entry_header(const kl_ui_t *ui)
{
    return (kindle_rect_t){0, KL_STATUS_H, ui->w, KL_HEADER_H};
}

static kindle_rect_t entry_cancel(const kl_ui_t *ui)
{
    kindle_rect_t h = entry_header(ui);
    return (kindle_rect_t){h.x + h.w - KL_MARGIN - 140, h.y + 6, 140, h.h - 12};
}

static kindle_rect_t entry_field(const kl_ui_t *ui)
{
    kindle_rect_t h = entry_header(ui);
    return (kindle_rect_t){KL_MARGIN, h.y + h.h + 24, ui->w - 2 * KL_MARGIN, FIELD_H};
}

static kindle_rect_t entry_msg(const kl_ui_t *ui)
{
    kindle_rect_t f = entry_field(ui);
    return (kindle_rect_t){f.x, f.y + f.h + 8, f.w, MSG_H};
}

/* The field: boxed, the end of the text when it doesn't fit. */
static void draw_field(kl_ui_t *ui, const char *text)
{
    kindle_rect_t f = entry_field(ui);
    kindle_fb_rect(ui->fb, f, KINDLE_WHITE);
    kindle_fb_round_rect_outline(ui->fb, f, KINDLE_UI_RADIUS, KINDLE_UI_LINE, KINDLE_BLACK);
    int avail = f.w - 2 * KL_MARGIN;
    const char *p = text;
    while (*p && ui_text_width(ui->font_l, p) > avail) {
        const char *q = p;
        if (!kindle_utf8_next(&q))
            break;
        p = q;
    }
    ui_text_in(ui, ui->font_l, f, KL_MARGIN, KL_ALIGN_LEFT, p, KINDLE_BLACK);
}

static void draw_msg(kl_ui_t *ui, const char *msg)
{
    kindle_rect_t m = entry_msg(ui);
    kindle_fb_rect(ui->fb, m, KINDLE_WHITE);
    ui_text_in(ui, ui->font_m, m, 4, KL_ALIGN_LEFT, msg, KINDLE_BLACK);
}

void ui_text_entry_draw(kl_ui_t *ui, const char *title, kindle_kbd_t *k, const char *msg)
{
    kindle_fb_clear(ui->fb, KINDLE_WHITE);
    statusbar_draw(ui);
    ui_header(ui, entry_header(ui), title, NULL);
    ui_button_on(ui, entry_cancel(ui), "Cancel", KL_BTN_SECONDARY, KINDLE_WHITE);
    draw_field(ui, k->text);
    draw_msg(ui, msg);
    kindle_kbd_draw(ui->fb, k);
}

static void refresh_rect(kl_ui_t *ui, kindle_rect_t r, kindle_refresh_mode_t mode)
{
    if (!ui->render_only)
        kindle_fb_refresh(ui->fb, r, mode);
}

int ui_text_entry(kl_ui_t *ui, const char *title, const char *initial, ui_validate_fn validate,
                  void *ctx, char *out, size_t n)
{
    static kindle_kbd_t k; /* ~2.5 KB: keep it off the stack */
    size_t max = n > 0 ? n - 1 : 0;
    if (max > KINDLE_KBD_TEXT_MAX - 1)
        max = KINDLE_KBD_TEXT_MAX - 1;
    kindle_kbd_init(&k, kindle_kbd_area(ui->w, ui->h), ui->font_m, initial ? initial : "", max, "OK");
    const char *msg = NULL;
    ui_text_entry_draw(ui, title, &k, msg);
    ui_full_refresh(ui);
    if (!ui->wait)
        return 0;
    for (;;) {
        kindle_event_t ev;
        kl_in_t r = ui->wait(ui, &ev, 300000);
        if (r == KL_IN_TIMEOUT || r == KL_IN_WAKE)
            return 0;
        if (r == KL_IN_TICK) {
            statusbar_update(ui);
            continue;
        }
        if (ev.type != KINDLE_EVENT_TAP)
            continue;
        int x = ev.tap.x, y = ev.tap.y;
        kindle_rect_t cb = entry_cancel(ui);
        kindle_rect_t cancel_hit = {cb.x, entry_header(ui).y, cb.w, KL_HEADER_H}; /* >= 60 px tall */
        if (kindle_rect_contains(cancel_hit, x, y)) {
            ui_press(ui, entry_cancel(ui));
            return 0;
        }
        kindle_kbd_result_t res = kindle_kbd_tap(&k, ui->fb, x, y);
        if (res == KINDLE_KBD_TEXT) {
            draw_field(ui, k.text);
            refresh_rect(ui, entry_field(ui), KINDLE_REFRESH_DU);
            if (msg) { /* typing clears the last complaint */
                msg = NULL;
                draw_msg(ui, NULL);
                refresh_rect(ui, entry_msg(ui), KINDLE_REFRESH_GL16);
            }
        } else if (res == KINDLE_KBD_DONE) {
            char text[KINDLE_KBD_TEXT_MAX];
            kl_strlcpy(text, k.text, sizeof text);
            kl_rstrip(text);
            const char *lead = text;
            while (*lead == ' ' || *lead == '\t')
                lead++;
            memmove(text, lead, strlen(lead) + 1);
            msg = validate ? validate(text, ctx) : NULL;
            if (!msg && !*text)
                msg = "Type something first.";
            if (!msg) {
                kl_strlcpy(out, text, n);
                return 1;
            }
            draw_msg(ui, msg);
            refresh_rect(ui, entry_msg(ui), KINDLE_REFRESH_GL16);
        }
    }
}
