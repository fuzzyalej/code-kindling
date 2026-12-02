/* kindling-fetch: Project Gutenberg through the Gutendex JSON API.
 *   search  https://gutendex.com/books/?search=<q>&languages=en,es
 *   browse  popular: https://gutendex.com/books/?languages=en,es&sort=popular[&page=N]
 * Files: the plain (no-images) EPUB. Gutendex lists one URL per MIME type;
 * today the EPUB one is usually /ebooks/<id>.epub3.images (~24 MB with
 * images), so when no plain EPUB is listed the no-images file
 * /cache/epub/<id>/pg<id>.epub (~0.6 MB) is used instead.
 * Mirror: gutenberg.pglaf.org serves /cache/epub/... but not /ebooks/...
 * (checked 2026-12-02), so /ebooks/<id>.epub* falls back to the cache path. */
#include "adapter.h"
#include "json.h"
#include "url.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GD_BASE "https://gutendex.com/books/?"
#define PG_WWW "https://www.gutenberg.org"
#define PG_MIRROR "https://gutenberg.pglaf.org"

static int join_langs(const fk_langs_t *l, char *out, size_t n)
{
    size_t o = 0;
    out[0] = 0;
    for (int i = 0; l && i < l->n; i++) {
        int w = snprintf(out + o, n - o, "%s%s", o ? "," : "", l->codes[i]);
        if (w < 0 || (size_t)w >= n - o)
            return -1;
        o += (size_t)w;
    }
    return 0;
}

static int gd_search_urls(const char *query, const fk_langs_t *l, char (*urls)[FK_URL_MAX], int max)
{
    char q[FK_URL_MAX / 2], langs[64];
    if (max < 1 || fk_url_encode(query, q, sizeof q) < 0 || join_langs(l, langs, sizeof langs) < 0)
        return 0;
    int w = snprintf(urls[0], FK_URL_MAX, GD_BASE "search=%s%s%s", q,
                     langs[0] ? "&languages=" : "", langs);
    return w > 0 && w < FK_URL_MAX ? 1 : 0;
}

static int gd_browse_urls(const char *list, int page, const fk_langs_t *l, char (*urls)[FK_URL_MAX], int max)
{
    char langs[64], pg[24] = "";
    if (max < 1 || strcmp(list, "popular") || join_langs(l, langs, sizeof langs) < 0)
        return 0;
    if (page > 1)
        snprintf(pg, sizeof pg, "&page=%d", page);
    int w = snprintf(urls[0], FK_URL_MAX, GD_BASE "%s%s%ssort=popular%s",
                     langs[0] ? "languages=" : "", langs, langs[0] ? "&" : "", pg);
    return w > 0 && w < FK_URL_MAX ? 1 : 0;
}

static int ends_with(const char *s, const char *suf)
{
    size_t a = strlen(s), b = strlen(suf);
    return a >= b && !memcmp(s + a - b, suf, b);
}

/* 0 best (.epub.noimages or /pg<id>.epub), 1 /ebooks/<id>.epub, 2 a name
 * without "images", 3 only an images EPUB (use the cache no-images file). */
static int epub_rank(const char *url, const char *id)
{
    char suf[48];
    if (strncmp(url, "https://", 8) && strncmp(url, "http://", 7))
        return -1;
    snprintf(suf, sizeof suf, "/pg%s.epub", id);
    if (ends_with(url, ".epub.noimages") || ends_with(url, suf))
        return 0;
    snprintf(suf, sizeof suf, "/ebooks/%s.epub", id);
    if (ends_with(url, suf))
        return 1;
    const char *name = strrchr(url, '/');
    if (!strstr(name ? name : url, "images"))
        return 2;
    return 3;
}

static int pick_epub(const fk_json_t *j, int formats, const char *id, char *out, size_t n)
{
    char url[FK_URL_MAX];
    int best = 4;
    if (!fk_json_is(j, formats, JSMN_OBJECT))
        return -1;
    int i = formats + 1;
    for (int k = 0; k < j->t[formats].size && i >= 0 && i + 1 < j->n; k++) {
        const jsmntok_t *key = &j->t[i];
        static const char mime[] = "application/epub+zip";
        if (key->type == JSMN_STRING && key->end - key->start >= (int)sizeof mime - 1 &&
            !memcmp(j->js + key->start, mime, sizeof mime - 1) &&
            fk_json_is(j, i + 1, JSMN_STRING) && fk_json_str(j, i + 1, url, sizeof url) == 0) {
            int r = epub_rank(url, id);
            if (r >= 0 && r < best && r < 3) {
                if (strlen(url) >= n)
                    return -1;
                strcpy(out, url);
                best = r;
            } else if (r == 3 && best == 4) {
                best = 3;
            }
        }
        i = fk_json_next(j, i + 1);
    }
    if (best == 3) {
        int w = snprintf(out, n, PG_WWW "/cache/epub/%s/pg%s.epub", id, id);
        return w > 0 && (size_t)w < n ? 0 : -1;
    }
    return best < 3 ? 0 : -1;
}

