/* Host tests: kindling-fetch's JSON accessors and the JSON sources (Gutendex,
 * Wikisource, Wikipedia, Internet Archive) on saved fixture answers. Never
 * touches the network. */
#define _GNU_SOURCE
#include "adapter.h"
#include "fetch.h"
#include "json.h"
#include "result.h"
#include "url.h"
#include "test-harness.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef FIXTURES
#define FIXTURES "fixtures"
#endif

static jsmntok_t toks[FK_JSON_TOKENS];

static int parse_str(fk_json_t *j, const char *s)
{
    return fk_json_parse(j, s, strlen(s), toks, FK_JSON_TOKENS);
}

static void test_json_get_str(void)
{
    fk_json_t j;
    char out[64];
    const char *s = "{\"a\":{\"b\":\"x\xc3\xa9\\\"y\"},\"n\":3}";
    CHECK(parse_str(&j, s) == 0);
    int b = fk_json_path(&j, 0, "a.b");
    CHECK(b > 0 && fk_json_str(&j, b, out, sizeof out) == 0 && !strcmp(out, "x\xc3\xa9\"y"));
    int n = fk_json_get(&j, 0, "n");
    CHECK(fk_json_is(&j, n, JSMN_PRIMITIVE));
    CHECK(fk_json_str(&j, n, out, sizeof out) == 0 && !strcmp(out, "3"));
    CHECK(fk_json_get(&j, 0, "missing") == -1);
    CHECK(fk_json_path(&j, 0, "a.c") == -1);
    CHECK(fk_json_path(&j, 0, "n.x") == -1);       /* not an object */
    CHECK(fk_json_get(&j, 0, "b") == -1);          /* only the top level */
    /* too small a buffer: -1, never cut inside the é */
    CHECK(fk_json_str(&j, b, out, 3) == -1 && !strcmp(out, "x"));
    CHECK(fk_json_str(&j, fk_json_get(&j, 0, "a"), out, sizeof out) == -1); /* object */
    /* escapes */
    CHECK(parse_str(&j, "[\"a\\nb\\t\\/\\\\\\u00e9\\u0000\"]") == 0);
    CHECK(fk_json_str(&j, 1, out, sizeof out) == 0 && !strcmp(out, "a\nb\t/\\\xc3\xa9?"));
}

static void test_json_array_walk(void)
{
    fk_json_t j;
    char out[16];
    CHECK(parse_str(&j, "{\"results\":[{\"id\":1},{\"id\":2},{\"id\":3}],\"x\":[]}") == 0);
    int arr = fk_json_get(&j, 0, "results");
    CHECK(fk_json_is(&j, arr, JSMN_ARRAY) && j.t[arr].size == 3);
    int seen = 0, i = arr + 1;
    for (int k = 0; k < j.t[arr].size; k++, i = fk_json_next(&j, i)) {
        CHECK(fk_json_is(&j, i, JSMN_OBJECT));
        CHECK(fk_json_str(&j, fk_json_get(&j, i, "id"), out, sizeof out) == 0);
        CHECK(out[0] == '1' + k);
        seen++;
    }
    CHECK(seen == 3);
    CHECK(fk_json_get(&j, 0, "x") == i + 1);        /* walking ended on the next key */
    CHECK(fk_json_at(&j, arr, 2) > 0 && fk_json_at(&j, arr, 3) == -1);
    CHECK(fk_json_next(&j, 0) == j.n);
}

static void test_json_surrogates(void)
{
    fk_json_t j;
    char out[16];
    CHECK(parse_str(&j, "\"\\ud83d\\udcda\"") == 0);
    CHECK(fk_json_str(&j, 0, out, sizeof out) == 0 && !strcmp(out, "\xf0\x9f\x93\x9a"));
    CHECK(parse_str(&j, "\"\xf0\x9f\x93\x9a\"") == 0);   /* raw UTF-8 passes */
    CHECK(fk_json_str(&j, 0, out, sizeof out) == 0 && !strcmp(out, "\xf0\x9f\x93\x9a"));
    CHECK(parse_str(&j, "\"a\\ud83db\"") == 0);
    CHECK(fk_json_str(&j, 0, out, sizeof out) == 0 && !strcmp(out, "a?b"));
    CHECK(parse_str(&j, "\"\\ud83d\"") == 0);
    CHECK(fk_json_str(&j, 0, out, sizeof out) == 0 && !strcmp(out, "?"));
    CHECK(parse_str(&j, "\"\\udcda\\ud83d\\u0041\"") == 0);
    CHECK(fk_json_str(&j, 0, out, sizeof out) == 0 && !strcmp(out, "??A"));
}

