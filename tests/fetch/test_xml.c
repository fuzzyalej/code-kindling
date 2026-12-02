/* Host tests: kindling-fetch's XML wrapper and the XML/HTML sources
 * (Standard Ebooks, unglue.it, arXiv, Elejandría) on saved fixtures.
 * Never touches the network. */
#define _GNU_SOURCE
#include "adapter.h"
#include "fetch.h"
#include "result.h"
#include "xml.h"
#include "test-harness.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* ---- XML wrapper ---- */

typedef struct {
    char names[16][32];
    int depths[16];
    int nstart, nend;
    char text[256];
} ev_t;

static void ev_start(void *ctx, const char *name, const char **attrs, int depth)
{
    ev_t *e = ctx;
    (void)attrs;
    if (e->nstart < 16) {
        snprintf(e->names[e->nstart], sizeof e->names[0], "%s", name);
        e->depths[e->nstart] = depth;
    }
    e->nstart++;
}

static void ev_end(void *ctx, const char *name, int depth)
{
    ev_t *e = ctx;
    (void)name;
    (void)depth;
    e->nend++;
}

static void ev_text(void *ctx, const char *s, int len)
{
    ev_t *e = ctx;
    size_t have = strlen(e->text);
    if (have + (size_t)len < sizeof e->text) {
        memcpy(e->text + have, s, (size_t)len);
        e->text[have + (size_t)len] = 0;
    }
}

static int parse_str(const char *doc, ev_t *e)
{
    memset(e, 0, sizeof *e);
    fk_xml_cb_t cb = {ev_start, ev_end, ev_text, e};
    return fk_xml_parse(doc, strlen(doc), &cb);
}

static void test_xml_events(void)
{
    ev_t e;
    CHECK(parse_str("<feed xmlns=\"http://www.w3.org/2005/Atom\"><entry><title>A &amp; B</title>"
                    "</entry></feed>", &e) == 0);
    CHECK_EQ_INT(e.nstart, 3);
    CHECK_EQ_INT(e.nend, 3);
    CHECK(!strcmp(e.names[0], "feed") && !strcmp(e.names[1], "entry") && !strcmp(e.names[2], "title"));
    CHECK(e.depths[0] == 1 && e.depths[1] == 2 && e.depths[2] == 3);
    CHECK(!strcmp(e.text, "A & B"));
    /* prefixed names arrive as the local part */
    CHECK(parse_str("<a:feed xmlns:a=\"http://www.w3.org/2005/Atom\" xmlns:dc=\"http://purl.org/dc/terms/\">"
                    "<dc:language>en</dc:language></a:feed>", &e) == 0);
    CHECK(!strcmp(e.names[0], "feed") && !strcmp(e.names[1], "language") && !strcmp(e.text, "en"));
    /* NULL callbacks are fine */
    fk_xml_cb_t none = {NULL, NULL, NULL, NULL};
    CHECK(fk_xml_parse("<a><b/></a>", 11, &none) == 0);
}

static void test_xml_rejects_doctype(void)
{
    ev_t e;
    const char *laughs =
        "<?xml version=\"1.0\"?>\n<!DOCTYPE lolz [\n<!ENTITY lol \"lol\">\n"
        "<!ENTITY lol2 \"&lol;&lol;&lol;&lol;&lol;&lol;&lol;&lol;&lol;&lol;\">\n"
        "<!ENTITY lol3 \"&lol2;&lol2;&lol2;&lol2;&lol2;&lol2;&lol2;&lol2;&lol2;&lol2;\">\n"
        "<!ENTITY lol4 \"&lol3;&lol3;&lol3;&lol3;&lol3;&lol3;&lol3;&lol3;&lol3;&lol3;\">\n"
        "]>\n<lolz>&lol4;</lolz>";
    CHECK(parse_str(laughs, &e) == -1);
    CHECK(strstr(e.text, "lol") == NULL);
    CHECK(parse_str("<!DOCTYPE x SYSTEM \"file:///etc/passwd\"><x>&e;</x>", &e) == -1);
    CHECK(e.text[0] == 0 && e.nstart == 0);
    CHECK(parse_str("<!DOCTYPE x [<!ENTITY e SYSTEM \"file:///etc/passwd\">]><x>&e;</x>", &e) == -1);
    CHECK(e.text[0] == 0);
    CHECK(parse_str("<!DOCTYPE html><html><body>hi</body></html>", &e) == -1);
    CHECK(e.nstart == 0);
}

