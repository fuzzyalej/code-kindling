/* kindling-fetch: bounded JSON accessors over jsmn (strict mode, parent links).
 * The token array is the size limit (at most FK_JSON_TOKENS tokens), nesting
 * deeper than FK_JSON_DEPTH objects/arrays is refused. Pure. */
#ifndef FK_JSON_H
#define FK_JSON_H

#include <stddef.h>

#ifndef JSMN_STRICT
#define JSMN_STRICT
#endif
#ifndef JSMN_PARENT_LINKS
#define JSMN_PARENT_LINKS
#endif
#ifndef FK_JSON_IMPL
#define JSMN_HEADER         /* declarations only; json.c holds the parser */
#endif
#include "jsmn.h"

#define FK_JSON_TOKENS 4096
#define FK_JSON_DEPTH 32

typedef struct { const char *js; jsmntok_t *t; int n; } fk_json_t;

/* Parse (at most FK_JSON_TOKENS tokens, depth <= 32). 0 / -1 (bad, too deep, too many). */
int fk_json_parse(fk_json_t *j, const char *js, size_t len, jsmntok_t *toks, int ntoks);
int fk_json_get(const fk_json_t *j, int obj, const char *key);   /* value token index or -1 */
int fk_json_next(const fk_json_t *j, int tok);                   /* token after tok's subtree */
/* String (unescaped; \uXXXX incl. surrogate pairs -> UTF-8, lone surrogates and
 * \u0000 -> '?') or primitive (raw text). 0 / -1 (not a string/primitive, bad
 * index, or out too small: then out holds the start, cut on a UTF-8 boundary). */
int fk_json_str(const fk_json_t *j, int tok, char *out, size_t n);
int fk_json_path(const fk_json_t *j, int obj, const char *dotted); /* "query.search" */

/* Small helpers for the adapters. */
int fk_json_is(const fk_json_t *j, int tok, jsmntype_t type);    /* 1 if tok valid and of type */
/* Element i of array tok, or -1. */
int fk_json_at(const fk_json_t *j, int arr, int i);

/* HTML text from a search snippet or description, in place: tags dropped, then
 * &quot; &amp; &lt; &gt; &apos; and numeric &#NN; / &#xHH; decoded (non-ASCII
 * numeric ones -> '?'). Not JSON, but shared by the JSON adapters. */
void fk_json_detag(char *s);

#endif