static void nest(char *buf, int depth)
{
    memset(buf, '[', (size_t)depth);
    memset(buf + depth, ']', (size_t)depth);
    buf[2 * depth] = 0;
}

static void test_json_depth_limit(void)
{
    static char buf[2100];
    fk_json_t j;
    nest(buf, 1000);
    CHECK(parse_str(&j, buf) == -1);
    nest(buf, 33);
    CHECK(parse_str(&j, buf) == -1);
    nest(buf, 32);
    CHECK(parse_str(&j, buf) == 0);
    /* objects count too, keys don't */
    char obj[400] = "";
    for (int i = 0; i < 32; i++)
        strcat(obj, "{\"k\":");
    strcat(obj, "1");
    for (int i = 0; i < 32; i++)
        strcat(obj, "}");
    CHECK(parse_str(&j, obj) == 0);
    char deeper[420] = "[";
    strcat(deeper, obj);
    strcat(deeper, "]");
    CHECK(parse_str(&j, deeper) == -1);
}

static void test_json_truncated(void)
{
    fk_json_t j;
    CHECK(parse_str(&j, "{\"results\":[{\"id\":1},") == -1);
    CHECK(parse_str(&j, "") == -1);
    CHECK(parse_str(&j, "{\"a\" 1}") == -1);
    CHECK(parse_str(&j, "{a:1}") == -1);              /* strict: keys are strings */
    CHECK(parse_str(&j, "\"open") == -1);
    CHECK(fk_json_parse(&j, NULL, 3, toks, FK_JSON_TOKENS) == -1);
    /* 5000 elements: more than FK_JSON_TOKENS tokens */
    size_t sz = 5000 * 2 + 3;
    char *big = malloc(sz);
    CHECK(big != NULL);
    if (!big)
        return;
    size_t o = 0;
    big[o++] = '[';
    for (int i = 0; i < 5000; i++) {
        big[o++] = '1';
        big[o++] = i < 4999 ? ',' : ']';
    }
    big[o] = 0;
    CHECK(fk_json_parse(&j, big, o, toks, FK_JSON_TOKENS) == -1);
    /* a bigger caller array still stops at FK_JSON_TOKENS */
    jsmntok_t *more = malloc(6000 * sizeof *more);
    CHECK(more && fk_json_parse(&j, big, o, more, 6000) == -1);
    free(more);
    free(big);
}

/* ---- adapters ----------------------------------------------------------- */

typedef struct { fk_result_t r[64]; int n; } sink_t;

static int sink(void *ctx, const fk_result_t *r)
{
    sink_t *s = ctx;
    if (s->n >= 64)
        return -1;
    s->r[s->n++] = *r;
    return 0;
}

static char *slurp(const char *name, size_t *len)
{
    char path[512];
    snprintf(path, sizeof path, "%s/%s", FIXTURES, name);
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "missing fixture %s\n", path);
        return NULL;
    }
    fseek(f, 0, SEEK_END);
    long l = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *b = malloc((size_t)l + 1);
    if (b && fread(b, 1, (size_t)l, f) != (size_t)l) {
        free(b);
        b = NULL;
    }
    fclose(f);
    if (b) {
        b[l] = 0;
        *len = (size_t)l;
    }
    return b;
}

static const char en_es[][3] = {"en", "es"};
static const char only_es[][3] = {"es"};
static const char only_fr[][3] = {"fr"};

static int run_parse(const fk_adapter_t *a, const char *url, const char *fixture,
                     const fk_langs_t *l, sink_t *s)
{
    size_t len = 0;
    char *b = slurp(fixture, &len);
    memset(s, 0, sizeof *s);
    if (!b)
        return -2;
    int n = a->parse(url, b, len, l, sink, s);
    free(b);
    return n;
}

static int run_parse_str(const fk_adapter_t *a, const char *url, const char *body,
                         const fk_langs_t *l, sink_t *s)
{
    memset(s, 0, sizeof *s);
    return a->parse(url, body, strlen(body), l, sink, s);
}