static void test_xml_depth(void)
{
    char doc[1024] = "";
    ev_t e;
    for (int i = 0; i < 40; i++)
        strcat(doc, "<a>");
    for (int i = 0; i < 40; i++)
        strcat(doc, "</a>");
    CHECK(parse_str(doc, &e) == -1);
    doc[0] = 0;
    for (int i = 0; i < 32; i++)
        strcat(doc, "<a>");
    for (int i = 0; i < 32; i++)
        strcat(doc, "</a>");
    CHECK(parse_str(doc, &e) == 0);
}

static void test_xml_malformed(void)
{
    ev_t e;
    CHECK(parse_str("<a><b></a>", &e) == -1);
    CHECK(parse_str("<a>", &e) == -1);
    CHECK(parse_str("", &e) == -1);
    CHECK(fk_xml_parse("<a/>", (size_t)FK_XML_MAX + 1, &(fk_xml_cb_t){0}) == -1);
}


/* ---- adapters: helpers ---- */

#define MAXR 32
typedef struct {
    fk_result_t r[MAXR];
    int n;
} col_t;

static int collect(void *ctx, const fk_result_t *r)
{
    col_t *c = ctx;
    if (c->n >= MAXR)
        return -1;
    c->r[c->n++] = *r;
    return 0;
}

static char *slurp(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "missing fixture %s\n", path);
        *len = 0;
        return NULL;
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *b = malloc((size_t)n + 1);
    *len = fread(b, 1, (size_t)n, f);
    b[*len] = 0;
    fclose(f);
    return b;
}

static const char en_es[2][3] = {"en", "es"};
static const char only_en[1][3] = {"en"};
static const char only_es[1][3] = {"es"};
static const fk_langs_t L_ENES = {en_es, 2};
static const fk_langs_t L_EN = {only_en, 1};
static const fk_langs_t L_ES = {only_es, 1};

static int run_parse(const fk_adapter_t *ad, const char *url, const char *path, const fk_langs_t *l, col_t *c)
{
    size_t len;
    char *b = slurp(path, &len);
    memset(c, 0, sizeof *c);
    int n = b ? ad->parse(url, b, len, l, collect, c) : -2;
    free(b);
    return n;
}

static int has_ws_run(const char *s)
{
    return strstr(s, "  ") || strchr(s, '\n') || strchr(s, '\t') || (s[0] == ' ');
}

/* ---- Atom / OPDS ---- */

#define SE_FEED "https://standardebooks.org/feeds/atom/new-releases"

static void test_se_parse(void)
{
    col_t c;
    int n = run_parse(&fk_ad_standardebooks, SE_FEED, "fixtures/standardebooks-new.xml", &L_ENES, &c);
    CHECK(n >= 3 && n == c.n);
    for (int i = 0; i < c.n; i++) {
        fk_result_t *r = &c.r[i];
        CHECK(!strcmp(r->source, "standardebooks"));
        CHECK(!strcmp(r->format, "epub"));
        CHECK(!strncmp(r->url, "https://standardebooks.org/", 27));
        CHECK(!strstr(r->url, "kepub") && !strstr(r->url, "azw3") && !strstr(r->url, "_advanced"));
        CHECK(!strcmp(r->lang, "en"));
        CHECK(r->title[0] && r->author[0] && r->id[0] && r->summary[0]);
        CHECK(!strchr(r->summary, '<'));
    }
    CHECK(!strcmp(c.r[0].title, "The Italian") && !strcmp(c.r[0].author, "Ann Radcliffe"));
    CHECK(!strcmp(c.r[0].url, "https://standardebooks.org/ebooks/ann-radcliffe/the-italian/downloads/"
                              "ann-radcliffe_the-italian.epub?source=feed"));
    CHECK(!strcmp(c.r[0].id, "ann-radcliffe/the-italian"));
    CHECK(!strcmp(c.r[0].summary, "The union of two young lovers is threatened by a scheming monk."));
    /* an owner who reads only Spanish gets nothing from an English-only feed */
    CHECK(run_parse(&fk_ad_standardebooks, SE_FEED, "fixtures/standardebooks-new.xml", &L_ES, &c) == 0);
}

