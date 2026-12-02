/* kindling-fetch: the name a downloaded book gets, and putting it in place
 * without ever overwriting anything. */
#ifndef FK_NAME_H
#define FK_NAME_H

#include <stddef.h>

#define FK_NAME_STEM_MAX 120

/* "Author - Title" (or "Title" if author empty, "Book" if both empty, "Author - Book"
 * if only the title is), FAT-safe: \ / : * ? " < > | and control bytes -> ' ',
 * invalid UTF-8 -> '_', spaces collapsed, leading dots/spaces and trailing
 * dots/spaces dropped, cut to FK_NAME_STEM_MAX bytes on a code-point boundary;
 * then "." ext. out always NUL-terminated (n >= 1). */
void fk_book_filename(const char *author, const char *title, const char *ext, char *out, size_t n);
/* fk_book_filename, then kl_unique_name in dir (" (2)", " (3)"… on a case-insensitive
 * clash), then tmp is moved to dir/name without replacing anything that appeared
 * meanwhile. 0 (the final path in out) / -1 (errno). */
int fk_place(const char *tmp, const char *dir, const char *author, const char *title,
             const char *ext, char *out, size_t n);

#endif