static void test_gutendex_search_url(void)
{
    char urls[2][FK_URL_MAX];
    fk_langs_t l = {en_es, 2};
    CHECK(fk_ad_gutenberg.search_urls("jane austen", &l, urls, 2) == 1);
    CHECK(!strcmp(urls[0], "https://gutendex.com/books/?search=jane%20austen&languages=en,es"));
    CHECK(fk_ad_gutenberg.browse_urls("popular", 1, &l, urls, 2) == 1);
    CHECK(!strcmp(urls[0], "https://gutendex.com/books/?languages=en,es&sort=popular"));
    CHECK(fk_ad_gutenberg.browse_urls("popular", 3, &l, urls, 2) == 1);
    CHECK(!strcmp(urls[0], "https://gutendex.com/books/?languages=en,es&sort=popular&page=3"));
    CHECK(fk_ad_gutenberg.browse_urls("new", 1, &l, urls, 2) == 0);
    /* the owner's words are encoded, never passed raw */
    CHECK(fk_ad_gutenberg.search_urls("a&languages=fr#x", &l, urls, 2) == 1);
    CHECK(strstr(urls[0], "search=a%26languages%3Dfr%23x&languages=en,es") != NULL);
}

static void test_gutendex_parse(void)
{
    sink_t s;
    fk_langs_t l = {en_es, 2};
    int n = run_parse(&fk_ad_gutenberg, "https://gutendex.com/books/?search=jane%20austen", "gutendex-austen.json", &l, &s);
    CHECK(n >= 3 && n == s.n);
    for (int i = 0; i < s.n; i++) {
        const fk_result_t *r = &s.r[i];
        CHECK(!strcmp(r->source, "gutenberg") && !strcmp(r->format, "epub"));
        CHECK(!strstr(r->url, "images") || strstr(r->url, ".noimages") == r->url + strlen(r->url) - 9);
        CHECK(!strcmp(r->lang, "en") || !strcmp(r->lang, "es"));
        CHECK(r->id[0] && strspn(r->id, "0123456789") == strlen(r->id));
        CHECK(r->title[0] != 0);
    }
    /* Live answers list only /ebooks/<id>.epub3.images: the cache no-images file */
    CHECK(n == 4 && !strcmp(s.r[0].id, "1342") && !strcmp(s.r[0].author, "Austen, Jane"));
    CHECK(n == 4 && !strcmp(s.r[0].url, "https://www.gutenberg.org/cache/epub/1342/pg1342.epub"));
    CHECK(strstr(s.r[0].summary, "Elizabeth Bennet") != NULL && strlen(s.r[0].summary) < 320);
    /* 19839 has no EPUB: skipped; the answer's order is kept */
    CHECK(n == 4 && !strcmp(s.r[1].id, "161") && !strcmp(s.r[2].id, "105") && !strcmp(s.r[3].id, "22536"));
    CHECK(n == 4 && !strcmp(s.r[3].author, "Austen-Leigh, William"));
    /* several EPUB links (older Gutendex answers): no-images first, then
     * /ebooks/<id>.epub, then a name without "images"; no author; \u escapes */
    static const char multi[] =
        "{\"results\":["
        "{\"id\":7,\"title\":\"A\",\"authors\":[],\"summaries\":[\"x \\u2014 \\ud83d\\udcda\"],\"languages\":[\"en\"],"
        "\"formats\":{\"application/epub+zip\":\"https://www.gutenberg.org/ebooks/7.epub.images\","
        "\"application/epub+zip\":\"https://www.gutenberg.org/ebooks/7.epub.noimages\"}},"
        "{\"id\":8,\"title\":\"B\",\"languages\":[\"en\"],"
        "\"formats\":{\"application/epub+zip\":\"https://www.gutenberg.org/files/8/8-x.epub\","
        "\"application/epub+zip\":\"https://www.gutenberg.org/ebooks/8.epub\"}},"
        "{\"id\":9,\"title\":\"C\",\"languages\":[\"en\"],"
        "\"formats\":{\"application/epub+zip\":\"https://www.gutenberg.org/files/9/9-images.epub\","
        "\"application/epub+zip\":\"https://www.gutenberg.org/files/9/9-0.epub\"}}]}";
    n = run_parse_str(&fk_ad_gutenberg, "u", multi, &l, &s);
    CHECK(n == 3 && !strcmp(s.r[0].url, "https://www.gutenberg.org/ebooks/7.epub.noimages"));
    CHECK(n == 3 && !strcmp(s.r[0].author, "") && !strcmp(s.r[0].summary, "x \xe2\x80\x94 \xf0\x9f\x93\x9a"));
    CHECK(n == 3 && !strcmp(s.r[1].url, "https://www.gutenberg.org/ebooks/8.epub"));
    CHECK(n == 3 && !strcmp(s.r[2].url, "https://www.gutenberg.org/files/9/9-0.epub"));
    /* browse answer */
    n = run_parse(&fk_ad_gutenberg, "https://gutendex.com/books/?sort=popular", "gutendex-popular.json", &l, &s);
    CHECK(n == 3 && !strcmp(s.r[0].id, "84") && !strcmp(s.r[2].lang, "es"));
}

