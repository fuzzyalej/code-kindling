/*
 * covercache.c — cover cache index file, PGM parsing and gray scaling.
 */
#define _GNU_SOURCE
#include "covercache.h"
#include "util.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PGM_MAX_SIDE 1024
#define PGM_MAX_FILE (PGM_MAX_SIDE * PGM_MAX_SIDE + 256)
#define INDEX_MAX_FILE (32L * 1024 * 1024)

/* ---- index ------------------------------------------------------------ */

static void entry_free(kl_cidx_entry_t *e)
{
    free(e->path);
    free(e->title);
    free(e->author);
}

void kl_cindex_free(kl_cindex_t *x)
{
    if (!x)
        return;
    for (int i = 0; i < x->n; i++)
        entry_free(&x->v[i]);
    free(x->v);
    memset(x, 0, sizeof *x);
}

/* Index of the first entry with path >= rel; *found if equal. */
static int lower_bound(const kl_cindex_t *x, const char *rel, int *found)
{
    int lo = 0, hi = x->n;
    while (lo < hi) {
        int mid = lo + (hi - lo) / 2;
        if (strcmp(x->v[mid].path, rel) < 0)
            lo = mid + 1;
        else
            hi = mid;
    }
    *found = lo < x->n && strcmp(x->v[lo].path, rel) == 0;
    return lo;
}

const kl_cidx_entry_t *kl_cindex_find(const kl_cindex_t *x, const char *rel)
{
    if (!x || !rel)
        return NULL;
    int found;
    int i = lower_bound(x, rel, &found);
    return found ? &x->v[i] : NULL;
}

/* Cleaned copy; NULL for NULL/empty (also on allocation failure: *ok = 0). */
static char *field_dup(const char *s, int *ok)
{
    if (!s)
        return NULL;
    char *d = strdup(s);
    if (!d) {
        *ok = 0;
        return NULL;
    }
    kl_field_clean(d);
    if (!*d) {
        free(d);
        return NULL;
    }
    return d;
}

static int key_ok(const char *s)
{
    if (strlen(s) != 16)
        return 0;
    for (int i = 0; i < 16; i++)
        if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f')))
            return 0;
    return 1;
}

int kl_cindex_put(kl_cindex_t *x, const char *rel, uint64_t size, int64_t mtime,
                  const char *key, char state, const char *title, const char *author)
{
    if (!x || !rel || !*rel || !key || !key_ok(key) || (state != 'c' && state != 'n') ||
        strchr(rel, '\t') || strchr(rel, '\n'))
        return -1;
    int ok = 1;
    char *t = field_dup(title, &ok);
    char *a = field_dup(author, &ok);
    char *p = strdup(rel);
    if (!ok || !p) {
        free(t);
        free(a);
        free(p);
        return -1;
    }
    int found;
    int i = lower_bound(x, rel, &found);
    if (found) {
        entry_free(&x->v[i]);
    } else {
        if (x->n == x->cap) {
            int cap = x->cap ? x->cap * 2 : 16;
            kl_cidx_entry_t *v = realloc(x->v, (size_t)cap * sizeof *v);
            if (!v) {
                free(t);
                free(a);
                free(p);
                return -1;
            }
            x->v = v;
            x->cap = cap;
        }
        memmove(&x->v[i + 1], &x->v[i], (size_t)(x->n - i) * sizeof *x->v);
        x->n++;
    }
    kl_cidx_entry_t *e = &x->v[i];
    e->path = p;
    e->size = size;
    e->mtime = mtime;
    kl_strlcpy(e->key, key, sizeof e->key);
    e->state = state;
    e->title = t;
    e->author = a;
    x->dirty = 1;
    return 0;
}

void kl_cindex_remove(kl_cindex_t *x, const char *rel)
{
    if (!x || !rel)
        return;
    int found;
    int i = lower_bound(x, rel, &found);
    if (!found)
        return;
    entry_free(&x->v[i]);
    memmove(&x->v[i], &x->v[i + 1], (size_t)(x->n - i - 1) * sizeof *x->v);
    x->n--;
    x->dirty = 1;
}

int kl_cindex_rename(kl_cindex_t *x, const char *oldrel, const char *newrel)
{
    if (!newrel)
        return -1;
    const kl_cidx_entry_t *o = kl_cindex_find(x, oldrel);
    if (!o)
        return -1;
    if (strcmp(oldrel, newrel) == 0)
        return 0;
    /* put() copies, but may move x->v: work from a by-value snapshot of the
     * old entry (its strings stay valid until remove). */
    kl_cidx_entry_t c = *o;
    if (kl_cindex_put(x, newrel, c.size, c.mtime, c.key, c.state, c.title, c.author) != 0)
        return -1;
    kl_cindex_remove(x, oldrel);
    return 0;
}