static void test_se_no_search(void)
{
    char u[4][FK_URL_MAX];
    CHECK(fk_ad_standardebooks.search_urls == NULL);
    CHECK(fk_ad_standardebooks.browse_urls("new", 1, &L_ENES, u, 4) == 1 && !strcmp(u[0], SE_FEED));
    CHECK(fk_ad_standardebooks.browse_urls("new", 2, &L_ENES, u, 4) == 0);   /* one page only */
    CHECK(fk_ad_standardebooks.browse_urls("all", 1, &L_ENES, u, 4) == 0);   /* never the full feed */
    CHECK(fk_ad_standardebooks.browse_urls("new", 1, &L_ES, u, 4) == 0);
}

static void test_unglueit_parse(void)
{
    char u[4][FK_URL_MAX];
    CHECK(fk_ad_unglueit.search_urls == NULL);
    CHECK(fk_ad_unglueit.browse_urls("free", 1, &L_ENES, u, 4) == 1 &&
          !strcmp(u[0], "https://unglue.it/api/opds/epub/?order_by=popular"));
    CHECK(fk_ad_unglueit.browse_urls("free", 3, &L_ENES, u, 4) == 1 &&
          !strcmp(u[0], "https://unglue.it/api/opds/epub/?order_by=popular&page=2"));
    CHECK(fk_ad_unglueit.browse_urls("bogus", 1, &L_ENES, u, 4) == 0);
    col_t c;
    int n = run_parse(&fk_ad_unglueit, u[0], "fixtures/unglueit-free.xml", &L_ENES, &c);
    CHECK(n >= 3 && n == c.n);
    for (int i = 0; i < c.n; i++) {
        fk_result_t *r = &c.r[i];
        CHECK(!strcmp(r->source, "unglueit"));
        CHECK(!strcmp(r->format, "epub") || !strcmp(r->format, "pdf"));
        CHECK(r->author[0] && r->title[0] && !has_ws_run(r->title) && !has_ws_run(r->author));
        CHECK(!strncmp(r->url, "https://unglue.it/download_ebook/", 33));
        CHECK(r->lang[0] == 0 || strlen(r->lang) == 2);
        CHECK(r->id[0] && !strchr(r->id, '/'));
    }
    CHECK(!strcmp(c.r[0].title, "So You Want to Be a Librarian") && !strcmp(c.r[0].lang, "en"));
}

static void test_arxiv_parse(void)
{
    char u[4][FK_URL_MAX];
    CHECK(fk_ad_arxiv.browse_urls == NULL);
    CHECK(fk_ad_arxiv.search_urls("entropy", &L_ES, u, 4) == 1);
    CHECK(!strcmp(u[0], "https://export.arxiv.org/api/query?search_query=all:entropy&start=0&max_results=20"));
    CHECK(fk_ad_arxiv.search_urls("black  hole&x", &L_EN, u, 4) == 1);
    CHECK(!strcmp(u[0], "https://export.arxiv.org/api/query?search_query=all:black+AND+all:hole%26x"
                        "&start=0&max_results=20"));
    CHECK(fk_ad_arxiv.search_urls("   ", &L_EN, u, 4) == 0);
    col_t c;
    int n = run_parse(&fk_ad_arxiv, u[0], "fixtures/arxiv-search.xml", &L_ES, &c);
    CHECK(n >= 3 && n == c.n);
    for (int i = 0; i < c.n; i++) {
        fk_result_t *r = &c.r[i];
        CHECK(!strcmp(r->source, "arxiv") && !strcmp(r->format, "pdf"));
        CHECK(!strncmp(r->url, "https://arxiv.org/pdf/", 22));
        CHECK(r->summary[0] && !has_ws_run(r->summary));
        CHECK(r->lang[0] == 0);
        CHECK(r->author[0]);
    }
    CHECK(!strcmp(c.r[0].id, "gr-qc/0003089v1") && !strcmp(c.r[0].author, "Remo Garattini"));
}