static void test_gutendex_lang_filter(void)
{
    sink_t s;
    fk_langs_t l = {only_es, 1};
    int n = run_parse(&fk_ad_gutenberg, "u", "gutendex-austen.json", &l, &s);
    CHECK(n >= 0 && n == s.n);
    for (int i = 0; i < s.n; i++)
        CHECK(!strcmp(s.r[i].lang, "es"));
    n = run_parse(&fk_ad_gutenberg, "u", "gutendex-popular.json", &l, &s);
    CHECK(n == 1 && !strcmp(s.r[0].id, "2000") && !strcmp(s.r[0].lang, "es"));
    CHECK(n == 1 && !strcmp(s.r[0].title, "Don Quijote"));
    fk_langs_t f = {only_fr, 1};
    n = run_parse(&fk_ad_gutenberg, "u", "gutendex-popular.json", &f, &s);
    CHECK(n == 1 && !strcmp(s.r[0].id, "17489") && !strcmp(s.r[0].title, "Les mis\xc3\xa9rables Tome I"));
}

static void test_gutendex_garbage(void)
{
    sink_t s;
    fk_langs_t l = {en_es, 2};
    static const char *const bad[] = {
        "{\"results\": 5}", "[]", "\"\"", "", "{}", "null",
        "{\"results\":[5,\"x\",{\"id\":\"../1\"},{\"id\":1,\"formats\":7},{\"id\":2,\"title\":[1]}]}",
        "{\"results\":[{\"id\":1,\"title\":\"T\",\"formats\":{\"application/epub+zip\":\"javascript:x\"}}]}",
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        int n = run_parse_str(&fk_ad_gutenberg, "u", bad[i], &l, &s);
        CHECK(n == -1 || n == 0);
        CHECK(s.n == 0);
    }
    /* the fixture cut in half */
    size_t len = 0;
    char *b = slurp("gutendex-austen.json", &len);
    CHECK(b != NULL);
    if (b) {
        memset(&s, 0, sizeof s);
        CHECK(fk_ad_gutenberg.parse("u", b, len / 2, &l, sink, &s) == -1 && s.n == 0);
        free(b);
    }
    /* emit says stop: parsing stops */
    memset(&s, 0, sizeof s);
    s.n = 63;
    b = slurp("gutendex-austen.json", &len);
    if (b) {
        CHECK(fk_ad_gutenberg.parse("u", b, len, &l, sink, &s) == 1 && s.n == 64);
        free(b);
    }
}

static void test_gutenberg_fallback(void)
{
    char out[FK_URL_MAX];
    CHECK(fk_ad_gutenberg.fallback_url("https://www.gutenberg.org/cache/epub/1342/pg1342.epub", out, sizeof out) == 0);
    CHECK(!strcmp(out, "https://gutenberg.pglaf.org/cache/epub/1342/pg1342.epub"));
    /* the mirror has no /ebooks/ paths (404 on 2026-12-02): map to the cache */
    CHECK(fk_ad_gutenberg.fallback_url("https://www.gutenberg.org/ebooks/105.epub.noimages", out, sizeof out) == 0);
    CHECK(!strcmp(out, "https://gutenberg.pglaf.org/cache/epub/105/pg105.epub"));
    CHECK(fk_ad_gutenberg.fallback_url("https://example.org/cache/epub/1342/pg1342.epub", out, sizeof out) == -1);
    CHECK(fk_ad_gutenberg.fallback_url("https://www.gutenberg.org.evil.example/x", out, sizeof out) == -1);
    CHECK(fk_ad_gutenberg.fallback_url("https://gutenberg.pglaf.org/cache/epub/1/pg1.epub", out, sizeof out) == -1);
    CHECK(fk_ad_gutenberg.fallback_url("https://www.gutenberg.org/e", out, sizeof out) == 0);
    CHECK(fk_ad_gutenberg.fallback_url("https://www.gutenberg.org/cache/epub/1342/pg1342.epub", out, 20) == -1);
}

