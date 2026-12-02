/* kindling-fetch result lines: one result = 8 tab-separated fields
 *   source title author lang format url summary id
 * plus status lines "#done\t<source>\t<count>" and "#fail\t<source>\t<code>".
 * Pure; also compiled into the launcher (fk_result.o). */
#ifndef FK_RESULT_H
#define FK_RESULT_H

#include <stddef.h>

#include "fetch.h"

typedef struct {
    char source[16], title[256], author[128], lang[4], format[8];
    char url[FK_URL_MAX], summary[320], id[128];
} fk_result_t;

/* In place: control bytes (incl. tab, CR, LF) -> ' ', runs of ' ' collapsed, trimmed,
 * invalid UTF-8 bytes -> '?', then cut to < max bytes on a code-point boundary. */
void fk_field_clean(char *s, size_t max);
/* Copy src (len bytes, not NUL-terminated) into dst[max] and clean it. */
void fk_field_set(char *dst, size_t max, const char *src, size_t len);
int  fk_result_format(const fk_result_t *r, char *out, size_t n); /* 8 fields + '\n'; 0 / -1 (too long) */
int  fk_result_parse(const char *line, fk_result_t *r);           /* exactly 8 fields; 0 / -1 */

typedef enum { FK_LINE_RESULT, FK_LINE_DONE, FK_LINE_FAIL, FK_LINE_OTHER } fk_line_t;
/* Classifies a line; for DONE/FAIL fills src[16] and *val (count / exit code). */
fk_line_t fk_line_kind(const char *line, char src[16], int *val);

/* 1 if lang is "" or one of codes[0..n). */
int  fk_lang_wanted(const char *lang, const char (*codes)[3], int n);
/* Format preference: epub 0, fb2 1, pdf 2, cbz 3, xps 4, anything else -1. */
int  fk_format_rank(const char *format);

#endif