static int parse_inline(const fk_adapter_t *ad, const char *url, const char *doc, col_t *c)
{
    memset(c, 0, sizeof *c);
    return ad->parse(url, doc, strlen(doc), &L_ENES, collect, c);
}

static void test_atom_prefers_epub(void)
{
    col_t c;
    const char *doc =
        "<feed xmlns=\"http://www.w3.org/2005/Atom\"><entry><id>x1</id><title>T</title>"
        "<author><name>A</name></author><author><name>B</name></author>"
        "<link rel=\"http://opds-spec.org/acquisition\" type=\"application/pdf\" href=\"https://x.org/a.pdf\"/>"
        "<link rel=\"http://opds-spec.org/acquisition/buy\" type=\"application/epub+zip\" href=\"https://x.org/buy.epub\"/>"
        "<link rel=\"http://opds-spec.org/acquisition\" type=\"application/kepub+zip\" href=\"https://x.org/a.kepub.epub\"/>"
        "<link rel=\"http://opds-spec.org/acquisition\" type=\"application/epub+zip\" href=\"https://x.org/a.kepub.epub\"/>"
        "<link rel=\"http://opds-spec.org/acquisition/open-access\" type=\"application/epub+zip; charset=x\" href=\"https://x.org/a.epub\"/>"
        "<link rel=\"http://opds-spec.org/acquisition\" type=\"application/x-fictionbook+xml\" href=\"https://x.org/a.fb2\"/>"
        "</entry>"
        "<entry><title>no usable link</title><link rel=\"alternate\" type=\"text/html\" href=\"https://x.org/\"/>"
        "<link rel=\"http://opds-spec.org/acquisition\" type=\"application/x-mobipocket-ebook\" href=\"https://x.org/a.mobi\"/></entry>"
        "<entry><title>fb2 over pdf</title>"
        "<link rel=\"http://opds-spec.org/acquisition\" type=\"application/pdf\" href=\"http://x.org/b.pdf\"/>"
        "<link rel=\"enclosure\" type=\"application/x-fictionbook+xml\" href=\"https://x.org/b.fb2\"/></entry>"
        "</feed>";
    CHECK(parse_inline(&fk_ad_unglueit, "https://x.org/feed", doc, &c) == 2);
    CHECK(!strcmp(c.r[0].format, "epub") && !strcmp(c.r[0].url, "https://x.org/a.epub"));
    CHECK(!strcmp(c.r[0].author, "A") && !strcmp(c.r[0].id, "x1"));
    CHECK(!strcmp(c.r[1].format, "fb2") && !strcmp(c.r[1].title, "fb2 over pdf"));
    /* a lone http:// file link is upgraded to https */
    const char *http = "<feed xmlns=\"http://www.w3.org/2005/Atom\"><entry><title>H</title>"
                       "<link rel=\"enclosure\" type=\"application/pdf\" href=\"http://x.org/b.pdf\"/></entry></feed>";
    CHECK(parse_inline(&fk_ad_unglueit, "https://x.org/feed", http, &c) == 1 &&
          !strcmp(c.r[0].url, "https://x.org/b.pdf"));
}

