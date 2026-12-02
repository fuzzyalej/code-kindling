/* kindling-fetch: search and browse (see search.h). Every source that is
 * asked gets its requests in one fk_http_many round; its answers are parsed
 * by its adapter into a per-source buffer, so a source whose answer turns
 * out to be garbage prints nothing but its #fail line. */
#define _GNU_SOURCE
#include "search.h"

#include "net.h"
#include "result.h"

#include <stdlib.h>
#include <string.h>

const fk_adapter_t *(*fk_test_adapters)(const char *id) = NULL;

const fk_adapter_t *fk_find_adapter(const char *id)
{
    if (fk_test_adapters) {
        const fk_adapter_t *a = fk_test_adapters(id);
        if (a)
            return a;
    }
    return fk_adapter_find(id);
}

size_t fk_body_max(const char *id)
{
    static const char *const xml[] = {"standardebooks", "unglueit", "arxiv"};
    for (size_t i = 0; i < sizeof xml / sizeof xml[0]; i++)
        if (!strcmp(id, xml[i]))
            return FK_XML_MAX;
    return FK_BODY_MAX;
}

#define URLS_PER_SOURCE FK_LANG_MAX

typedef struct {
    int src;               /* index in fk_sources */
    const fk_adapter_t *ad;
    int first, n;          /* its requests in the round */
} job_t;

/* Lines of one source, kept until we know its answer parsed. */
typedef struct {
    char *buf;
    size_t len, cap;
    int count, oom;
    const char *id;
    const fk_run_cfg_t *c;
} sink_t;

static int sink_add(sink_t *s, const char *line)
{
    size_t n = strlen(line);
    if (s->len + n + 1 > s->cap) {
        size_t cap = s->cap ? s->cap * 2 : 8192;
        while (cap < s->len + n + 1)
            cap *= 2;
        char *nb = realloc(s->buf, cap);
        if (!nb) {
            s->oom = 1;
            return -1;
        }
        s->buf = nb;
        s->cap = cap;
    }
    memcpy(s->buf + s->len, line, n + 1);
    s->len += n;
    return 0;
}

/* fk_emit_fn: re-checks what the adapter gives (source, language, format,
 * a URL), formats the line, stops the adapter at FK_PER_SOURCE. */
static int emit(void *ctx, const fk_result_t *r)
{
    sink_t *s = ctx;
    if (s->count >= FK_PER_SOURCE)
        return -1;
    fk_result_t q = *r;
    fk_field_set(q.source, sizeof q.source, s->id, strlen(s->id));
    fk_field_clean(q.title, sizeof q.title);
    fk_field_clean(q.author, sizeof q.author);
    fk_field_clean(q.lang, sizeof q.lang);
    fk_field_clean(q.format, sizeof q.format);
    fk_field_clean(q.url, sizeof q.url);
    fk_field_clean(q.summary, sizeof q.summary);
    fk_field_clean(q.id, sizeof q.id);
    if (!fk_lang_wanted(q.lang, s->c->codes, s->c->ncodes) || fk_format_rank(q.format) < 0 || !q.url[0])
        return 0;
    char line[sizeof(fk_result_t) + 16];
    if (fk_result_format(&q, line, sizeof line) < 0 || sink_add(s, line) < 0)
        return 0;
    s->count++;
    return s->count >= FK_PER_SOURCE ? -1 : 0;
}

/* Runs the jobs (all requests at once), prints results in job order, then the
 * status lines. Exit code per search.h. */
