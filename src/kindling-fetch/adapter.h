/* kindling-fetch: one adapter per source behind this vtable. The registry
 * (adapters.c) maps fk_sources[].id to its adapter. */
#ifndef FK_ADAPTER_H
#define FK_ADAPTER_H

#include <stddef.h>

#include "fetch.h"
#include "result.h"

typedef struct { const char (*codes)[3]; int n; } fk_langs_t;
typedef int (*fk_emit_fn)(void *ctx, const fk_result_t *r); /* 0 go on, -1 stop (limit reached) */

typedef struct {
    const char *id;               /* = fk_sources[].id */
    /* Request URLs for a search (one per language site where needed). Count written
     * (<= max; 0 = this source has nothing to ask for these languages). NULL = no search. */
    int (*search_urls)(const char *query, const fk_langs_t *l, char (*urls)[FK_URL_MAX], int max);
    int (*browse_urls)(const char *list, int page, const fk_langs_t *l, char (*urls)[FK_URL_MAX], int max);
    /* Parse the answer to url. Emits cleaned results (source = id, lang filtered with
     * fk_lang_wanted, at most FK_PER_SOURCE). Count emitted, or -1 (FK_E_PARSE). */
    int (*parse)(const char *url, const char *body, size_t len, const fk_langs_t *l,
                 fk_emit_fn emit, void *ctx);
    /* Optional, for "kf:<id>:<ref>" URLs: page to fetch, then the file URL in it. 0 / -1. */
    int (*resolve_url)(const char *ref, char *out, size_t n);
    int (*resolve_parse)(const char *body, size_t len, char *out, size_t n);
    /* Optional: a mirror for a failed file URL. 0 (out set) / -1 (none). */
    int (*fallback_url)(const char *url, char *out, size_t n);
} fk_adapter_t;

extern const fk_adapter_t fk_ad_gutenberg, fk_ad_wikisource, fk_ad_wikipedia, fk_ad_archive,
                          fk_ad_elejandria, fk_ad_standardebooks, fk_ad_unglueit, fk_ad_arxiv;
const fk_adapter_t *fk_adapter_find(const char *id);   /* adapters.c; NULL if unknown */

#endif
