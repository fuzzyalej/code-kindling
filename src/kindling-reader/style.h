/* Reading style: text-size ladder, typefaces, user CSS. */
#ifndef KINDLING_READER_STYLE_H
#define KINDLING_READER_STYLE_H

#include <stddef.h>

#define RD_SIZE_COUNT 6
#define RD_SIZE_DEFAULT 2
extern const int rd_size_px[RD_SIZE_COUNT]; /* {28, 32, 36, 40, 46, 52} */

typedef enum { RD_FACE_LITERATA = 0, RD_FACE_INTER, RD_FACE_COUNT } rd_face_t;

#define RD_LAYOUT_VERSION 2 /* bump whenever CSS or margins change */
/* Page margins (px). The progress mark (policy.h) sits inside the bottom
 * margin, clear of the PW2 bezel that hides the panel's outer few pixels. */
#define RD_MARGIN_X 32
#define RD_MARGIN_TOP 40
#define RD_MARGIN_BOTTOM 56

#define RD_FONT_DIR "/usr/share/kindling/fonts/reader"

const char *rd_face_name(rd_face_t f);               /* "Literata", "Inter" */
const char *rd_face_key(rd_face_t f);                /* "literata", "inter" */
int rd_face_from_key(const char *s, rd_face_t *out); /* 0 / -1 */
int rd_size_clamp(int idx);                          /* into [0, RD_SIZE_COUNT-1] */
/* $KINDLING_READER_FONTS if set and non-empty, else RD_FONT_DIR. */
const char *rd_font_dir(void);
/* User CSS for MuPDF: @font-face rules for the face (EPUB finds fonts only
 * through them), then page/body/paragraph rules. Text is always ragged-right.
 * The page margins are ours alone: html and body lose any margin and padding
 * the book sets (Gutenberg's 20% body margin sits in @media screen, which
 * MuPDF 1.22 skips anyway); indentation of blockquotes, poems and other
 * inner blocks is left to the book.
 * 0 on success, -1 if buf is too small. */
int rd_user_css(rd_face_t face, const char *font_dir, char *buf, size_t n);

#endif