static void test_wikisource_urls(void)
{
    char urls[4][FK_URL_MAX], host[64];
    fk_langs_t l = {en_es, 2};
    CHECK(fk_ad_wikisource.search_urls("pride prejudice", &l, urls, 4) == 2);
    CHECK(fk_url_host(urls[0], host, sizeof host) == 0 && !strcmp(host, "en.wikisource.org"));
    CHECK(fk_url_host(urls[1], host, sizeof host) == 0 && !strcmp(host, "es.wikisource.org"));
    CHECK(!strcmp(urls[0], "https://en.wikisource.org/w/api.php?action=query&list=search"
                           "&srsearch=pride%20prejudice%20incategory%3AReady_for_export"
                           "&srnamespace=0&srlimit=20&format=json&srprop=snippet"));
    CHECK(strstr(urls[1], "incategory%3ATextos_validados") != NULL);
    CHECK(fk_ad_wikisource.search_urls("q", &l, urls, 1) == 1);     /* max respected */
    fk_langs_t f = {only_fr, 1};
    CHECK(fk_ad_wikisource.search_urls("hugo", &f, urls, 4) == 1);
    CHECK(fk_url_host(urls[0], host, sizeof host) == 0 && !strcmp(host, "fr.wikisource.org"));
    CHECK(strstr(urls[0], "incategory") == NULL);
    /* Wikipedia: same API, 10 results, no category */
    CHECK(fk_ad_wikipedia.search_urls("don quijote", &l, urls, 4) == 2);
    CHECK(!strcmp(urls[1], "https://es.wikipedia.org/w/api.php?action=query&list=search"
                           "&srsearch=don%20quijote&srnamespace=0&srlimit=10&format=json&srprop=snippet"));
    CHECK(strstr(urls[0], "incategory") == NULL);
}

static void test_wikisource_parse(void)
{
    sink_t s;
    fk_langs_t l = {en_es, 2};
    static const char pre[] = "https://ws-export.wmcloud.org/?format=epub-3&lang=es&page=";
    int n = run_parse(&fk_ad_wikisource, "https://es.wikisource.org/w/api.php?action=query",
                      "wikisource-es.json", &l, &s);
    CHECK(n == 3 && n == s.n);
    for (int i = 0; i < s.n; i++) {
        CHECK(!strcmp(s.r[i].lang, "es") && !strcmp(s.r[i].source, "wikisource"));
        CHECK(!strcmp(s.r[i].format, "epub") && !strcmp(s.r[i].author, ""));
        CHECK(!strncmp(s.r[i].url, pre, sizeof pre - 1));
        CHECK(!strchr(s.r[i].url + sizeof pre - 1, ' ') && !strstr(s.r[i].summary, "<span"));
    }
    CHECK(n == 3 && !strcmp(s.r[0].title, "Semblanza de Casanova"));
    CHECK(n == 3 && !strcmp(s.r[0].url, "https://ws-export.wmcloud.org/?format=epub-3&lang=es&page=Semblanza_de_Casanova"));
    CHECK(n == 3 && !strcmp(s.r[0].id, "es:Semblanza de Casanova"));
    CHECK(n == 3 && strstr(s.r[0].summary, "P\xc3\xa9rez Gald\xc3\xb3s") != NULL);
    CHECK(n == 3 && !strcmp(s.r[1].url, "https://ws-export.wmcloud.org/?format=epub-3&lang=es&page="
                                        "Mis_contempor%C3%A1neos%3A_Semblanzas_varias"));
    /* en: entities decoded, &#039; included */
    n = run_parse(&fk_ad_wikisource, "https://en.wikisource.org/w/api.php", "wikisource-en.json", &l, &s);
    CHECK(n == 4 && !strcmp(s.r[0].lang, "en") && !strcmp(s.r[2].title, "Emma (Austen)"));
    CHECK(n == 4 && strstr(s.r[1].summary, "\"SENSE AND SENSIBILITY,\"") != NULL);
    CHECK(n == 4 && strstr(s.r[3].summary, "biographer's") != NULL && !strchr(s.r[3].summary, '&'));
    /* a site whose language isn't wanted: nothing */
    fk_langs_t e = {only_es, 1};
    n = run_parse(&fk_ad_wikisource, "https://en.wikisource.org/w/api.php", "wikisource-en.json", &e, &s);
    CHECK(n == 0 && s.n == 0);
    /* chapters (subpages) dropped */
    n = run_parse_str(&fk_ad_wikisource, "https://es.wikisource.org/w/api.php",
                      "{\"query\":{\"search\":[{\"title\":\"Marianela/XXII\",\"snippet\":\"\"},"
                      "{\"title\":\"Marianela\",\"snippet\":\"a &lt;b&gt; &#x41;&#233;\"}]}}", &l, &s);
    CHECK(n == 1 && !strcmp(s.r[0].title, "Marianela") && !strcmp(s.r[0].summary, "a <b> A?"));
}

