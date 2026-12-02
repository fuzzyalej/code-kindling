/*
 * sleepprefs.h — pure logic of the sleep screen settings (no display): the
 * style, the owner line, which book cover to show, the last-book record, the
 * full-refresh cycle of Settings > Reading. Linked by the launcher and the
 * reader; host-tested in tests/launcher/test_sleepprefs.c.
 *
 * Files under <kindling> (= <storage>/kindling):
 *   settings.conf          KINDLING_SLEEP_SCREEN=graffiti|cover|blank,
 *                          KINDLING_OWNER_NAME / _PHONE / _EMAIL (quoted text)
 *   last-book              "<path>\n<key>\n", written by the launcher before
 *                          it starts the reader
 *   covers/<key>-sleep.pgm the reader's full-screen (758x1024) cover
 */
#ifndef KL_SLEEPPREFS_H
#define KL_SLEEPPREFS_H

#include <stddef.h>

typedef enum { KL_SLEEP_GRAFFITI = 0, KL_SLEEP_COVER, KL_SLEEP_BLANK } kl_sleep_style_t;

typedef struct {
    kl_sleep_style_t style;
    char cover[4096]; /* COVER only: the -sleep.pgm to draw */
    char owner[400];  /* "" = no owner band */
} kl_sleep_plan_t;

/* "cover" / "blank", anything else (NULL too) graffiti. */
kl_sleep_style_t kl_sleep_style_parse(const char *v);
/* "graffiti" | "cover" | "blank". */
const char *kl_sleep_style_key(kl_sleep_style_t s);
/* "Graffiti" | "Book cover" | "Blank". */
const char *kl_sleep_style_label(kl_sleep_style_t s);
/* Next style in the Settings cycle: graffiti -> cover -> blank -> graffiti. */
kl_sleep_style_t kl_sleep_style_next(kl_sleep_style_t s);

/* "If found, please contact: A · B · C" with the set (non-empty) fields, NULL
 * = unset. Cut on a UTF-8 boundary if n is too small. 0, or -1 if none is
 * set (out = ""). */
int kl_owner_line(const char *name, const char *phone, const char *email, char *out, size_t n);

/* <kindling>/covers/<key>-sleep.pgm. 0 / -1 (bad key, too long). */
int kl_sleep_cover_path(const char *kindling_dir, const char *key, char *out, size_t n);
/* The key (16 lower-case hex digits) on the second line of last-book text.
 * 0 / -1 (NULL, malformed). */
int kl_last_book_key(const char *last_book, char key[17]);

/* The sleep screen to show, from settings.conf text (NULL = none), the open
 * book's key (NULL = no book open) and last-book text (NULL = none): the
 * style; for COVER the -sleep.pgm of the open book, or with no book open
 * the last book's, only if that file exists (else GRAFFITI); the owner line
 * ("" if no owner field is set). */
void kl_sleep_plan(const char *kindling_dir, const char *conf, const char *open_key,
                   const char *last_book, kl_sleep_plan_t *p);

/* Write <kindling>/last-book = "path\nkey\n" atomically (no mkdir). 0 / -1
 * (bad key, a newline in path, I/O). */
int kl_last_book_write(const char *kindling_dir, const char *path, const char key[17]);

/* Settings > Reading > Full refresh every: 1 -> 3 -> 6 -> 10 -> 20 -> 0
 * (never) -> 1; other values go to the next step up (7 -> 10, > 20 -> 0). */
int kl_full_every_next(int pages);

#endif
