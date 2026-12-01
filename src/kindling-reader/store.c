/* State store: see store.h. */
#include "store.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "util.h"

#define POS_MAX 512
#define PAGES_FILE_MAX (3 * 1024 * 1024)
#define PAGES_HEADER "kindling-reader-pages 1\n"

uint64_t rd_fnv1a64(uint64_t h, const void *p, size_t n)
{
    const unsigned char *b = p;
    for (size_t i = 0; i < n; i++) {
        h ^= b[i];
        h *= 0x100000001b3ULL;
    }
    return h;
}

int rd_book_key(const char *path, rd_key_t *out)
{
    if (!path || !out)
        return -1;
    FILE *f = fopen(path, "rb");
    if (!f)
        return -1;
    struct stat st;
    if (fstat(fileno(f), &st) != 0 || !S_ISREG(st.st_mode)) {
        fclose(f);
        return -1;
    }
    unsigned char buf[65536];
    size_t n = fread(buf, 1, sizeof buf, f);
    int err = ferror(f);
    fclose(f);
    if (err)
        return -1;
    char pre[32];
    int pl = snprintf(pre, sizeof pre, "%lld:", (long long)st.st_size);
    uint64_t h = rd_fnv1a64(0xcbf29ce484222325ULL, pre, (size_t)pl);
    h = rd_fnv1a64(h, buf, n);
    snprintf(out->hex, sizeof out->hex, "%016llx", (unsigned long long)h);
    return 0;
}

int rd_state_dir(char *buf, size_t n)
{
    const char *s = getenv("KINDLING_STORAGE");
    if (!s || !*s)
        s = "/mnt/storage";
    return kl_snprintf(buf, n, "%s/kindling/reader", s);
}

static int mkdir_one(const char *p)
{
    if (mkdir(p, 0755) == 0 || errno == EEXIST)
        return 0;
    return -1;
}

int rd_state_mkdir(void)
{
    char dir[PATH_MAX];
    if (rd_state_dir(dir, sizeof dir) != 0)
        return -1;
    for (char *c = dir + 1; *c; c++) {
        if (*c != '/')
            continue;
        *c = '\0';
        /* parents: tolerate failure (may exist read-only); final check below */
        mkdir_one(dir);
        *c = '/';
    }
    if (mkdir_one(dir) != 0)
        return -1;
    struct stat st;
    return (stat(dir, &st) == 0 && S_ISDIR(st.st_mode) && access(dir, W_OK | X_OK) == 0) ? 0 : -1;
}

static int state_path(char *buf, size_t n, const char *name)
{
    char dir[PATH_MAX];
    if (rd_state_dir(dir, sizeof dir) != 0)
        return -1;
    return kl_snprintf(buf, n, "%s/%s", dir, name);
}

