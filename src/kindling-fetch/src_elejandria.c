/* kindling-fetch Elejandría (Spanish public-domain books).
 *
 * Search: the site's own /buscar page is a Google Custom Search box filled in
 * by JavaScript (the server sends no results, only unrelated "popular now"
 * books), so the adapter reads the public sitemap it advertises in robots.txt
 * instead: every book is a line <loc>https://www.elejandria.com/libro/
 * <title-slug>/<author-slug>/<n></loc>, about 400 KB for ~2400 books. A book
 * matches when every query word (accents folded, 2+ letters) starts a word of
 * its title or author slug. The query rides in the URL fragment ("#q=..."):
 * libcurl never sends a fragment, so the query stays on the device.
 * Titles and authors come from the slugs (no accents, "Benito Perez Galdos").
 *
 * Get: "kf:elejandria:/libro/<t>/<a>/<n>" -> the book page; its "Descargar en
 * ePub" (else PDF) button /libro/descargar/<t>/<a>/<n>/<file> leads to an
 * interstitial page whose link is /libro/link_descarga_libro/<n>/<file>, the
 * file itself; resolve_parse builds that link directly.
 *
 * Both readers are linear substring scans with bounded windows (no HTML or
 * XML parser); when the expected markers are missing they return -1. */
#define _GNU_SOURCE /* memmem */
#include "adapter.h"
#include "url.h"

#include <stdio.h>
#include <string.h>

#define EL_ORIGIN "https://www.elejandria.com"
#define EL_SITEMAP EL_ORIGIN "/sitemap.xml"
#define EL_MAXWORDS 8
#define EL_PATH_MAX 240

typedef struct {
    char w[EL_MAXWORDS][64];
    int n;
} words_t;

static int wants_es(const fk_langs_t *l)
{
    return !l || fk_lang_wanted("es", l->codes, l->n);
}

/* One UTF-8 Latin-1 letter (after 0xC3) -> its ASCII base letter, or 0. */
static char fold_c3(unsigned char c)
{
    static const char map[65] = "AAAAAAACEEEEIIII" "DNOOOOO OUUUUYTs"
                                "aaaaaaaceeeeiiii" "dnooooo/ouuuuyty";
    char b = map[c & 0x3f];
    return (b >= 'A' && b <= 'Z') || (b >= 'a' && b <= 'z') ? b : 0;
}

/* Query -> lower-case ASCII words of 2+ letters (at most EL_MAXWORDS). */
static void split_words(const char *s, size_t len, words_t *ws)
{
    char cur[64];
    size_t cl = 0;
    ws->n = 0;
    for (size_t i = 0; i <= len; i++) {
        char c = 0;
        if (i < len) {
            unsigned char u = (unsigned char)s[i];
            if ((u >= 'a' && u <= 'z') || (u >= '0' && u <= '9'))
                c = (char)u;
            else if (u >= 'A' && u <= 'Z')
                c = (char)(u | 0x20);
            else if (u == 0xc3 && i + 1 < len) {
                c = fold_c3((unsigned char)s[++i]);
                if (c >= 'A' && c <= 'Z')
                    c = (char)(c | 0x20);
            }
        }
        if (c && cl < sizeof cur - 1) {
            cur[cl++] = c;
            continue;
        }
        if (c)
            continue; /* overlong word: the rest of it is dropped */
        if (cl >= 2 && ws->n < EL_MAXWORDS) {
            memcpy(ws->w[ws->n], cur, cl);
            ws->w[ws->n][cl] = 0;
            ws->n++;
        }
        cl = 0;
    }
}

static int search_urls(const char *query, const fk_langs_t *l, char (*urls)[FK_URL_MAX], int max)
{
    words_t ws;
    char enc[FK_URL_MAX];
    if (!query || max < 1 || !wants_es(l))
        return 0;
    split_words(query, strlen(query), &ws);
    if (!ws.n || fk_url_encode(query, enc, sizeof enc) != 0)
        return 0;
    int k = snprintf(urls[0], FK_URL_MAX, "%s#q=%s", EL_SITEMAP, enc);
    return (k > 0 && k < FK_URL_MAX) ? 1 : 0;
}

static int hexval(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    c = (char)(c | 0x20);
    return (c >= 'a' && c <= 'f') ? c - 'a' + 10 : -1;
}