static void test_wikipedia_parse(void)
{
    sink_t s;
    fk_langs_t l = {en_es, 2};
    int n = run_parse(&fk_ad_wikipedia, "https://es.wikipedia.org/w/api.php?action=query",
                      "wikipedia-es.json", &l, &s);
    CHECK(n == 5 && n == s.n);
    for (int i = 0; i < s.n; i++) {
        const fk_result_t *r = &s.r[i];
        CHECK(!strcmp(r->format, "pdf") && !strcmp(r->author, "Wikipedia"));
        CHECK(!strcmp(r->source, "wikipedia") && !strcmp(r->lang, "es"));
        CHECK(strlen(r->url) > 10 && !strcmp(r->url + strlen(r->url) - 10, "/a4/mobile"));
        CHECK(!strncmp(r->url, "https://es.wikipedia.org/api/rest_v1/page/pdf/", 46));
        CHECK(!strstr(r->summary, "<span") && !strncmp(r->id, "es:", 3));
    }
    CHECK(n == 5 && !strcmp(s.r[0].url, "https://es.wikipedia.org/api/rest_v1/page/pdf/Don_Quijote_de_la_Mancha/a4/mobile"));
    CHECK(n == 5 && !strncmp(s.r[0].summary, "Don Quijote de la Mancha", 24));
    CHECK(n == 5 && !strcmp(s.r[2].url, "https://es.wikipedia.org/api/rest_v1/page/pdf/Don_Quijote_%28ballet%29/a4/mobile"));
    /* a slash in an article title stays inside the path segment */
    n = run_parse_str(&fk_ad_wikipedia, "https://es.wikipedia.org/w/api.php",
                      "{\"query\":{\"search\":[{\"title\":\"AC/DC\",\"snippet\":\"x\"}]}}", &l, &s);
    CHECK(n == 1 && strstr(s.r[0].url, "/pdf/AC%2FDC/a4/mobile") != NULL);
}

static void test_mediawiki_garbage(void)
{
    sink_t s;
    fk_langs_t l = {en_es, 2};
    static const char *const bad[] = {
        "{\"query\":{}}", "{\"error\":{\"code\":\"x\"}}", "{\"query\":{\"search\":{}}}", "[]", "",
        "{\"query\":{\"search\":[1,{\"title\":5},{\"title\":\"\"},{\"snippet\":\"x\"}]}}",
        "{\"query\":{\"search\":[{\"title\":\"T\"",
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        int n = run_parse_str(&fk_ad_wikisource, "https://en.wikisource.org/w/api.php", bad[i], &l, &s);
        CHECK((n == 0 || n == -1) && s.n == 0);
        n = run_parse_str(&fk_ad_wikipedia, "https://es.wikipedia.org/w/api.php", bad[i], &l, &s);
        CHECK((n == 0 || n == -1) && s.n == 0);
    }
    /* a URL we can't place in a language */
    CHECK(run_parse(&fk_ad_wikipedia, "file:///x", "wikipedia-es.json", &l, &s) == 0 && s.n == 0);
}

/* Percent-decoding for checks ('+' is not a space here). */
static void url_decode(const char *s, char *out, size_t n)
{
    size_t o = 0;
    while (*s && o + 1 < n) {
        unsigned v;
        if (*s == '%' && sscanf(s + 1, "%2x", &v) == 1) {
            out[o++] = (char)v;
            s += 3;
        } else {
            out[o++] = *s++;
        }
    }
    out[o] = 0;
}

