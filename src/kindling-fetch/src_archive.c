/* kindling-fetch: Internet Archive, public-domain EPUBs only (never loans).
 *   search   https://archive.org/advancedsearch.php?q=(title:(Q) OR creator:(Q))
 *            AND licenseurl:*publicdomain* AND format:EPUB AND NOT lending___status:*
 *            AND language:(<langs>)&fl[]=...&rows=20&output=json
 *   result   url kf:archive:<identifier> (two-step link)
 *   resolve  https://archive.org/metadata/<identifier>: the item's metadata and
 *            files; the smallest plain .epub (no _lcp, no "encrypted") becomes
 *            https://archive.org/download/<identifier>/<name>.
 * The plan named /metadata/<identifier>/files, but that answer has no identifier
 * in it and resolve_parse only gets the body; the whole item answer has both. */
#include "adapter.h"
#include "json.h"
#include "url.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

typedef struct { const char *code, *ia; } ia_lang_t;

/* Book language -> its Internet Archive values (MARC codes and names). */
static const ia_lang_t ia_langs[] = {
    {"en", "eng OR English"},
    {"es", "spa OR Spanish"},
    {"fr", "fre OR fra OR French"},
    {"de", "ger OR deu OR German"},
    {"it", "ita OR Italian"},
    {"pt", "por OR Portuguese"},
};
#define IA_NLANGS (int)(sizeof ia_langs / sizeof ia_langs[0])

/* The owner's words without Lucene specials, spaces collapsed. */
static void ia_terms(const char *q, char *out, size_t n)
{
    size_t o = 0;
    for (const char *p = q; *p && o + 1 < n; p++) {
        char c = *p;
        if (strchr("+-&|!(){}[]^\"~*?:\\/", c) || c == '\t' || c == '\r' || c == '\n')
            c = ' ';
        if (c == ' ' && (o == 0 || out[o - 1] == ' '))
            continue;
        out[o++] = c;
    }
    while (o > 0 && out[o - 1] == ' ')
        o--;
    out[o] = 0;
}

static int ia_search_urls(const char *query, const fk_langs_t *l, char (*urls)[FK_URL_MAX], int max)
{
    char terms[256], langs[160] = "", q[640], enc[FK_URL_MAX];
    if (max < 1)
        return 0;
    ia_terms(query, terms, sizeof terms);
    if (!terms[0])
        return 0;
    for (int i = 0; l && i < l->n; i++)
        for (int k = 0; k < IA_NLANGS; k++)
            if (!strcmp(l->codes[i], ia_langs[k].code)) {
                size_t o = strlen(langs);
                snprintf(langs + o, sizeof langs - o, "%s%s", o ? " OR " : "", ia_langs[k].ia);
            }
    int w = snprintf(q, sizeof q,
                     "(title:(%s) OR creator:(%s)) AND licenseurl:*publicdomain* AND format:EPUB"
                     " AND NOT lending___status:*%s%s%s",
                     terms, terms, langs[0] ? " AND language:(" : "", langs, langs[0] ? ")" : "");
    if (w < 0 || (size_t)w >= sizeof q || fk_url_encode(q, enc, sizeof enc) < 0)
        return 0;
    w = snprintf(urls[0], FK_URL_MAX,
                 "https://archive.org/advancedsearch.php?q=%s&fl[]=identifier&fl[]=title"
                 "&fl[]=creator&fl[]=language&fl[]=description&rows=%d&output=json",
                 enc, FK_PER_SOURCE);
    return w > 0 && w < FK_URL_MAX ? 1 : 0;
}

/* A string, or the first string of an array; -1 if neither. */
static int str_or_first(const fk_json_t *j, int tok, char *out, size_t n)
{
    if (fk_json_is(j, tok, JSMN_ARRAY))
        tok = fk_json_at(j, tok, 0);
    if (!fk_json_is(j, tok, JSMN_STRING)) {
        out[0] = 0;
        return -1;
    }
    return fk_json_str(j, tok, out, n);
}

/* "spa", "Spanish", "es" -> "es"; anything else -> "". */
static void ia_lang_code(const char *v, char *out, size_t n)
{
    out[0] = 0;
    for (int k = 0; k < IA_NLANGS; k++) {
        if (!strcasecmp(v, ia_langs[k].code)) {
            snprintf(out, n, "%s", ia_langs[k].code);
            return;
        }
        const char *p = ia_langs[k].ia;
        while (*p) {
            size_t l = strcspn(p, " ");
            if (l != 2 && strlen(v) == l && !strncasecmp(v, p, l)) {   /* skip "OR" */
                snprintf(out, n, "%s", ia_langs[k].code);
                return;
            }
            p += l;
            p += strspn(p, " ");
        }
    }
}

/* Identifiers are [A-Za-z0-9._-]; anything else is refused (it goes in URLs). */
static int ia_id_ok(const char *id)
{
    size_t l = strlen(id);
    if (l == 0 || l > 100 || id[0] == '.')
        return 0;
    for (const char *p = id; *p; p++)
        if (!isalnum((unsigned char)*p) && *p != '.' && *p != '_' && *p != '-')
            return 0;
    return 1;
}