static void test_atom_relative_href(void)
{
    col_t c;
    const char *doc =
        "<feed xmlns=\"http://www.w3.org/2005/Atom\"><entry><title>X</title>"
        "<link rel=\"enclosure\" type=\"application/epub+zip\" href=\"/ebooks/x.epub\"/></entry>"
        "<entry><title>Y</title>"
        "<link rel=\"enclosure\" type=\"application/epub+zip\" href=\"y.epub\"/></entry>"
        "<entry><title>Z</title>"
        "<link rel=\"enclosure\" type=\"application/epub+zip\" href=\"//cdn.example.org/z.epub\"/></entry>"
        "<entry><title>bad scheme</title>"
        "<link rel=\"enclosure\" type=\"application/epub+zip\" href=\"file:///etc/passwd\"/></entry>"
        "</feed>";
    CHECK(parse_inline(&fk_ad_standardebooks, "https://standardebooks.org/feeds/atom/new-releases", doc, &c) == 3);
    CHECK(!strcmp(c.r[0].url, "https://standardebooks.org/ebooks/x.epub"));
    CHECK(!strcmp(c.r[1].url, "https://standardebooks.org/feeds/atom/y.epub"));
    CHECK(!strcmp(c.r[2].url, "https://cdn.example.org/z.epub"));
}

static void test_atom_garbage(void)
{
    col_t c;
    CHECK(parse_inline(&fk_ad_unglueit, "https://x.org/f", "<html><body>Oops</body></html>", &c) == -1);
    CHECK(parse_inline(&fk_ad_unglueit, "https://x.org/f", "<feed xmlns=\"http://www.w3.org/2005/Atom\"><entry>", &c) == -1);
    CHECK(parse_inline(&fk_ad_unglueit, "https://x.org/f", "", &c) == -1);
    CHECK(parse_inline(&fk_ad_arxiv, "https://x.org/f", "<!DOCTYPE feed><feed/>", &c) == -1);
    /* an empty feed is an answer with 0 results */
    CHECK(parse_inline(&fk_ad_unglueit, "https://x.org/f", "<feed xmlns=\"http://www.w3.org/2005/Atom\"/>", &c) == 0);
    /* at most FK_PER_SOURCE results; a language not wanted is dropped */
    char doc[16384] = "<feed xmlns=\"http://www.w3.org/2005/Atom\" xmlns:dc=\"http://purl.org/dc/terms/\">";
    for (int i = 0; i < 30; i++)
        strcat(doc, "<entry><title>T</title><dc:language>en</dc:language>"
                    "<link rel=\"enclosure\" type=\"application/pdf\" href=\"/a.pdf\"/></entry>");
    strcat(doc, "<entry><title>D</title><dc:language>de</dc:language>"
                "<link rel=\"enclosure\" type=\"application/pdf\" href=\"/a.pdf\"/></entry></feed>");
    CHECK(parse_inline(&fk_ad_unglueit, "https://x.org/f", doc, &c) == FK_PER_SOURCE && c.n == FK_PER_SOURCE);
    const char *de = "<feed xmlns=\"http://www.w3.org/2005/Atom\" xmlns:dc=\"http://purl.org/dc/terms/\">"
                     "<entry><title>D</title><dc:language>de-DE</dc:language>"
                     "<link rel=\"enclosure\" type=\"application/pdf\" href=\"/a.pdf\"/></entry></feed>";
    snprintf(doc, sizeof doc, "%s", de);
    CHECK(parse_inline(&fk_ad_unglueit, "https://x.org/f", doc, &c) == 0);
}

/* ---- Elejandría ---- */

#define EL_SM "https://www.elejandria.com/sitemap.xml"

static void test_elejandria_url(void)
{
    char u[4][FK_URL_MAX];
    CHECK(fk_ad_elejandria.browse_urls == NULL);
    CHECK(fk_ad_elejandria.search_urls("galdos", &L_EN, u, 4) == 0);
    CHECK(fk_ad_elejandria.search_urls("galdos", &L_ENES, u, 4) == 1);
    CHECK(!strcmp(u[0], EL_SM "#q=galdos"));
    CHECK(fk_ad_elejandria.search_urls("P\xc3\xa9rez Gald\xc3\xb3s", &L_ES, u, 4) == 1);
    CHECK(!strcmp(u[0], EL_SM "#q=P%C3%A9rez%20Gald%C3%B3s"));
    CHECK(fk_ad_elejandria.search_urls(" - ", &L_ES, u, 4) == 0);   /* nothing to look for */
    CHECK(fk_ad_elejandria.search_urls("x", &L_ES, u, 4) == 0);
}

