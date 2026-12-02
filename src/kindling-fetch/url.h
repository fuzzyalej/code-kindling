/* kindling-fetch URL helpers (pure). */
#ifndef FK_URL_H
#define FK_URL_H

#include <stddef.h>

int fk_url_encode(const char *s, char *out, size_t n);     /* RFC 3986 unreserved kept, rest %XX; 0 / -1 */
int fk_url_host(const char *url, char *out, size_t n);     /* "en.wikisource.org"; 0 / -1 */
/* Mediawiki titles: spaces -> '_', then fk_url_encode. */
int fk_url_title(const char *title, char *out, size_t n);

#endif