/* The words of the "#q=" fragment of url. 0 / -1 (none). */
static int url_words(const char *url, words_t *ws)
{
    const char *q = url ? strstr(url, "#q=") : NULL;
    char dec[FK_URL_MAX];
    size_t n = 0;
    if (!q)
        return -1;
    for (q += 3; *q && n < sizeof dec - 1; q++) {
        int h, l;
        if (*q == '%' && (h = hexval(q[1])) >= 0 && (l = hexval(q[2])) >= 0) {
            dec[n++] = (char)(h * 16 + l);
            q += 2;
        } else {
            dec[n++] = *q == '+' ? ' ' : *q;
        }
    }
    split_words(dec, n, ws);
    return ws->n ? 0 : -1;
}

static int slug_ok(const char *s, size_t n)
{
    if (!n)
        return 0;
    for (size_t i = 0; i < n; i++)
        if (!((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= '0' && s[i] <= '9') || s[i] == '-'))
            return 0;
    return 1;
}

static int digits_ok(const char *s, size_t n)
{
    if (!n || n > 9)
        return 0;
    for (size_t i = 0; i < n; i++)
        if (s[i] < '0' || s[i] > '9')
            return 0;
    return 1;
}

/* "/libro/<t>/<a>/<n>" (exactly) -> offsets of t and a. 0 / -1. */
static int book_path(const char *p, size_t n, size_t *t, size_t *tl, size_t *a, size_t *al)
{
    if (n < 7 || n > EL_PATH_MAX || memcmp(p, "/libro/", 7))
        return -1;
    const char *s1 = memchr(p + 7, '/', n - 7);
    if (!s1)
        return -1;
    const char *s2 = memchr(s1 + 1, '/', (size_t)(p + n - s1 - 1));
    if (!s2)
        return -1;
    *t = 7;
    *tl = (size_t)(s1 - p) - 7;
    *a = (size_t)(s1 - p) + 1;
    *al = (size_t)(s2 - s1) - 1;
    if (!slug_ok(p + *t, *tl) || !slug_ok(p + *a, *al) ||
        !digits_ok(s2 + 1, (size_t)(p + n - s2 - 1)))
        return -1;
    return 0;
}

/* Does a word of slug (words split by '-') start with w? */
static int slug_has(const char *slug, size_t n, const char *w)
{
    size_t wl = strlen(w);
    for (size_t i = 0; i < n; i++) {
        if (i && slug[i - 1] != '-')
            continue;
        if (n - i >= wl && !memcmp(slug + i, w, wl))
            return 1;
    }
    return 0;
}

/* "la-familia-de-leon-roch" -> "La familia de leon roch" (caps = every word). */
static void slug_text(const char *s, size_t n, int caps, char *out, size_t max)
{
    char t[EL_PATH_MAX + 1];
    for (size_t i = 0; i < n && i < EL_PATH_MAX; i++) {
        char c = s[i] == '-' ? ' ' : s[i];
        if ((i == 0 || (caps && s[i - 1] == '-')) && c >= 'a' && c <= 'z')
            c = (char)(c - 32);
        t[i] = c;
    }
    fk_field_set(out, max, t, n < EL_PATH_MAX ? n : EL_PATH_MAX);
}

static int parse(const char *url, const char *body, size_t len, const fk_langs_t *l,
                 fk_emit_fn emit, void *ctx)
{
    static const char loc[] = "<loc>" EL_ORIGIN "/libro/";
    const size_t ll = sizeof loc - 1, ol = sizeof EL_ORIGIN - 1;
    words_t ws;
    int books = 0, count = 0, stop = 0;
    if (!body || !len || len > FK_XML_MAX || url_words(url, &ws) != 0)
        return -1;
    const char *p = body, *end = body + len;
    while (p < end) {
        const char *m = memmem(p, (size_t)(end - p), loc, ll);
        if (!m)
            break;
        const char *path = m + 5 + ol;
        size_t win = (size_t)(end - path);
        if (win > EL_PATH_MAX + 6)
            win = EL_PATH_MAX + 6;
        const char *close = memmem(path, win, "</loc>", 6);
        p = path;
        if (!close)
            continue;
        p = close + 6;
        size_t t, tl, a, al, pl = (size_t)(close - path);
        if (book_path(path, pl, &t, &tl, &a, &al) != 0)
            continue;
        books++;
        if (stop || count >= FK_PER_SOURCE || !wants_es(l))
            continue;
        int all = 1;
        for (int i = 0; i < ws.n && all; i++)
            all = slug_has(path + t, tl, ws.w[i]) || slug_has(path + a, al, ws.w[i]);
        if (!all)
            continue;
        fk_result_t r;
        memset(&r, 0, sizeof r);
        snprintf(r.source, sizeof r.source, "elejandria");
        slug_text(path + t, tl, 0, r.title, sizeof r.title);
        slug_text(path + a, al, 1, r.author, sizeof r.author);
        snprintf(r.lang, sizeof r.lang, "es");
        snprintf(r.format, sizeof r.format, "epub");
        snprintf(r.url, sizeof r.url, "kf:elejandria:%.*s", (int)pl, path);
        fk_field_set(r.id, sizeof r.id, path, pl);
        count++;
        if (emit(ctx, &r) != 0)
            stop = 1;
    }
    return books ? count : -1;
}

