/* kindling-fetch: Wikisource and Wikipedia through the MediaWiki search API,
 * one site per wanted language:
 *   https://<lang>.<site>/w/api.php?action=query&list=search&srsearch=<q>
 *       &srnamespace=0&srlimit=<20|10>&format=json&srprop=snippet
 * Wikisource adds a category for en (Ready_for_export) and es (Textos_validados);
 * other languages search everything (rougher). Its files come from ws-export
 * (EPUB3; the live host is ws-export.wmcloud.org: "wsexport.wmcloud.org" has no
 * DNS record, checked 2026-12-02). Subpages ("Marianela/XXII") are chapters and
 * are dropped. Wikipedia articles come as the REST API's mobile A4 PDF.
 * The language of a result is the one of the site that answered. */
#include "adapter.h"
#include "json.h"
#include "url.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WS_EXPORT "https://ws-export.wmcloud.org/?format=epub-3&lang="

typedef struct {
    const char *site;       /* "wikisource.org" */
    int limit;
} mw_site_t;

static const mw_site_t ws_site = {"wikisource.org", 20}, wp_site = {"wikipedia.org", 10};

static const char *ws_category(const char *lang)
{
    if (!strcmp(lang, "en"))
        return " incategory:Ready_for_export";
    if (!strcmp(lang, "es"))
        return " incategory:Textos_validados";
    return "";
}

static int mw_urls(const mw_site_t *s, int ws, const char *query, const fk_langs_t *l,
                   char (*urls)[FK_URL_MAX], int max)
{
    char q[FK_URL_MAX / 2], enc[FK_URL_MAX];
    int n = 0;
    for (int i = 0; l && i < l->n && n < max; i++) {
        const char *lang = l->codes[i];
        int w = snprintf(q, sizeof q, "%s%s", query, ws ? ws_category(lang) : "");
        if (w < 0 || (size_t)w >= sizeof q || fk_url_encode(q, enc, sizeof enc) < 0)
            continue;
        w = snprintf(urls[n], FK_URL_MAX,
                     "https://%s.%s/w/api.php?action=query&list=search&srsearch=%s"
                     "&srnamespace=0&srlimit=%d&format=json&srprop=snippet",
                     lang, s->site, enc, s->limit);
        if (w > 0 && w < FK_URL_MAX)
            n++;
    }
    return n;
}

static int ws_search_urls(const char *query, const fk_langs_t *l, char (*urls)[FK_URL_MAX], int max)
{
    return mw_urls(&ws_site, 1, query, l, urls, max);
}

static int wp_search_urls(const char *query, const fk_langs_t *l, char (*urls)[FK_URL_MAX], int max)
{
    return mw_urls(&wp_site, 0, query, l, urls, max);
}

/* The site's language: "es" from https://es.wikisource.org/... ("" if not 2-3 letters). */
static void site_lang(const char *url, char *out, size_t n)
{
    char host[256];
    out[0] = 0;
    if (fk_url_host(url, host, sizeof host) < 0)
        return;
    size_t l = strcspn(host, ".");
    if ((l == 2 || l == 3) && host[l] == '.' && l < n) {
        for (size_t i = 0; i < l; i++)
            if (host[i] < 'a' || host[i] > 'z')
                return;
        memcpy(out, host, l);
        out[l] = 0;
    }
}

static int mw_parse(int ws, const char *url, const char *body, size_t len, const fk_langs_t *l,
                    fk_emit_fn emit, void *ctx)
{
    fk_json_t j;
    jsmntok_t *toks = malloc(FK_JSON_TOKENS * sizeof *toks);
    int count = -1;
    char lang[4], title[512], ttl[FK_URL_MAX], buf[1024];
    if (!toks)
        return -1;
    if (fk_json_parse(&j, body, len, toks, FK_JSON_TOKENS) < 0)
        goto out;
    int res = fk_json_path(&j, 0, "query.search");
    if (!fk_json_is(&j, res, JSMN_ARRAY))
        goto out;                           /* an "error" answer too */
    count = 0;
    site_lang(url, lang, sizeof lang);
    if (!lang[0] || (l && !fk_lang_wanted(lang, l->codes, l->n)))
        goto out;                           /* a site we can't place: nothing */
    int e = res + 1;
    for (int k = 0; k < j.t[res].size && e >= 0 && e < j.n && count < FK_PER_SOURCE;
         k++, e = fk_json_next(&j, e)) {
        fk_result_t r;
        memset(&r, 0, sizeof r);
        if (fk_json_str(&j, fk_json_get(&j, e, "title"), title, sizeof title) < 0 ||
            !fk_json_is(&j, fk_json_get(&j, e, "title"), JSMN_STRING) || !title[0])
            continue;
        if (ws && strchr(title, '/'))
            continue;                       /* a chapter of a work */
        if (fk_url_title(title, ttl, sizeof ttl) < 0)
            continue;
        int w = ws ? snprintf(r.url, sizeof r.url, WS_EXPORT "%s&page=%s", lang, ttl)
                   : snprintf(r.url, sizeof r.url,
                              "https://%s.wikipedia.org/api/rest_v1/page/pdf/%s/a4/mobile", lang, ttl);
        if (w < 0 || (size_t)w >= sizeof r.url)
            continue;
        fk_field_set(r.title, sizeof r.title, title, strlen(title));
        w = snprintf(buf, sizeof buf, "%s:%s", lang, title);
        if (w < 0 || (size_t)w >= sizeof r.id)
            continue;                       /* an id cut short would not match later */
        fk_field_set(r.id, sizeof r.id, buf, strlen(buf));
        fk_json_str(&j, fk_json_get(&j, e, "snippet"), buf, sizeof buf); /* cut is fine */
        fk_json_detag(buf);
        fk_field_set(r.summary, sizeof r.summary, buf, strlen(buf));
        snprintf(r.source, sizeof r.source, "%s", ws ? "wikisource" : "wikipedia");
        snprintf(r.format, sizeof r.format, "%s", ws ? "epub" : "pdf");
        snprintf(r.author, sizeof r.author, "%s", ws ? "" : "Wikipedia");
        snprintf(r.lang, sizeof r.lang, "%s", lang);
        if (emit(ctx, &r) < 0)
            break;
        count++;
    }
out:
    free(toks);
    return count;
}

static int ws_parse(const char *url, const char *body, size_t len, const fk_langs_t *l,
                    fk_emit_fn emit, void *ctx)
{
    return mw_parse(1, url, body, len, l, emit, ctx);
}

static int wp_parse(const char *url, const char *body, size_t len, const fk_langs_t *l,
                    fk_emit_fn emit, void *ctx)
{
    return mw_parse(0, url, body, len, l, emit, ctx);
}

const fk_adapter_t fk_ad_wikisource = {
    .id = "wikisource",
    .search_urls = ws_search_urls,
    .parse = ws_parse,
};

const fk_adapter_t fk_ad_wikipedia = {
    .id = "wikipedia",
    .search_urls = wp_search_urls,
    .parse = wp_parse,
};