static int parse_u64(const char *s, uint64_t *v)
{
    if (!*s || *s == '-' || *s == '+' || isspace((unsigned char)*s))
        return -1;
    char *end;
    errno = 0;
    unsigned long long u = strtoull(s, &end, 10);
    if (*end || errno)
        return -1;
    *v = u;
    return 0;
}

static int parse_i64(const char *s, int64_t *v)
{
    if (!*s || isspace((unsigned char)*s))
        return -1;
    char *end;
    errno = 0;
    long long u = strtoll(s, &end, 10);
    if (*end || errno)
        return -1;
    *v = u;
    return 0;
}

/* One complete line (NUL-terminated copy, no '\n'). */
static int parse_line(kl_cindex_t *x, char *line)
{
    char *f[7];
    char *p = line;
    for (int i = 0; i < 6; i++) {
        char *t = strchr(p, '\t');
        if (!t)
            return 0; /* too few fields: skip */
        *t = 0;
        f[i] = p;
        p = t + 1;
    }
    f[6] = p;
    if (strchr(p, '\t') || !*p)
        return 0;
    uint64_t size;
    int64_t mtime;
    if (!key_ok(f[0]) || (f[1][0] != 'c' && f[1][0] != 'n') || f[1][1] ||
        parse_u64(f[2], &size) != 0 || parse_i64(f[3], &mtime) != 0)
        return 0;
    const char *title = strcmp(f[4], "\"\"") == 0 ? NULL : f[4];
    const char *author = strcmp(f[5], "\"\"") == 0 ? NULL : f[5];
    return kl_cindex_put(x, f[6], size, mtime, f[0], f[1][0], title, author) == 0 ? 0 : -1;
}

int kl_cindex_parse(const char *text, kl_cindex_t *out)
{
    memset(out, 0, sizeof *out);
    if (!text)
        return 0;
    size_t hl = strlen(KL_CINDEX_HEADER);
    if (strncmp(text, KL_CINDEX_HEADER, hl) != 0 || text[hl] != '\n')
        return 0;
    const char *p = text + hl + 1;
    int rc = 0;
    while (*p) {
        const char *nl = strchr(p, '\n');
        if (!nl)
            break; /* truncated last line: not trusted */
        size_t len = (size_t)(nl - p);
        char *line = malloc(len + 1);
        if (!line) {
            rc = -1;
            break;
        }
        memcpy(line, p, len);
        line[len] = 0;
        if (len && parse_line(out, line) != 0)
            rc = -1;
        free(line);
        if (rc)
            break;
        p = nl + 1;
    }
    out->dirty = 0;
    return rc;
}

int kl_cindex_format(const kl_cindex_t *x, char **out, size_t *len)
{
    size_t cap = strlen(KL_CINDEX_HEADER) + 2;
    for (int i = 0; i < x->n; i++) {
        const kl_cidx_entry_t *e = &x->v[i];
        cap += 16 + 2 + 2 * 24 + 4 + strlen(e->path) +
               (e->title ? strlen(e->title) : 2) + (e->author ? strlen(e->author) : 2) + 8;
    }
    char *buf = malloc(cap);
    if (!buf)
        return -1;
    size_t n = (size_t)snprintf(buf, cap, "%s\n", KL_CINDEX_HEADER);
    for (int i = 0; i < x->n; i++) {
        const kl_cidx_entry_t *e = &x->v[i];
        int w = snprintf(buf + n, cap - n, "%s\t%c\t%llu\t%lld\t%s\t%s\t%s\n", e->key, e->state,
                         (unsigned long long)e->size, (long long)e->mtime,
                         e->title ? e->title : "\"\"", e->author ? e->author : "\"\"", e->path);
        if (w < 0 || (size_t)w >= cap - n) {
            free(buf);
            return -1;
        }
        n += (size_t)w;
    }
    *out = buf;
    *len = n;
    return 0;
}

/* Whole file, NUL-terminated; NULL if missing/unreadable/too big. */
static char *slurp(const char *path, long max, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    char *buf = NULL;
    size_t n = 0, cap = 0;
    for (;;) {
        if (n + 4096 + 1 > cap) {
            size_t nc = cap ? cap * 2 : 8192;
            char *nb = realloc(buf, nc);
            if (!nb)
                goto fail;
            buf = nb;
            cap = nc;
        }
        size_t r = fread(buf + n, 1, cap - n - 1, f);
        n += r;
        if (n > (size_t)max)
            goto fail;
        if (r == 0)
            break;
    }
    if (ferror(f))
        goto fail;
    fclose(f);
    buf[n] = 0;
    if (len)
        *len = n;
    return buf;
fail:
    fclose(f);
    free(buf);
    return NULL;
}