static void test_archive_url(void)
{
    char urls[2][FK_URL_MAX], q[FK_URL_MAX];
    fk_langs_t l = {only_es, 1};
    CHECK(fk_ad_archive.search_urls("don (quijote)", &l, urls, 2) == 1);
    CHECK(!strncmp(urls[0], "https://archive.org/advancedsearch.php?q=", 41));
    CHECK(strstr(urls[0], "&fl[]=identifier&fl[]=title&fl[]=creator&fl[]=language&fl[]=description"
                          "&rows=20&output=json") != NULL);
    url_decode(urls[0], q, sizeof q);
    CHECK(strstr(q, "title:(don quijote)") != NULL && strstr(q, "creator:(don quijote)") != NULL);
    CHECK(strstr(q, "NOT lending___status:*") != NULL);
    CHECK(strstr(q, "licenseurl:*publicdomain*") != NULL && strstr(q, "format:EPUB") != NULL);
    CHECK(strstr(q, "language:(spa OR Spanish)") != NULL);
    /* nothing of the query leaks outside the q= value */
    CHECK(!strchr(urls[0] + 41, ' ') && strstr(urls[0], "%28title%3A%28don%20quijote%29") != NULL);
    /* Lucene specials gone; several languages joined */
    fk_langs_t l2 = {en_es, 2};
    CHECK(fk_ad_archive.search_urls("a+b -c && d || !e {f} [g] ^\"h\"~ *? x:y\\z/w", &l2, urls, 2) == 1);
    url_decode(urls[0], q, sizeof q);
    CHECK(strstr(q, "title:(a b c d e f g h x y z w)") != NULL);
    CHECK(strstr(q, "language:(eng OR English OR spa OR Spanish)") != NULL);
    fk_langs_t f = {only_fr, 1};
    CHECK(fk_ad_archive.search_urls("hugo", &f, urls, 2) == 1);
    url_decode(urls[0], q, sizeof q);
    CHECK(strstr(q, "language:(fre OR fra OR French)") != NULL);
    /* only specials: nothing to ask */
    CHECK(fk_ad_archive.search_urls(" ()*: ", &l, urls, 2) == 0);
    CHECK(fk_ad_archive.search_urls("x", &l, urls, 0) == 0);
}

static void test_archive_parse(void)
{
    sink_t s;
    fk_langs_t l = {en_es, 2};
    int n = run_parse(&fk_ad_archive, "https://archive.org/advancedsearch.php", "archive-search.json", &l, &s);
    CHECK(n == 5 && n == s.n);
    for (int i = 0; i < s.n; i++) {
        const fk_result_t *r = &s.r[i];
        char want[FK_URL_MAX];
        snprintf(want, sizeof want, "kf:archive:%s", r->id);
        CHECK(!strcmp(r->url, want) && !strcmp(r->source, "archive") && !strcmp(r->format, "epub"));
        CHECK(!strcmp(r->lang, "en") || !strcmp(r->lang, ""));
        CHECK(r->title[0] && r->author[0]);
    }
    CHECK(n == 5 && !strcmp(s.r[0].id, "maryshelleyfrankenstein2") && !strcmp(s.r[0].lang, "en"));
    CHECK(n == 5 && !strcmp(s.r[0].author, "Mary Wollstonecraft Shelley"));
    /* "english-handwritten": unknown language, kept without a tag */
    CHECK(n == 5 && !strcmp(s.r[1].lang, ""));
    /* a description array: its first entry */
    CHECK(n == 5 && !strncmp(s.r[2].summary, "[Mary Shelley], Frankenstein", 28));
    /* a creator array: its first entry */
    CHECK(n == 5 && !strcmp(s.r[4].id, "FrankensteinTheModernPrometheus"));
    CHECK(n == 5 && !strcmp(s.r[4].author, "Mary Wollstonecraft Godwin Shelley"));
    /* es answer: lang mapped back from "spa"; filtered out for en */
    n = run_parse(&fk_ad_archive, "u", "archive-search-es.json", &l, &s);
    CHECK(n == 3 && !strcmp(s.r[0].lang, "es") && !strcmp(s.r[0].url, "kf:archive:quijote1908tomo2"));
    CHECK(n == 3 && !strcmp(s.r[0].author, "Cervantes Saavedra, Miguel de"));
    static const char en[][3] = {"en"};
    fk_langs_t le = {en, 1};
    n = run_parse(&fk_ad_archive, "u", "archive-search-es.json", &le, &s);
    CHECK(n == 0 && s.n == 0);
    /* garbage */
    static const char *const bad[] = {
        "{}", "[]", "{\"response\":{\"docs\":5}}", "{\"response\":{\"docs\":[",
        "{\"response\":{\"docs\":[1,{\"identifier\":\"../x\",\"title\":\"T\"},"
        "{\"identifier\":\"a b\",\"title\":\"T\"},{\"identifier\":\"ok\"},{\"identifier\":[],\"title\":\"T\"}]}}",
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        n = run_parse_str(&fk_ad_archive, "u", bad[i], &l, &s);
        CHECK((n == 0 || n == -1) && s.n == 0);
    }
    /* HTML in a description is flattened */
    n = run_parse_str(&fk_ad_archive, "u", "{\"response\":{\"docs\":[{\"identifier\":\"x1\",\"title\":\"T\","
                      "\"description\":\"<p>A &amp; B</p><br/>C\",\"language\":\"Spanish\"}]}}", &l, &s);
    CHECK(n == 1 && !strcmp(s.r[0].summary, "A & BC") && !strcmp(s.r[0].lang, "es") && !strcmp(s.r[0].author, ""));
}