static void test_elejandria_parse(void)
{
    col_t c;
    int n = run_parse(&fk_ad_elejandria, EL_SM "#q=galdos", "fixtures/elejandria-sitemap.xml", &L_ENES, &c);
    CHECK(n == 6 && c.n == 6);
    for (int i = 0; i < c.n; i++) {
        fk_result_t *r = &c.r[i];
        CHECK(!strcmp(r->source, "elejandria") && !strcmp(r->lang, "es") && !strcmp(r->format, "epub"));
        CHECK(!strncmp(r->url, "kf:elejandria:/libro/", 21) && !strcmp(r->url + 14, r->id));
        CHECK(!strchr(r->title, '<') && !strchr(r->title, '&') && !strchr(r->title, '-'));
        CHECK(!strcmp(r->author, "Benito Perez Galdos"));
    }
    CHECK(!strcmp(c.r[1].title, "Dona perfecta") && !strcmp(c.r[1].id, "/libro/dona-perfecta/benito-perez-galdos/535"));
    CHECK(!strcmp(c.r[3].title, "La familia de leon roch"));
    /* accents folded, every word must start a slug word */
    CHECK(run_parse(&fk_ad_elejandria, EL_SM "#q=P%C3%A9rez%20Gald%C3%B3s", "fixtures/elejandria-sitemap.xml", &L_ES, &c) == 6);
    CHECK(run_parse(&fk_ad_elejandria, EL_SM "#q=Quijote", "fixtures/elejandria-sitemap.xml", &L_ES, &c) == 2 &&
          !strcmp(c.r[0].author, "Cervantes Miguel"));
    CHECK(run_parse(&fk_ad_elejandria, EL_SM "#q=marianela%20galdos", "fixtures/elejandria-sitemap.xml", &L_ES, &c) == 1 &&
          !strcmp(c.r[0].title, "Marianela"));
    CHECK(run_parse(&fk_ad_elejandria, EL_SM "#q=quijote%20galdos", "fixtures/elejandria-sitemap.xml", &L_ES, &c) == 0);
    CHECK(run_parse(&fk_ad_elejandria, EL_SM "#q=aldos", "fixtures/elejandria-sitemap.xml", &L_ES, &c) == 0);
    /* author and category pages are not books */
    CHECK(run_parse(&fk_ad_elejandria, EL_SM "#q=literatura", "fixtures/elejandria-sitemap.xml", &L_ES, &c) == 0);
    /* Spanish not wanted: nothing */
    CHECK(run_parse(&fk_ad_elejandria, EL_SM "#q=galdos", "fixtures/elejandria-sitemap.xml", &L_EN, &c) == 0);
    /* no query in the URL: refused */
    CHECK(run_parse(&fk_ad_elejandria, EL_SM, "fixtures/elejandria-sitemap.xml", &L_ES, &c) == -1);
}