static int key_path(char *buf, size_t n, const rd_key_t *k, const char *ext)
{
    if (!k)
        return -1;
    for (int i = 0; i < 16; i++) {
        char c = k->hex[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
            return -1;
    }
    if (k->hex[16] != '\0')
        return -1;
    char name[40];
    if (kl_snprintf(name, sizeof name, "%s%s", k->hex, ext) != 0)
        return -1;
    return state_path(buf, n, name);
}

/* whole-string decimal int (strtoll: 64-bit on every target, so the INT
 * bounds are real comparisons even where long is 32 bit) */
static int parse_int(const char *s, int *out)
{
    if (!*s || *s == ' ' || *s == '\t' || *s == '+')
        return -1;
    char *end;
    errno = 0;
    long long v = strtoll(s, &end, 10);
    if (*end || errno == ERANGE || v < INT_MIN || v > INT_MAX)
        return -1;
    *out = (int)v;
    return 0;
}

static int conf_int(const char *text, const char *key, int *out)
{
    char v[32];
    if (kl_conf_get(text, key, v, sizeof v) != 0)
        return -1;
    return parse_int(v, out);
}

/* ---- position ------------------------------------------------------------ */

int rd_pos_format(const rd_pos_t *p, char *buf, size_t n)
{
    return kl_snprintf(buf, n,
                       "VERSION=1\nCHAPTER=%d\nPAGE=%d\nCHFRAC=%d\nSIZE=%d\nFACE=%s\nLAYOUT=%d\n",
                       p->chapter, p->page, p->chfrac, p->size_idx, rd_face_key(p->face),
                       p->layout);
}

int rd_pos_parse(const char *text, rd_pos_t *p)
{
    if (!text || !p)
        return -1;
    int ver;
    rd_pos_t q;
    char face[32];
    if (conf_int(text, "VERSION", &ver) != 0 || ver != 1 ||
        conf_int(text, "CHAPTER", &q.chapter) != 0 || q.chapter < 0 ||
        conf_int(text, "PAGE", &q.page) != 0 || q.page < 0 ||
        conf_int(text, "CHFRAC", &q.chfrac) != 0 || q.chfrac < 0 || q.chfrac > 999999 ||
        conf_int(text, "SIZE", &q.size_idx) != 0 || q.size_idx < 0 ||
        q.size_idx >= RD_SIZE_COUNT || kl_conf_get(text, "FACE", face, sizeof face) != 0 ||
        rd_face_from_key(face, &q.face) != 0 || conf_int(text, "LAYOUT", &q.layout) != 0 ||
        q.layout < 0)
        return -1;
    *p = q;
    return 0;
}

int rd_pos_load(const rd_key_t *k, rd_pos_t *p)
{
    char path[PATH_MAX], buf[POS_MAX];
    if (key_path(path, sizeof path, k, ".pos") != 0 || kl_read_file(path, buf, sizeof buf) < 0)
        return -1;
    return rd_pos_parse(buf, p);
}

int rd_pos_save(const rd_key_t *k, const rd_pos_t *p)
{
    char path[PATH_MAX], buf[POS_MAX];
    if (key_path(path, sizeof path, k, ".pos") != 0 || rd_pos_format(p, buf, sizeof buf) != 0)
        return -1;
    return kl_write_file_atomic(path, buf, strlen(buf));
}

static int clamp_page(long long v, int chapter_pages)
{
    if (v < 0)
        v = 0;
    if (v > chapter_pages - 1)
        v = chapter_pages - 1;
    return (int)v;
}

int rd_pos_resolve(const rd_pos_t *p, int layout, int size_idx, rd_face_t face, int chapter_pages)
{
    if (chapter_pages <= 0)
        return 0;
    if (p->layout == layout && p->size_idx == size_idx && p->face == face)
        return clamp_page(p->page, chapter_pages);
    return clamp_page((long long)p->chfrac * chapter_pages / 1000000, chapter_pages);
}

int rd_chfrac(int page, int chapter_pages)
{
    if (chapter_pages <= 0)
        return 0;
    long long v = (long long)page * 1000000 / chapter_pages;
    return v < 0 ? 0 : v > 999999 ? 999999 : (int)v;
}

/* ---- settings ------------------------------------------------------------ */

void rd_settings_load(rd_settings_t *s)
{
    char path[PATH_MAX], buf[256], v[32];
    s->size_idx = RD_SIZE_DEFAULT;
    s->face = RD_FACE_LITERATA;
    if (state_path(path, sizeof path, "settings.conf") != 0 ||
        kl_read_file(path, buf, sizeof buf) < 0)
        return;
    int idx;
    if (conf_int(buf, "SIZE", &idx) == 0)
        s->size_idx = rd_size_clamp(idx);
    rd_face_t f;
    if (kl_conf_get(buf, "FACE", v, sizeof v) == 0 && rd_face_from_key(v, &f) == 0)
        s->face = f;
}

int rd_settings_save(const rd_settings_t *s)
{
    char path[PATH_MAX], buf[128];
    if (state_path(path, sizeof path, "settings.conf") != 0 ||
        kl_snprintf(buf, sizeof buf, "SIZE=%d\nFACE=%s\n", rd_size_clamp(s->size_idx),
                    rd_face_key(s->face)) != 0)
        return -1;
    return kl_write_file_atomic(path, buf, strlen(buf));
}

/* ---- page-count cache ------------------------------------------------------ */

/* Longest line is ~ 20000 chapters x 7 chars; 12 entries fit PAGES_FILE_MAX. */
static const char pages_header[] = "kindling-reader-pages 1\n";

/* Skip the header; NULL if text does not start with it. */
static const char *pages_body(const char *text)
{
    size_t hl = sizeof pages_header - 1;
    return strncmp(text, pages_header, hl) == 0 ? text + hl : NULL;
}

/* next space-separated token of [*pp, end) */
static int next_tok(const char **pp, const char *end, const char **tok, size_t *tl)
{
    const char *p = *pp;
    while (p < end && *p == ' ')
        p++;
    if (p >= end)
        return -1;
    *tok = p;
    while (p < end && *p != ' ')
        p++;
    *tl = (size_t)(p - *tok);
    *pp = p;
    return 0;
}

/* non-negative decimal int in a token (not NUL-terminated) */
static int tok_int(const char *t, size_t l, int *out)
{
    if (l == 0 || l > 10)
        return -1;
    long long v = 0;
    for (size_t i = 0; i < l; i++) {
        if (t[i] < '0' || t[i] > '9')
            return -1;
        v = v * 10 + (t[i] - '0');
    }
    if (v > INT_MAX)
        return -1;
    *out = (int)v;
    return 0;
}

/* Parse one entry line in place. With alloc, e->pages is malloc'd; without it
 * the line is only validated. e->pages is NULL on every failure. */
static int parse_line(const char *line, size_t len, rd_pages_t *e, int alloc)
{
    const char *p = line, *end = line + len, *t;
    size_t tl;
    char key[32];
    e->pages = NULL;
    e->total = 0;
    if (next_tok(&p, end, &t, &tl) != 0 || t[0] != 'L' || tok_int(t + 1, tl - 1, &e->layout) != 0)
        return -1;
    if (next_tok(&p, end, &t, &tl) != 0 || tok_int(t, tl, &e->size_px) != 0)
        return -1;
    if (next_tok(&p, end, &t, &tl) != 0 || tl >= sizeof key)
        return -1;
    memcpy(key, t, tl);
    key[tl] = '\0';
    if (rd_face_from_key(key, &e->face) != 0)
        return -1;
    if (next_tok(&p, end, &t, &tl) != 0)
        return -1;
    const char *x = memchr(t, 'x', tl);
    if (!x || tok_int(t, (size_t)(x - t), &e->w) != 0 ||
        tok_int(x + 1, tl - (size_t)(x - t) - 1, &e->h) != 0)
        return -1;
    if (next_tok(&p, end, &t, &tl) != 0 || tok_int(t, tl, &e->nchapters) != 0 ||
        e->nchapters < 1 || e->nchapters > RD_PAGES_MAX_CHAPTERS)
        return -1;
    int *pages = alloc ? malloc(sizeof(int) * (size_t)e->nchapters) : NULL;
    if (alloc && !pages)
        return -1;
    long long total = 0;
    for (int i = 0; i < e->nchapters; i++) {
        int v;
        if (next_tok(&p, end, &t, &tl) != 0 || tok_int(t, tl, &v) != 0) {
            free(pages);
            return -1;
        }
        if (pages)
            pages[i] = v;
        total += v;
    }
    if (next_tok(&p, end, &t, &tl) == 0 || total > INT_MAX) { /* trailing junk / overflow */
        free(pages);
        return -1;
    }
    e->pages = pages;
    e->total = (int)total;
    return 0;
}

static int same_key(const rd_pages_t *a, const rd_pages_t *b)
{
    return a->layout == b->layout && a->size_px == b->size_px && a->face == b->face &&
           a->w == b->w && a->h == b->h;
}

int rd_pages_find(const char *text, int layout, int size_px, rd_face_t face, int w, int h,
                  rd_pages_t *out)
{
    if (!out)
        return -1;
    out->pages = NULL;
    out->total = 0;
    const char *p = text ? pages_body(text) : NULL;
    if (!p)
        return -1;
    rd_pages_t want = {layout, size_px, face, w, h, 0, NULL, 0};
    while (*p) {
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        rd_pages_t e;
        if (p[0] == 'L' && parse_line(p, len, &e, 0) == 0 && same_key(&e, &want))
            return parse_line(p, len, out, 1); /* second pass allocates */
        if (!eol)
            break;
        p = eol + 1;
    }
    return -1;
}

int rd_pages_put(const char *text, const rd_pages_t *e, char *out, size_t n)
{
    if (!e || !out || !n || e->nchapters < 1 || e->nchapters > RD_PAGES_MAX_CHAPTERS || !e->pages)
        return -1;
    const char *starts[RD_PAGES_MAX_ENTRIES];
    size_t lens[RD_PAGES_MAX_ENTRIES];
    size_t nl = 0;
    const char *p = text ? pages_body(text) : NULL; /* wrong/missing header: start fresh */
    while (p && *p) {
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        rd_pages_t x;
        if (p[0] == 'L' && parse_line(p, len, &x, 0) == 0 && !same_key(&x, e)) {
            if (nl == RD_PAGES_MAX_ENTRIES - 1) { /* keep the newest 11 old + the new one */
                memmove(starts, starts + 1, sizeof starts[0] * (nl - 1));
                memmove(lens, lens + 1, sizeof lens[0] * (nl - 1));
                nl--;
            }
            starts[nl] = p;
            lens[nl++] = len;
        }
        if (!eol)
            break;
        p = eol + 1;
    }
    size_t hl = sizeof pages_header - 1, o = 0;
    if (hl + 1 > n)
        return -1;
    memcpy(out, pages_header, hl);
    o = hl;
    for (size_t i = 0; i < nl; i++) {
        if (o + lens[i] + 2 > n)
            return -1;
        memcpy(out + o, starts[i], lens[i]);
        o += lens[i];
        out[o++] = '\n';
    }
    int w = snprintf(out + o, n - o, "L%d %d %s %dx%d %d", e->layout, e->size_px,
                     rd_face_key(e->face), e->w, e->h, e->nchapters);
    if (w < 0 || (size_t)w >= n - o)
        return -1;
    o += (size_t)w;
    for (int i = 0; i < e->nchapters; i++) {
        if (e->pages[i] < 0)
            return -1;
        w = snprintf(out + o, n - o, " %d", e->pages[i]);
        if (w < 0 || (size_t)w >= n - o)
            return -1;
        o += (size_t)w;
    }
    if (o + 2 > n)
        return -1;
    out[o++] = '\n';
    out[o] = '\0';
    return 0;
}

int rd_pages_load(const rd_key_t *k, int layout, int size_px, rd_face_t face, int w, int h,
                  rd_pages_t *out)
{
    char path[PATH_MAX];
    if (out) {
        out->pages = NULL;
        out->total = 0;
    }
    if (key_path(path, sizeof path, k, ".pages") != 0)
        return -1;
    char *buf = malloc(PAGES_FILE_MAX);
    if (!buf)
        return -1;
    int r = -1;
    if (kl_read_file(path, buf, PAGES_FILE_MAX) >= 0)
        r = rd_pages_find(buf, layout, size_px, face, w, h, out);
    free(buf);
    return r;
}

int rd_pages_save(const rd_key_t *k, const rd_pages_t *e)
{
    char path[PATH_MAX];
    if (key_path(path, sizeof path, k, ".pages") != 0)
        return -1;
    char *old = malloc(PAGES_FILE_MAX), *nw = malloc(PAGES_FILE_MAX);
    int r = -1;
    if (old && nw) {
        if (kl_read_file(path, old, PAGES_FILE_MAX) < 0)
            old[0] = '\0';
        if (rd_pages_put(old, e, nw, PAGES_FILE_MAX) == 0)
            r = kl_write_file_atomic(path, nw, strlen(nw));
    }
    free(old);
    free(nw);
    return r;
}

void rd_pages_free(rd_pages_t *p)
{
    if (p) {
        free(p->pages);
        p->pages = NULL;
    }
}