static int run(const fk_run_cfg_t *c, job_t *jobs, int nj, char (*urls)[FK_URL_MAX], int nurls, FILE *out)
{
    fk_req_t *req = calloc((size_t)(nurls ? nurls : 1), sizeof *req);
    char *status = calloc((size_t)nj + 1, 48);
    if (!req || !status) {
        free(req);
        free(status);
        return FK_E_SERVER;
    }
    for (int j = 0; j < nj; j++)
        for (int k = 0; k < jobs[j].n; k++) {
            req[jobs[j].first + k].url = urls[jobs[j].first + k];
            req[jobs[j].first + k].max = fk_body_max(jobs[j].ad->id);
        }
    if (nurls)
        fk_http_many(req, nurls, FK_SEARCH_MS);
    size_t slen = 0;
    int asked = 0, answered = 0, any_tls = 0, any_cert = 0, all_net = 1;
    for (int j = 0; j < nj; j++) {
        const char *id = fk_sources[jobs[j].src].id;
        if (jobs[j].n == 0)
            continue;
        asked++;
        sink_t s = {.id = id, .c = c};
        fk_langs_t langs = {c->codes, c->ncodes};
        int ok = 0, fail = 0;
        for (int k = 0; k < jobs[j].n; k++) {
            fk_req_t *r = &req[jobs[j].first + k];
            if (r->err != FK_OK) {
                /* a certificate failure says the most: keep it (the clock first) */
                if (!fail || r->err == FK_E_TLS || (r->err == FK_E_CERT && fail != FK_E_TLS))
                    fail = r->err;
                continue;
            }
            if (s.count >= FK_PER_SOURCE) {
                ok = 1;
                continue;
            }
            size_t len0 = s.len;
            int count0 = s.count;
            int pr = jobs[j].ad->parse(r->url, r->body, r->len, &langs, emit, &s);
            if (pr < 0 && s.count < FK_PER_SOURCE) {
                s.len = len0; /* drop what this answer emitted */
                s.count = count0;
                if (s.buf)
                    s.buf[len0] = 0;
                if (!fail)
                    fail = FK_E_PARSE;
            } else {
                ok = 1;
            }
        }
        if (ok) {
            answered++;
            if (s.len)
                fwrite(s.buf, 1, s.len, out);
            slen += (size_t)snprintf(status + slen, 48, "#done\t%s\t%d\n", id, s.count);
        } else {
            if (!fail)
                fail = FK_E_PARSE;
            slen += (size_t)snprintf(status + slen, 48, "#fail\t%s\t%d\n", id, fail);
            if (fail == FK_E_TLS)
                any_tls = 1;
            if (fail == FK_E_CERT)
                any_cert = 1;
            if (fail != FK_E_NET)
                all_net = 0;
        }
        free(s.buf);
    }
    fputs(status, out);
    fflush(out);
    fk_req_free(req, nurls);
    free(req);
    free(status);
    if (answered || !asked)
        return FK_OK;
    return any_tls ? FK_E_TLS : any_cert ? FK_E_CERT : all_net ? FK_E_NET : FK_E_SERVER;
}

int fk_search(const fk_run_cfg_t *c, const char *query, FILE *out)
{
    job_t jobs[FK_SRC_MAX];
    char (*urls)[FK_URL_MAX] = calloc(FK_SRC_MAX * URLS_PER_SOURCE, FK_URL_MAX);
    if (!urls)
        return FK_E_SERVER;
    fk_langs_t langs = {c->codes, c->ncodes};
    int nj = 0, nurls = 0;
    for (int i = 0; i < fk_nsources && i < FK_SRC_MAX; i++) {
        if (!c->on[i] || !fk_sources[i].can_search)
            continue;
        const fk_adapter_t *ad = fk_find_adapter(fk_sources[i].id);
        if (!ad || !ad->search_urls || !ad->parse)
            continue; /* not searchable (yet) */
        int n = ad->search_urls(query, &langs, urls + nurls, URLS_PER_SOURCE);
        if (n < 0)
            n = 0;
        if (n > URLS_PER_SOURCE)
            n = URLS_PER_SOURCE;
        jobs[nj++] = (job_t){i, ad, nurls, n};
        nurls += n;
    }
    int rc = run(c, jobs, nj, urls, nurls, out);
    free(urls);
    return rc;
}

int fk_browse(const fk_run_cfg_t *c, const char *source, const char *list, int page, FILE *out)
{
    int i = fk_source_index(source);
    if (i < 0 || i >= FK_SRC_MAX) {
        fprintf(stderr, "kindling-fetch: unknown source '%s'\n", source);
        return FK_E_USAGE;
    }
    int has = 0;
    for (int k = 0; k < 2 && fk_sources[i].list_ids[k]; k++)
        if (!strcmp(fk_sources[i].list_ids[k], list))
            has = 1;
    if (!has || page < 1) {
        fprintf(stderr, "kindling-fetch: %s has no list '%s' (page %d)\n", source, list, page);
        return FK_E_USAGE;
    }
    if (!c->on[i]) {
        fprintf(stderr, "kindling-fetch: %s is switched off in the sources file\n", source);
        return FK_E_USAGE;
    }
    const fk_adapter_t *ad = fk_find_adapter(source);
    if (!ad || !ad->browse_urls || !ad->parse) {
        fprintf(out, "#fail\t%s\t%d\n", source, FK_E_SERVER);
        fflush(out);
        return FK_E_SERVER;
    }
    char (*urls)[FK_URL_MAX] = calloc(URLS_PER_SOURCE, FK_URL_MAX);
    if (!urls)
        return FK_E_SERVER;
    fk_langs_t langs = {c->codes, c->ncodes};
    int n = ad->browse_urls(list, page, &langs, urls, URLS_PER_SOURCE);
    if (n < 0)
        n = 0;
    if (n > URLS_PER_SOURCE)
        n = URLS_PER_SOURCE;
    job_t job = {i, ad, 0, n};
    int rc = run(c, &job, 1, urls, n, out);
    free(urls);
    return rc;
}