static void test_elejandria_resolve(void)
{
    char out[FK_URL_MAX];
    CHECK(fk_ad_elejandria.resolve_url("/libro/marianela/benito-perez-galdos/538", out, sizeof out) == 0 &&
          !strcmp(out, "https://www.elejandria.com/libro/marianela/benito-perez-galdos/538"));
    CHECK(fk_ad_elejandria.resolve_url("//evil.example/libro/a/b/1", out, sizeof out) == -1);
    CHECK(fk_ad_elejandria.resolve_url("/libro/../../etc/1", out, sizeof out) == -1);
    CHECK(fk_ad_elejandria.resolve_url("https://evil.example/", out, sizeof out) == -1);
    CHECK(fk_ad_elejandria.resolve_url("/libro/a/b/1?x=@evil", out, sizeof out) == -1);
    size_t len;
    char *b = slurp("fixtures/elejandria-book.html", &len);
    CHECK(b && fk_ad_elejandria.resolve_parse(b, len, out, sizeof out) == 0);
    CHECK(!strcmp(out, "https://www.elejandria.com/libro/link_descarga_libro/538/1159")); /* the ePub */
    free(b);
    const char *pdf = "<a class=\"btn\" href=\"https://www.elejandria.com/libro/descargar/x/y/7/70\">"
                      "<img alt=\"Descargar en MOBI\"/> Descargar en MOBI</a>"
                      "<a class=\"btn\" href=\"https://www.elejandria.com/libro/descargar/x/y/7/71\">"
                      "<img alt=\"Descargar en PDF\"/> Descargar en PDF</a>";
    CHECK(fk_ad_elejandria.resolve_parse(pdf, strlen(pdf), out, sizeof out) == 0 &&
          !strcmp(out, "https://www.elejandria.com/libro/link_descarga_libro/7/71"));
    const char *mobi = "<a href=\"https://www.elejandria.com/libro/descargar/x/y/7/70\">Descargar en MOBI</a>";
    CHECK(fk_ad_elejandria.resolve_parse(mobi, strlen(mobi), out, sizeof out) == -1);
    CHECK(fk_ad_elejandria.resolve_parse("<html></html>", 13, out, sizeof out) == -1);
    const char *odd = "<a href=\"https://www.elejandria.com/libro/descargar/x/y/7/7a\">Descargar en ePub</a>";
    CHECK(fk_ad_elejandria.resolve_parse(odd, strlen(odd), out, sizeof out) == -1);
}

static void test_elejandria_markup_changed(void)
{
    col_t c;
    size_t len;
    char *b = slurp("fixtures/elejandria-sitemap.xml", &len);
    CHECK(b != NULL);
    if (!b)
        return;
    for (char *p = b; (p = strstr(p, "<loc>")); p += 5)
        memcpy(p, "<url>", 5);
    memset(&c, 0, sizeof c);
    CHECK(fk_ad_elejandria.parse(EL_SM "#q=galdos", b, len, &L_ES, collect, &c) == -1 && c.n == 0);
    free(b);
    CHECK(fk_ad_elejandria.parse(EL_SM "#q=galdos", "", 0, &L_ES, collect, &c) == -1);
    /* the old search page (HTML, books not matching the query) is not an answer */
    const char *html = "<html><body><a href=\"https://www.elejandria.com/libro/noches-blancas/dostoyevski-fiodor/190\">"
                       "NOCHES BLANCAS</a></body></html>";
    CHECK(fk_ad_elejandria.parse(EL_SM "#q=galdos", html, strlen(html), &L_ES, collect, &c) == -1);
    size_t big = 2u << 20;
    char *d = malloc(big + 1);
    for (size_t i = 0; i + 5 <= big; i += 5)
        memcpy(d + i, "<div>", 5);
    d[big] = 0;
    clock_t t0 = clock();
    CHECK(fk_ad_elejandria.parse(EL_SM "#q=galdos", d, big, &L_ES, collect, &c) == -1);
    CHECK(fk_ad_elejandria.resolve_parse(d, big, (char[64]){0}, 64) == -1);
    /* 2 MiB of unclosed <loc> markers */
    for (size_t i = 0; i + 5 <= big; i += 5)
        memcpy(d + i, "<loc>", 5);
    CHECK(fk_ad_elejandria.parse(EL_SM "#q=galdos", d, big, &L_ES, collect, &c) == -1);
    CHECK((double)(clock() - t0) / CLOCKS_PER_SEC < 1.0);
    free(d);
}

int main(void)
{
    printf("test_xml\n");
    RUN(test_xml_events);
    RUN(test_xml_rejects_doctype);
    RUN(test_xml_depth);
    RUN(test_xml_malformed);
    RUN(test_se_parse);
    RUN(test_se_no_search);
    RUN(test_unglueit_parse);
    RUN(test_arxiv_parse);
    RUN(test_atom_prefers_epub);
    RUN(test_atom_relative_href);
    RUN(test_atom_garbage);
    RUN(test_elejandria_url);
    RUN(test_elejandria_parse);
    RUN(test_elejandria_resolve);
    RUN(test_elejandria_markup_changed);
    return TEST_SUMMARY("test_xml");
}