static int ia_parse(const char *url, const char *body, size_t len, const fk_langs_t *l,
                    fk_emit_fn emit, void *ctx)
{
    fk_json_t j;
    jsmntok_t *toks = malloc(FK_JSON_TOKENS * sizeof *toks);
    int count = -1;
    char buf[1024], id[128];
    (void)url;
    if (!toks)
        return -1;
    if (fk_json_parse(&j, body, len, toks, FK_JSON_TOKENS) < 0)
        goto out;
    int docs = fk_json_path(&j, 0, "response.docs");
    if (!fk_json_is(&j, docs, JSMN_ARRAY))
        goto out;
    count = 0;
    int d = docs + 1;
    for (int k = 0; k < j.t[docs].size && d >= 0 && d < j.n && count < FK_PER_SOURCE;
         k++, d = fk_json_next(&j, d)) {
        fk_result_t r;
        memset(&r, 0, sizeof r);
        if (!fk_json_is(&j, d, JSMN_OBJECT))
            continue;
        if (str_or_first(&j, fk_json_get(&j, d, "identifier"), id, sizeof id) < 0 || !ia_id_ok(id))
            continue;
        if (str_or_first(&j, fk_json_get(&j, d, "language"), buf, 64) == 0)
            ia_lang_code(buf, r.lang, sizeof r.lang);
        if (l && !fk_lang_wanted(r.lang, l->codes, l->n))
            continue;
        if (str_or_first(&j, fk_json_get(&j, d, "title"), buf, sizeof buf) < 0 || !buf[0])
            continue;
        fk_field_set(r.title, sizeof r.title, buf, strlen(buf));
        if (str_or_first(&j, fk_json_get(&j, d, "creator"), buf, sizeof buf) == 0)
            fk_field_set(r.author, sizeof r.author, buf, strlen(buf));
        str_or_first(&j, fk_json_get(&j, d, "description"), buf, sizeof buf); /* cut is fine */
        fk_json_detag(buf);
        fk_field_set(r.summary, sizeof r.summary, buf, strlen(buf));
        snprintf(r.source, sizeof r.source, "archive");
        snprintf(r.format, sizeof r.format, "epub");
        snprintf(r.url, sizeof r.url, "kf:archive:%s", id);
        snprintf(r.id, sizeof r.id, "%s", id);
        if (emit(ctx, &r) < 0)
            break;
        count++;
    }
out:
    free(toks);
    return count;
}

static int ia_resolve_url(const char *ref, char *out, size_t n)
{
    if (!ia_id_ok(ref))
        return -1;
    int w = snprintf(out, n, "https://archive.org/metadata/%s", ref);
    return w > 0 && (size_t)w < n ? 0 : -1;
}

static int ends_with(const char *s, const char *suf)
{
    size_t a = strlen(s), b = strlen(suf);
    return a >= b && !strcasecmp(s + a - b, suf);
}

static int ia_resolve_parse(const char *body, size_t len, char *out, size_t n)
{
    fk_json_t j;
    jsmntok_t *toks = malloc(FK_JSON_TOKENS * sizeof *toks);
    char id[128], name[512], best[512] = "", sz[32], enc[FK_URL_MAX];
    unsigned long long best_size = 0;
    int rc = -1;
    if (n)
        out[0] = 0;
    if (!toks)
        return -1;
    if (fk_json_parse(&j, body, len, toks, FK_JSON_TOKENS) < 0)
        goto out;
    if (str_or_first(&j, fk_json_path(&j, 0, "metadata.identifier"), id, sizeof id) < 0 || !ia_id_ok(id))
        goto out;
    int files = fk_json_get(&j, 0, "files");
    if (!fk_json_is(&j, files, JSMN_ARRAY))
        goto out;
    int f = files + 1;
    for (int k = 0; k < j.t[files].size && f >= 0 && f < j.n; k++, f = fk_json_next(&j, f)) {
        int nt = fk_json_get(&j, f, "name");
        if (!fk_json_is(&j, nt, JSMN_STRING) || fk_json_str(&j, nt, name, sizeof name) < 0)
            continue;
        if (!ends_with(name, ".epub") || strstr(name, "_lcp") || strstr(name, "encrypted") ||
            strstr(name, "..") || name[0] == '/')
            continue;
        unsigned long long size = ~0ull;
        if (fk_json_str(&j, fk_json_get(&j, f, "size"), sz, sizeof sz) == 0 && sz[0] >= '0' && sz[0] <= '9')
            size = strtoull(sz, NULL, 10);
        if (!best[0] || size < best_size) {
            snprintf(best, sizeof best, "%s", name);
            best_size = size;
        }
    }
    if (!best[0] || fk_url_encode(best, enc, sizeof enc) < 0)
        goto out;
    /* keep sub-directories: %2F back to / */
    char *o = enc;
    for (const char *p = enc; *p;) {
        if (!strncmp(p, "%2F", 3)) {
            *o++ = '/';
            p += 3;
        } else {
            *o++ = *p++;
        }
    }
    *o = 0;
    int w = snprintf(out, n, "https://archive.org/download/%s/%s", id, enc);
    if (w > 0 && (size_t)w < n)
        rc = 0;
    else if (n)
        out[0] = 0;
out:
    free(toks);
    return rc;
}

const fk_adapter_t fk_ad_archive = {
    .id = "archive",
    .search_urls = ia_search_urls,
    .parse = ia_parse,
    .resolve_url = ia_resolve_url,
    .resolve_parse = ia_resolve_parse,
};
