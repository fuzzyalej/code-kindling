/* kindling-fetch: search and browse across the sources (one parallel round
 * of requests, answers parsed by each source's adapter, merged in
 * fk_sources order), and the adapter lookup the CLI uses. */
#ifndef FK_SEARCH_H
#define FK_SEARCH_H

#include <stdio.h>

#include "adapter.h"
#include "srctab.h"

typedef struct { const char (*codes)[3]; int ncodes; int on[FK_SRC_MAX]; } fk_run_cfg_t;

/* Every enabled searchable source (fk_sources order), one fk_http_many round
 * (FK_SEARCH_MS), parse, print results then status lines to out: per source
 * that was asked, "#done\t<id>\t<count>" or "#fail\t<id>\t<code>" (16 when
 * nothing it answered could be parsed). Exit code per the Decisions: 0 if at
 * least one source answered (or none had anything to ask); else 11 if any
 * failed with TLS, else 10 if all failed with 10, else 12. */
int fk_search(const fk_run_cfg_t *c, const char *query, FILE *out);
/* The same for one browse list of one source. 2 (message on stderr) for an
 * unknown or switched-off source, an unknown list or page < 1. */
int fk_browse(const fk_run_cfg_t *c, const char *source, const char *list, int page, FILE *out);
/* For tests: consulted before fk_adapter_find (NULL = none), so a test can stand in
 * fixture adapters under real ids before streams A/B merge. */
extern const fk_adapter_t *(*fk_test_adapters)(const char *id);
/* fk_test_adapters (if set and it has one), else fk_adapter_find. */
const fk_adapter_t *fk_find_adapter(const char *id);
/* Body cap for a source's answers: FK_XML_MAX for the Atom/OPDS sources,
 * FK_BODY_MAX (JSON, HTML) for the others. */
size_t fk_body_max(const char *id);

#endif
