/*
 * sleepscreen.h — the sleep screen chosen in Settings > Display, drawn by the
 * launcher (ui_draw_sleep) and the reader (show_sleep). Compiled into both.
 */
#ifndef KL_SLEEPSCREEN_H
#define KL_SLEEPSCREEN_H

#include "kindle-eink.h"
#include "sleepprefs.h"

/* Read <kindling_dir>/settings.conf and last-book, kl_sleep_plan, draw:
 * GRAFFITI the next slogan, COVER the -sleep.pgm (graffiti if it can't be
 * drawn), BLANK white; then the owner band in band_font if an owner field is
 * set. open_key: the reader's open book (NULL in the launcher). Draws only:
 * the caller refreshes the whole screen. Reads files, never renders a book. */
void kl_sleep_draw(kindle_fb_t *fb, kindle_font_t *band_font, const char *kindling_dir,
                   const char *open_key);

/* Draw a given plan (kl_sleep_draw's second half; also the Display group's
 * render shots). */
void kl_sleep_draw_plan(kindle_fb_t *fb, kindle_font_t *band_font, const kl_sleep_plan_t *plan);

#endif
