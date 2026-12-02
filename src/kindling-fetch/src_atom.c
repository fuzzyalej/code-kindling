/* kindling-fetch Atom / OPDS 1 sources: Standard Ebooks (new releases),
 * unglue.it (free EPUBs) and arXiv (search, PDF). One entry parser over the
 * XML wrapper, three adapters.
 *
 * Per <entry>: id, title, the first author/name, summary (else content, tags
 * removed when it is HTML), dc:language, and the best file link: rel
 * acquisition or acquisition/open-access (OPDS), enclosure (Standard Ebooks)
 * or type application/pdf (arXiv), by fk_format_rank of its type. Entries with
 * no usable link are skipped. */
#include "adapter.h"
#include "url.h"
#include "xml.h"

#include <stdio.h>
#include <string.h>

typedef struct {
    const char *id;        /* adapter id = result source */
    const char *lang;      /* language of every entry when the feed says none ("" unknown) */
    const char *id_prefix; /* path dropped from an entry id URL, e.g. "/ebooks/" */
} atom_cfg_t;

enum { F_NONE, F_ID, F_TITLE, F_AUTHOR, F_SUMMARY, F_CONTENT, F_LANG };

typedef struct {
    const atom_cfg_t *cfg;
    const fk_langs_t *langs;
    fk_emit_fn emit;
    void *ctx;
    char origin[256];  /* "https://host" of the feed */
    char dir[FK_URL_MAX]; /* feed URL up to its last '/' (before any '?') */
    int root_seen, root_ok;
    int count, stop;
    /* current entry */
    int edepth;        /* depth of <entry>, 0 = outside */
    int in_author, author_done;
    int field, fdepth, html;
    char idv[512], title[512], author[256], summary[1024], content[1024], lang[32];
    int summary_html, content_html;
    char url[FK_URL_MAX], format[8];
    int rank;
} atom_t;

/* ---- small text helpers ---- */

static void append(char *buf, size_t max, const char *s, int len)
{
    size_t have = strlen(buf);
    if (len <= 0 || have + 1 >= max)
        return;
    size_t n = (size_t)len;
    if (n > max - 1 - have)
        n = max - 1 - have;
    memcpy(buf + have, s, n);
    buf[have + n] = 0;
}

/* Text of an HTML fragment, in place: tags dropped (as a space), the common
 * entities decoded. Whitespace is collapsed later by fk_field_set. */
static void html_text(char *s)
{
    static const struct { const char *name; const char *val; } ents[] = {
        {"amp;", "&"}, {"lt;", "<"}, {"gt;", ">"}, {"quot;", "\""}, {"apos;", "'"},
        {"#39;", "'"}, {"nbsp;", " "}, {"rsquo;", "\xe2\x80\x99"}, {"lsquo;", "\xe2\x80\x98"},
        {"rdquo;", "\xe2\x80\x9d"}, {"ldquo;", "\xe2\x80\x9c"}, {"mdash;", "\xe2\x80\x94"},
        {"ndash;", "\xe2\x80\x93"}, {"hellip;", "\xe2\x80\xa6"},
    };
    char *w = s;
    for (char *r = s; *r;) {
        if (*r == '<') {
            char *e = strchr(r, '>');
            if (!e)
                break;
            *w++ = ' ';
            r = e + 1;
            continue;
        }
        if (*r == '&') {
            size_t i;
            for (i = 0; i < sizeof ents / sizeof ents[0]; i++) {
                size_t nl = strlen(ents[i].name);
                if (!strncmp(r + 1, ents[i].name, nl)) {
                    size_t vl = strlen(ents[i].val);
                    /* every value is no longer than "&" + its name */
                    memcpy(w, ents[i].val, vl);
                    w += vl;
                    r += 1 + nl;
                    break;
                }
            }
            if (i < sizeof ents / sizeof ents[0])
                continue;
        }
        *w++ = *r++;
    }
    *w = 0;
}

/* "en", "EN-us", "en_GB" -> "en"; anything else -> "" (unknown). */
static void norm_lang(const char *in, char out[4])
{
    char t[32];
    fk_field_set(t, sizeof t, in, strlen(in));
    out[0] = 0;
    if (strlen(t) < 2)
        return;
    char a = (char)(t[0] | 0x20), b = (char)(t[1] | 0x20);
    if (a < 'a' || a > 'z' || b < 'a' || b > 'z')
        return;
    if (t[2] && t[2] != '-' && t[2] != '_')
        return;
    out[0] = a;
    out[1] = b;
    out[2] = 0;
}

