/*
 * textwrap.h — pure text layout for the paged text view (ui_text_view):
 * sanitize control bytes, wrap paragraphs to a pixel width. The width
 * function is injected so this is host-tested without FreeType.
 */
#ifndef KL_TEXTWRAP_H
#define KL_TEXTWRAP_H

#include <stddef.h>

typedef int (*kl_width_fn)(void *ctx, const char *s, size_t len); /* px */
typedef struct { size_t off, len; } kl_line_t;
typedef struct { kl_line_t *v; int n, cap; } kl_lines_t;

/* In place: '\t' -> ' ', '\r' dropped, other < 0x20 (not '\n') and 0x7f -> '?';
 * returns the new length. */
size_t kl_text_sanitize(char *s, size_t len);
/* Paragraphs at '\n' (a trailing '\n' adds no line); greedy wrap at spaces to
 * max_w (space runs at a break are dropped from both lines); a word wider
 * than max_w is cut at a code-point boundary; >= 1 code point per line.
 * Lines are appended to out (zero it first). 0 / -1 ENOMEM. */
int kl_wrap_text(const char *s, size_t len, int max_w, kl_width_fn w, void *ctx, kl_lines_t *out);
void kl_lines_free(kl_lines_t *l);

#endif