int kl_cindex_load(const char *file, kl_cindex_t *out)
{
    memset(out, 0, sizeof *out);
    char *text = slurp(file, INDEX_MAX_FILE, NULL);
    if (!text)
        return 0;
    int rc = kl_cindex_parse(text, out);
    free(text);
    if (rc != 0)
        kl_cindex_free(out);
    return 0;
}

int kl_cindex_save(const char *file, kl_cindex_t *x)
{
    char *text;
    size_t len;
    if (kl_cindex_format(x, &text, &len) != 0)
        return -1;
    int rc = kl_write_file_atomic(file, text, len);
    free(text);
    if (rc == 0)
        x->dirty = 0;
    return rc == 0 ? 0 : -1;
}

/* ---- PGM and scaling ------------------------------------------------------ */

/* Skip whitespace and '#' comments; returns new position. */
static size_t pgm_skip(const uint8_t *d, size_t n, size_t i)
{
    while (i < n) {
        if (isspace(d[i])) {
            i++;
        } else if (d[i] == '#') {
            while (i < n && d[i] != '\n')
                i++;
        } else {
            break;
        }
    }
    return i;
}

static int pgm_int(const uint8_t *d, size_t n, size_t *i, long *v)
{
    *i = pgm_skip(d, n, *i);
    if (*i >= n || !isdigit(d[*i]))
        return -1;
    long r = 0;
    while (*i < n && isdigit(d[*i])) {
        r = r * 10 + (d[*i] - '0');
        if (r > 100000)
            return -1;
        (*i)++;
    }
    *v = r;
    return 0;
}

int kl_pgm_parse(const uint8_t *data, size_t n, kl_gray_t *out)
{
    out->w = out->h = 0;
    out->px = NULL;
    if (!data || n < 2 || data[0] != 'P' || data[1] != '5')
        return -1;
    size_t i = 2;
    long w, h, mv;
    if (pgm_int(data, n, &i, &w) || pgm_int(data, n, &i, &h) || pgm_int(data, n, &i, &mv))
        return -1;
    if (w < 1 || w > PGM_MAX_SIDE || h < 1 || h > PGM_MAX_SIDE || mv != 255)
        return -1;
    if (i >= n || !isspace(data[i]))
        return -1;
    i++; /* exactly one whitespace byte before the raster */
    size_t need = (size_t)w * (size_t)h;
    if (n - i < need)
        return -1;
    uint8_t *px = malloc(need);
    if (!px)
        return -1;
    memcpy(px, data + i, need);
    out->w = (int)w;
    out->h = (int)h;
    out->px = px;
    return 0;
}

int kl_pgm_load(const char *path, kl_gray_t *out)
{
    out->w = out->h = 0;
    out->px = NULL;
    size_t len = 0;
    char *buf = slurp(path, PGM_MAX_FILE, &len);
    if (!buf)
        return -1;
    int rc = kl_pgm_parse((const uint8_t *)buf, len, out);
    free(buf);
    return rc;
}

void kl_gray_scale(const kl_gray_t *src, uint8_t *dst, int dw, int dh)
{
    for (int y = 0; y < dh; y++) {
        int y0 = (int)((long)y * src->h / dh);
        int y1 = (int)((long)(y + 1) * src->h / dh);
        if (y1 <= y0)
            y1 = y0 + 1;
        for (int x = 0; x < dw; x++) {
            int x0 = (int)((long)x * src->w / dw);
            int x1 = (int)((long)(x + 1) * src->w / dw);
            if (x1 <= x0)
                x1 = x0 + 1;
            unsigned long sum = 0;
            for (int sy = y0; sy < y1; sy++)
                for (int sx = x0; sx < x1; sx++)
                    sum += src->px[(size_t)sy * src->w + sx];
            unsigned long cnt = (unsigned long)(y1 - y0) * (unsigned long)(x1 - x0);
            dst[(size_t)y * dw + x] = (uint8_t)((sum + cnt / 2) / cnt);
        }
    }
}

void kl_gray_free(kl_gray_t *g)
{
    if (!g)
        return;
    free(g->px);
    g->px = NULL;
    g->w = g->h = 0;
}