/* Media type (parameters dropped) and href -> format, or NULL. */
static const char *link_format(const char *type, const char *href)
{
    char t[64];
    size_t n = strcspn(type, "; ");
    if (n >= sizeof t)
        return NULL;
    memcpy(t, type, n);
    t[n] = 0;
    if (!strcmp(t, "application/epub+zip")) {
        if (strstr(href, ".kepub.") || strstr(href, "_advanced") || strstr(href, "azw3"))
            return NULL;
        return "epub";
    }
    if (!strcmp(t, "application/x-fictionbook+xml") || !strcmp(t, "application/x-fictionbook"))
        return "fb2";
    if (!strcmp(t, "application/pdf"))
        return "pdf";
    if (!strcmp(t, "application/vnd.comicbook+zip") || !strcmp(t, "application/x-cbz"))
        return "cbz";
    return NULL;
}

/* href against the feed URL -> absolute https URL. 0 / -1 (unusable). */
static int resolve_href(const atom_t *a, const char *href, char *out, size_t n)
{
    int w;
    if (!strncmp(href, "https://", 8))
        w = snprintf(out, n, "%s", href);
    else if (!strncmp(href, "http://", 7))
        w = snprintf(out, n, "https://%s", href + 7);
    else if (!strncmp(href, "//", 2))
        w = snprintf(out, n, "https:%s", href);
    else if (href[0] == '/')
        w = a->origin[0] ? snprintf(out, n, "%s%s", a->origin, href) : -1;
    else if (strchr(href, ':') && strcspn(href, ":") < strcspn(href, "/?#"))
        return -1; /* another scheme (file:, data:, ...) */
    else
        w = a->dir[0] ? snprintf(out, n, "%s%s", a->dir, href) : -1;
    if (w < 0 || (size_t)w >= n)
        return -1;
    for (const char *p = out; *p; p++)
        if ((unsigned char)*p <= ' ' || *p == '"' || *p == '<' || *p == '>' || *p == '\\')
            return -1;
    return 0;
}

static void consider_link(atom_t *a, const char **attrs)
{
    const char *href = fk_xml_attr(attrs, "href");
    const char *rel = fk_xml_attr(attrs, "rel");
    const char *type = fk_xml_attr(attrs, "type");
    if (!href || !type)
        return;
    if (!rel)
        rel = "alternate";
    int ok = !strcmp(rel, "http://opds-spec.org/acquisition") ||
             !strcmp(rel, "http://opds-spec.org/acquisition/open-access") ||
             !strcmp(rel, "enclosure") ||
             (!strncmp(type, "application/pdf", 15) && strncmp(rel, "http://opds-spec.org/", 21));
    if (!ok)
        return;
    const char *fmt = link_format(type, href);
    if (!fmt)
        return;
    int rank = fk_format_rank(fmt);
    if (rank < 0 || (a->url[0] && rank >= a->rank))
        return;
    char abs[FK_URL_MAX];
    if (resolve_href(a, href, abs, sizeof abs) != 0)
        return;
    snprintf(a->url, sizeof a->url, "%s", abs);
    snprintf(a->format, sizeof a->format, "%s", fmt);
    a->rank = rank;
}

/* Entry id -> a short stable id: "https://host/ebooks/a/b" -> "a/b". */
static void short_id(const atom_t *a, char *out, size_t n)
{
    char t[512];
    fk_field_set(t, sizeof t, a->idv, strlen(a->idv));
    const char *p = t;
    const char *s = strstr(p, "://");
    if (s) {
        p = s + 3;
        p += strcspn(p, "/");
        size_t pl = strlen(a->cfg->id_prefix);
        if (pl && !strncmp(p, a->cfg->id_prefix, pl))
            p += pl;
        else if (*p == '/')
            p++;
    }
    char u[512];
    snprintf(u, sizeof u, "%s", p);
    size_t l = strlen(u);
    while (l && u[l - 1] == '/')
        u[--l] = 0;
    fk_field_set(out, n, u, l);
}