static int resolve_url(const char *ref, char *out, size_t n)
{
    size_t t, tl, a, al;
    if (!ref || book_path(ref, strlen(ref), &t, &tl, &a, &al) != 0)
        return -1;
    int k = snprintf(out, n, "%s%s", EL_ORIGIN, ref);
    return (k > 0 && (size_t)k < n) ? 0 : -1;
}

/* "/libro/descargar/<t>/<a>/<n>/<file>" at p (len bytes available, the path
 * ends at '"'): writes the file link. 0 / -1. */
static int dl_link(const char *p, size_t len, char *out, size_t n)
{
    const char *q = memchr(p, '"', len < EL_PATH_MAX ? len : EL_PATH_MAX);
    if (!q)
        return -1;
    size_t pl = (size_t)(q - p);
    const char *f = p + pl;
    while (f > p && f[-1] != '/')
        f--;
    if (f <= p + 17)
        return -1;
    /* p[17..] = "<t>/<a>/<n>/<file>": check the book path part with book_path */
    char bp[EL_PATH_MAX + 8];
    int k = snprintf(bp, sizeof bp, "/libro/%.*s", (int)(f - 1 - (p + 17)), p + 17);
    size_t t, tl, a, al;
    if (k < 0 || (size_t)k >= sizeof bp || book_path(bp, (size_t)k, &t, &tl, &a, &al) != 0 ||
        !digits_ok(f, (size_t)(q - f)))
        return -1;
    const char *num = bp + k;
    while (num > bp && num[-1] != '/')
        num--;
    k = snprintf(out, n, "%s/libro/link_descarga_libro/%s/%.*s", EL_ORIGIN, num, (int)(q - f), f);
    return (k > 0 && (size_t)k < n) ? 0 : -1;
}

static int resolve_parse(const char *body, size_t len, char *out, size_t n)
{
    static const char mk[] = "/libro/descargar/";
    char epub[FK_URL_MAX] = "", pdf[FK_URL_MAX] = "", link[FK_URL_MAX];
    if (!body || !len || len > FK_XML_MAX)
        return -1;
    const char *p = body, *end = body + len;
    while (p < end && !epub[0]) {
        const char *m = memmem(p, (size_t)(end - p), mk, sizeof mk - 1);
        if (!m)
            break;
        p = m + sizeof mk - 1;
        if (dl_link(m, (size_t)(end - m), link, sizeof link) != 0)
            continue;
        /* the button's label, up to its </a> */
        size_t win = (size_t)(end - p) < 600 ? (size_t)(end - p) : 600;
        const char *ca = memmem(p, win, "</a>", 4);
        size_t lab = ca ? (size_t)(ca - p) : win;
        if (memmem(p, lab, "ePub", 4) || memmem(p, lab, "EPUB", 4))
            snprintf(epub, sizeof epub, "%s", link);
        else if (!pdf[0] && memmem(p, lab, "PDF", 3))
            snprintf(pdf, sizeof pdf, "%s", link);
    }
    const char *best = epub[0] ? epub : pdf;
    if (!best[0])
        return -1;
    int k = snprintf(out, n, "%s", best);
    return (k > 0 && (size_t)k < n) ? 0 : -1;
}

const fk_adapter_t fk_ad_elejandria = {
    .id = "elejandria",
    .search_urls = search_urls,
    .parse = parse,
    .resolve_url = resolve_url,
    .resolve_parse = resolve_parse,
};