static void test_archive_resolve(void)
{
    char out[FK_URL_MAX];
    size_t len = 0;
    CHECK(fk_ad_archive.resolve_url("quijote1908tomo2", out, sizeof out) == 0);
    CHECK(!strcmp(out, "https://archive.org/metadata/quijote1908tomo2"));
    CHECK(fk_ad_archive.resolve_url("../etc", out, sizeof out) == -1);
    CHECK(fk_ad_archive.resolve_url("a/b", out, sizeof out) == -1);
    CHECK(fk_ad_archive.resolve_url("", out, sizeof out) == -1);
    char *b = slurp("archive-metadata.json", &len);
    CHECK(b != NULL);
    if (b) {
        CHECK(fk_ad_archive.resolve_parse(b, len, out, sizeof out) == 0);
        CHECK(!strcmp(out, "https://archive.org/download/quijote1908tomo2/quijote1908tomo2.epub"));
        CHECK(fk_ad_archive.resolve_parse(b, len, out, 30) == -1);
        free(b);
    }
    b = slurp("archive-metadata-lcp.json", &len);
    CHECK(b != NULL);
    if (b) {
        CHECK(fk_ad_archive.resolve_parse(b, len, out, sizeof out) == -1);
        free(b);
    }
    /* several EPUBs: the smallest; a sub-directory keeps its '/' */
    static const char multi[] =
        "{\"files\":[{\"name\":\"big.epub\",\"size\":\"900\"},{\"name\":\"sub dir/small \\u00e9.EPUB\",\"size\":\"10\"},"
        "{\"name\":\"x.epub.pdf\",\"size\":\"1\"},{\"name\":\"../evil.epub\",\"size\":\"1\"}],"
        "\"metadata\":{\"identifier\":\"item-1\"}}";
    CHECK(fk_ad_archive.resolve_parse(multi, sizeof multi - 1, out, sizeof out) == 0);
    CHECK(!strcmp(out, "https://archive.org/download/item-1/sub%20dir/small%20%C3%A9.EPUB"));
    static const char *const bad[] = {
        "{\"files\":[{\"name\":\"a.epub\"}]}",                                  /* no identifier */
        "{\"files\":[{\"name\":\"a.epub\"}],\"metadata\":{\"identifier\":\"a/../b\"}}",
        "{\"files\":{},\"metadata\":{\"identifier\":\"a\"}}", "{\"result\":[]}", "", "[",
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++)
        CHECK(fk_ad_archive.resolve_parse(bad[i], strlen(bad[i]), out, sizeof out) == -1);
}

int main(void)
{
    RUN(test_json_get_str);
    RUN(test_json_array_walk);
    RUN(test_json_surrogates);
    RUN(test_json_depth_limit);
    RUN(test_json_truncated);
    RUN(test_gutendex_search_url);
    RUN(test_gutendex_parse);
    RUN(test_gutendex_lang_filter);
    RUN(test_gutendex_garbage);
    RUN(test_gutenberg_fallback);
    RUN(test_wikisource_urls);
    RUN(test_wikisource_parse);
    RUN(test_wikipedia_parse);
    RUN(test_mediawiki_garbage);
    RUN(test_archive_url);
    RUN(test_archive_parse);
    RUN(test_archive_resolve);
    return TEST_SUMMARY("test_json");
}