static void finish_entry(atom_t *a)
{
    if (a->stop || !a->url[0] || a->count >= FK_PER_SOURCE)
        return;
    fk_result_t r;
    memset(&r, 0, sizeof r);
    char lang[4];
    if (a->lang[0])
        norm_lang(a->lang, lang);
    else
        snprintf(lang, sizeof lang, "%s", a->cfg->lang);
    if (a->langs && !fk_lang_wanted(lang, a->langs->codes, a->langs->n))
        return;
    fk_field_set(r.source, sizeof r.source, a->cfg->id, strlen(a->cfg->id));
    fk_field_set(r.title, sizeof r.title, a->title, strlen(a->title));
    if (!r.title[0])
        return;
    fk_field_set(r.author, sizeof r.author, a->author, strlen(a->author));
    snprintf(r.lang, sizeof r.lang, "%s", lang);
    snprintf(r.format, sizeof r.format, "%s", a->format);
    fk_field_set(r.url, sizeof r.url, a->url, strlen(a->url));
    char *sum = a->summary[0] ? a->summary : a->content;
    if (a->summary[0] ? a->summary_html : a->content_html)
        html_text(sum);
    fk_field_set(r.summary, sizeof r.summary, sum, strlen(sum));
    short_id(a, r.id, sizeof r.id);
    if (!r.id[0])
        fk_field_set(r.id, sizeof r.id, r.url, strlen(r.url));
    a->count++;
    if (a->emit(a->ctx, &r) != 0 || a->count >= FK_PER_SOURCE)
        a->stop = 1;
}

/* ---- SAX callbacks ---- */

static int is_html(const char **attrs)
{
    const char *t = fk_xml_attr(attrs, "type");
    return t && (!strcmp(t, "html") || !strcmp(t, "xhtml") || !strcmp(t, "text/html"));
}

static void on_start(void *ctx, const char *name, const char **attrs, int depth)
{
    atom_t *a = ctx;
    if (!a->root_seen) {
        a->root_seen = 1;
        a->root_ok = !strcmp(name, "feed");
    }
    if (!a->edepth) {
        if (!strcmp(name, "entry")) {
            a->edepth = depth;
            a->in_author = a->author_done = 0;
            a->field = F_NONE;
            a->idv[0] = a->title[0] = a->author[0] = a->summary[0] = a->content[0] = a->lang[0] = 0;
            a->summary_html = a->content_html = 0;
            a->url[0] = a->format[0] = 0;
            a->rank = 99;
        }
        return;
    }
    if (a->field != F_NONE)
        return; /* markup inside a text field (xhtml content): its text is kept */
    if (depth == a->edepth + 1) {
        if (!strcmp(name, "id"))
            a->field = F_ID;
        else if (!strcmp(name, "title"))
            a->field = F_TITLE;
        else if (!strcmp(name, "summary"))
            a->field = F_SUMMARY, a->summary_html = is_html(attrs);
        else if (!strcmp(name, "content"))
            a->field = F_CONTENT, a->content_html = is_html(attrs);
        else if (!strcmp(name, "language"))
            a->field = F_LANG;
        else if (!strcmp(name, "author"))
            a->in_author = 1;
        else if (!strcmp(name, "link"))
            consider_link(a, attrs);
        if (a->field != F_NONE)
            a->fdepth = depth;
    } else if (depth == a->edepth + 2 && a->in_author && !a->author_done && !strcmp(name, "name")) {
        a->field = F_AUTHOR;
        a->fdepth = depth;
    }
}

static void on_end(void *ctx, const char *name, int depth)
{
    atom_t *a = ctx;
    if (!a->edepth)
        return;
    if (a->field != F_NONE && depth == a->fdepth) {
        if (a->field == F_AUTHOR)
            a->author_done = 1;
        a->field = F_NONE;
    } else if (depth == a->edepth + 1 && !strcmp(name, "author")) {
        a->in_author = 0;
    } else if (depth == a->edepth) {
        finish_entry(a);
        a->edepth = 0;
    }
}

static void on_text(void *ctx, const char *s, int len)
{
    atom_t *a = ctx;
    switch (a->field) {
    case F_ID: append(a->idv, sizeof a->idv, s, len); break;
    case F_TITLE: append(a->title, sizeof a->title, s, len); break;
    case F_AUTHOR: append(a->author, sizeof a->author, s, len); break;
    case F_SUMMARY: append(a->summary, sizeof a->summary, s, len); break;
    case F_CONTENT: append(a->content, sizeof a->content, s, len); break;
    case F_LANG: append(a->lang, sizeof a->lang, s, len); break;
    default: break;
    }
}

static int atom_parse(const atom_cfg_t *cfg, const char *url, const char *body, size_t len,
                      const fk_langs_t *l, fk_emit_fn emit, void *ctx)
{
    static atom_t a; /* ~5 KiB of buffers: off the stack; kindling-fetch is single-threaded */
    memset(&a, 0, sizeof a);
    a.cfg = cfg;
    a.langs = l;
    a.emit = emit;
    a.ctx = ctx;
    char host[200];
    if (url && fk_url_host(url, host, sizeof host) == 0)
        snprintf(a.origin, sizeof a.origin, "https://%s", host);
    if (url && a.origin[0]) {
        size_t q = strcspn(url, "?#");
        const char *path = strstr(url, "://");
        path = path ? strchr(path + 3, '/') : NULL;
        if (path && (size_t)(path - url) < q) {
            size_t last = q;
            while (last > 0 && url[last - 1] != '/')
                last--;
            snprintf(a.dir, sizeof a.dir, "%s%.*s", a.origin, (int)(last - (size_t)(path - url)), path);
        } else {
            snprintf(a.dir, sizeof a.dir, "%s/", a.origin);
        }
    }
    fk_xml_cb_t cb = {on_start, on_end, on_text, &a};
    if (fk_xml_parse(body, len, &cb) != 0 || !a.root_ok)
        return -1;
    return a.count;
}