static int is_number(const char *s)
{
    if (!*s || strlen(s) > 12)
        return 0;
    for (; *s; s++)
        if (*s < '0' || *s > '9')
            return 0;
    return 1;
}

/* The first wanted language of the book, else its first one (then dropped). */
static void pick_lang(const fk_json_t *j, int langs, const fk_langs_t *l, char *out, size_t n)
{
    char c[8];
    out[0] = 0;
    if (!fk_json_is(j, langs, JSMN_ARRAY))
        return;
    for (int k = 0; k < j->t[langs].size; k++) {
        if (fk_json_str(j, fk_json_at(j, langs, k), c, sizeof c) < 0 || strlen(c) != 2)
            continue;
        if (!out[0])
            snprintf(out, n, "%s", c);
        if (l && fk_lang_wanted(c, l->codes, l->n)) {
            snprintf(out, n, "%s", c);
            return;
        }
    }
}

static int gd_parse(const char *url, const char *body, size_t len, const fk_langs_t *l,
                    fk_emit_fn emit, void *ctx)
{
    fk_json_t j;
    jsmntok_t *toks = malloc(FK_JSON_TOKENS * sizeof *toks);
    int count = -1;
    char buf[2048], id[16];
    (void)url;
    if (!toks)
        return -1;
    if (fk_json_parse(&j, body, len, toks, FK_JSON_TOKENS) < 0)
        goto out;
    int res = fk_json_get(&j, 0, "results");
    if (!fk_json_is(&j, res, JSMN_ARRAY))
        goto out;
    count = 0;
    int b = res + 1;
    for (int k = 0; k < j.t[res].size && b >= 0 && b < j.n && count < FK_PER_SOURCE;
         k++, b = fk_json_next(&j, b)) {
        fk_result_t r;
        memset(&r, 0, sizeof r);
        if (!fk_json_is(&j, b, JSMN_OBJECT))
            continue;
        if (fk_json_str(&j, fk_json_get(&j, b, "id"), id, sizeof id) < 0 || !is_number(id))
            continue;
        pick_lang(&j, fk_json_get(&j, b, "languages"), l, r.lang, sizeof r.lang);
        if (l && !fk_lang_wanted(r.lang, l->codes, l->n))
            continue;
        if (fk_json_str(&j, fk_json_get(&j, b, "title"), buf, sizeof buf) < 0 || !buf[0])
            continue;
        fk_field_set(r.title, sizeof r.title, buf, strlen(buf));
        if (pick_epub(&j, fk_json_get(&j, b, "formats"), id, r.url, sizeof r.url) < 0)
            continue;                       /* no EPUB: nothing worth taking */
        int a = fk_json_get(&j, fk_json_at(&j, fk_json_get(&j, b, "authors"), 0), "name");
        if (fk_json_str(&j, a, buf, sizeof buf) == 0)
            fk_field_set(r.author, sizeof r.author, buf, strlen(buf));
        /* a long summary is cut by fk_json_str; whatever fits is kept */
        fk_json_str(&j, fk_json_at(&j, fk_json_get(&j, b, "summaries"), 0), buf, sizeof buf);
        fk_field_set(r.summary, sizeof r.summary, buf, strlen(buf));
        snprintf(r.source, sizeof r.source, "gutenberg");
        snprintf(r.format, sizeof r.format, "epub");
        snprintf(r.id, sizeof r.id, "%s", id);
        fk_field_clean(r.url, sizeof r.url);
        if (emit(ctx, &r) < 0)
            break;                          /* the caller's limit: not taken */
        count++;
    }
out:
    free(toks);
    return count;
}

static int gd_fallback_url(const char *url, char *out, size_t n)
{
    static const char www[] = PG_WWW "/";
    const char *path;
    char id[16];
    if (!strncmp(url, www, sizeof www - 1))
        path = url + sizeof www - 2;                        /* keeps the '/' */
    else if (!strncmp(url, "http://www.gutenberg.org/", 25))
        path = url + 24;
    else
        return -1;
    int w;
    size_t idl = strncmp(path, "/ebooks/", 8) ? 0 : strspn(path + 8, "0123456789");
    if (idl > 0 && idl < sizeof id && !strncmp(path + 8 + idl, ".epub", 5)) {
        memcpy(id, path + 8, idl);
        id[idl] = 0;
        w = snprintf(out, n, PG_MIRROR "/cache/epub/%s/pg%s.epub", id, id);
    } else {
        w = snprintf(out, n, PG_MIRROR "%s", path);
    }
    if (w < 0 || (size_t)w >= n) {
        if (n)
            out[0] = 0;
        return -1;
    }
    return 0;
}

const fk_adapter_t fk_ad_gutenberg = {
    .id = "gutenberg",
    .search_urls = gd_search_urls,
    .browse_urls = gd_browse_urls,
    .parse = gd_parse,
    .fallback_url = gd_fallback_url,
};