/* ---- Standard Ebooks: the free new-releases feed only ---- */

static const atom_cfg_t se_cfg = {"standardebooks", "en", "/ebooks/"};
#define SE_NEW "https://standardebooks.org/feeds/atom/new-releases"

static int wants(const fk_langs_t *l, const char *code)
{
    return !l || fk_lang_wanted(code, l->codes, l->n);
}

static int se_browse(const char *list, int page, const fk_langs_t *l, char (*urls)[FK_URL_MAX], int max)
{
    if (!list || strcmp(list, "new") || page != 1 || max < 1 || !wants(l, "en"))
        return 0;
    snprintf(urls[0], FK_URL_MAX, "%s", SE_NEW);
    return 1;
}

static int se_parse(const char *url, const char *body, size_t len, const fk_langs_t *l,
                    fk_emit_fn emit, void *ctx)
{
    return atom_parse(&se_cfg, url, body, len, l, emit, ctx);
}

const fk_adapter_t fk_ad_standardebooks = {
    .id = "standardebooks",
    .browse_urls = se_browse,
    .parse = se_parse,
};

/* ---- unglue.it: the OPDS epub facet, most popular first (10 a page) ---- */

static const atom_cfg_t ug_cfg = {"unglueit", "", "/api/id/work/"};
#define UG_FREE "https://unglue.it/api/opds/epub/?order_by=popular"

static int ug_browse(const char *list, int page, const fk_langs_t *l, char (*urls)[FK_URL_MAX], int max)
{
    (void)l;
    if (!list || strcmp(list, "free") || page < 1 || page > 1000 || max < 1)
        return 0;
    if (page == 1)
        snprintf(urls[0], FK_URL_MAX, "%s", UG_FREE);
    else
        snprintf(urls[0], FK_URL_MAX, "%s&page=%d", UG_FREE, page - 1); /* its pages count from 0 */
    return 1;
}

static int ug_parse(const char *url, const char *body, size_t len, const fk_langs_t *l,
                    fk_emit_fn emit, void *ctx)
{
    return atom_parse(&ug_cfg, url, body, len, l, emit, ctx);
}

const fk_adapter_t fk_ad_unglueit = {
    .id = "unglueit",
    .browse_urls = ug_browse,
    .parse = ug_parse,
};

/* ---- arXiv: the export API, every word required ---- */

static const atom_cfg_t ax_cfg = {"arxiv", "", "/abs/"};

static int ax_search(const char *query, const fk_langs_t *l, char (*urls)[FK_URL_MAX], int max)
{
    (void)l;
    if (!query || max < 1)
        return 0;
    char q[FK_URL_MAX] = "";
    size_t ql = 0;
    int words = 0;
    for (const char *p = query; *p && words < 8;) {
        p += strspn(p, " \t\r\n");
        size_t wl = strcspn(p, " \t\r\n");
        if (!wl)
            break;
        char w[256], enc[768];
        if (wl >= sizeof w)
            return 0;
        memcpy(w, p, wl);
        w[wl] = 0;
        p += wl;
        if (fk_url_encode(w, enc, sizeof enc) != 0)
            return 0;
        int k = snprintf(q + ql, sizeof q - ql, "%sall:%s", words ? "+AND+" : "", enc);
        if (k < 0 || (size_t)k >= sizeof q - ql)
            return 0;
        ql += (size_t)k;
        words++;
    }
    if (!words)
        return 0;
    int k = snprintf(urls[0], FK_URL_MAX,
                     "https://export.arxiv.org/api/query?search_query=%s&start=0&max_results=%d", q,
                     FK_PER_SOURCE);
    return (k > 0 && k < FK_URL_MAX) ? 1 : 0;
}

static int ax_parse(const char *url, const char *body, size_t len, const fk_langs_t *l,
                    fk_emit_fn emit, void *ctx)
{
    return atom_parse(&ax_cfg, url, body, len, l, emit, ctx);
}

const fk_adapter_t fk_ad_arxiv = {
    .id = "arxiv",
    .search_urls = ax_search,
    .parse = ax_parse,
};
