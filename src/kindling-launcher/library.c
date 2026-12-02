/* library.c — see library.h. */
#define _GNU_SOURCE
#include "library.h"

#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const char *const skip_top[] = {"kindling", "system", "extensions", "documents"};

int kl_shelf_of(const char *reldir, char *out, size_t n)
{
    if (strncmp(reldir, "documents/", 10) != 0 || !reldir[10])
        return 0;
    size_t len = strcspn(reldir + 10, "/");
    if (len == 0 || len >= n)
        return 0;
    memcpy(out, reldir + 10, len);
    out[len] = '\0';
    return 1;
}

const char *kl_book_display(const kl_book_t *b, char *buf, size_t n)
{
    if (b->title) {
        kl_strlcpy(buf, b->title, n);
        return buf;
    }
    kl_strlcpy(buf, b->name, n);
    char *dot = strrchr(buf, '.');
    if (dot && dot != buf)
        *dot = '\0';
    return buf;
}

static int set_str(char **dst, const char *s)
{
    char *c = (s && *s) ? strdup(s) : NULL;
    if (s && *s && !c)
        return -1;
    free(*dst);
    *dst = c;
    return 0;
}

int kl_book_set_meta(kl_book_t *b, const char *title, const char *author)
{
    if (set_str(&b->title, title) < 0 || set_str(&b->author, author) < 0)
        return -1;
    return 0;
}

int kl_book_matches(const kl_book_t *b, const char *query)
{
    char q[256];
    kl_strlcpy(q, query ? query : "", sizeof q);
    char *s = q;
    while (*s == ' ' || *s == '\t')
        s++;
    size_t len = strlen(s);
    while (len && (s[len - 1] == ' ' || s[len - 1] == '\t'))
        s[--len] = '\0';
    if (!*s)
        return 1;
    return (b->title && kl_icontains(b->title, s)) || (b->author && kl_icontains(b->author, s)) ||
           kl_icontains(b->name, s);
}

int kl_library_find(const kl_booklist_t *l, const char *path)
{
    for (int i = 0; i < l->n; i++)
        if (strcmp(l->v[i].path, path) == 0)
            return i;
    return -1;
}

int kl_library_filter(const kl_booklist_t *l, const char *shelf, int unshelved,
                      const char *query, kl_view_t *out)
{
    out->v = NULL;
    out->n = out->cap = 0;
    if (l->n > 0) {
        out->v = malloc((size_t)l->n * sizeof *out->v);
        if (!out->v)
            return -1;
        out->cap = l->n;
    }
    for (int i = 0; i < l->n; i++) {
        const kl_book_t *b = &l->v[i];
        if (shelf ? !(b->shelf && strcmp(b->shelf, shelf) == 0) : (unshelved && b->shelf))
            continue;
        if (kl_book_matches(b, query))
            out->v[out->n++] = i;
    }
    return out->n;
}

void kl_view_free(kl_view_t *v)
{
    free(v->v);
    v->v = NULL;
    v->n = v->cap = 0;
}

static int name_cmp(const void *a, const void *b)
{
    return kl_natcmp(*(char *const *)a, *(char *const *)b);
}

int kl_shelves_load(const char *root, const kl_booklist_t *l, kl_shelves_t *out)
{
    memset(out, 0, sizeof *out);
    for (int i = 0; i < l->n; i++)
        if (!l->v[i].shelf)
            out->unshelved++;
    char docs[PATH_MAX];
    if (kl_snprintf(docs, sizeof docs, "%s/documents", root) < 0)
        return 0;
    DIR *d = opendir(docs);
    if (!d)
        return 0;
    int cap = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.')
            continue;
        struct stat st;
        if (fstatat(dirfd(d), e->d_name, &st, AT_SYMLINK_NOFOLLOW) < 0 || !S_ISDIR(st.st_mode))
            continue;
        if (out->n == cap) {
            int nc = cap ? cap * 2 : 16;
            char **nn = realloc(out->name, (size_t)nc * sizeof *nn);
            if (!nn)
                goto oom;
            out->name = nn;
            cap = nc;
        }
        char *s = strdup(e->d_name);
        if (!s)
            goto oom;
        out->name[out->n++] = s;
    }
    closedir(d);
    if (out->n > 1)
        qsort(out->name, (size_t)out->n, sizeof *out->name, name_cmp);
    if (out->n) {
        out->count = calloc((size_t)out->n, sizeof *out->count);
        if (!out->count) {
            kl_shelves_free(out);
            return -1;
        }
        for (int i = 0; i < l->n; i++)
            for (int j = 0; l->v[i].shelf && j < out->n; j++)
                if (strcmp(l->v[i].shelf, out->name[j]) == 0) {
                    out->count[j]++;
                    break;
                }
    }
    return out->n;
oom:
    closedir(d);
    kl_shelves_free(out);
    return -1;
}

void kl_shelves_free(kl_shelves_t *s)
{
    for (int i = 0; i < s->n; i++)
        free(s->name[i]);
    free(s->name);
    free(s->count);
    memset(s, 0, sizeof *s);
}

int kl_library_add(kl_booklist_t *l, const char *path, const char *reldir, uint64_t size,
                   int64_t mtime, kl_format_t fmt)
{
    if (l->n >= KL_LIB_MAX_BOOKS) {
        l->truncated = 1;
        return -1;
    }
    if (l->n == l->cap) {
        int nc = l->cap ? l->cap * 2 : 64;
        kl_book_t *nv = realloc(l->v, (size_t)nc * sizeof *nv);
        if (!nv)
            return -1;
        l->v = nv;
        l->cap = nc;
    }
    char *p = strdup(path);
    char *d = strdup(reldir ? reldir : "");
    char sh[PATH_MAX];
    char *s = kl_shelf_of(reldir ? reldir : "", sh, sizeof sh) ? strdup(sh) : NULL;
    if (!p || !d || (!s && kl_shelf_of(reldir ? reldir : "", sh, sizeof sh))) {
        free(p);
        free(d);
        free(s);
        return -1;
    }
    kl_book_t *b = &l->v[l->n++];
    memset(b, 0, sizeof *b);
    b->shelf = s;
    b->mtime = mtime;
    b->path = p;
    const char *slash = strrchr(p, '/');
    b->name = slash ? slash + 1 : p;
    b->dir = d;
    b->size = size;
    b->fmt = fmt;
    return 0;
}

static int skipped_dir(const char *name, int depth)
{
    if (depth == 0)
        for (size_t i = 0; i < KL_ARRAY_LEN(skip_top); i++)
            if (strcmp(name, skip_top[i]) == 0)
                return 1;
    return 0;
}

/* dir: absolute path, rel: relative to the storage root ("" = root). */
static void scan_dir(kl_booklist_t *l, const char *dir, const char *rel, int depth, int is_root)
{
    DIR *d = opendir(dir);
    if (!d)
        return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.')
            continue; /* ".", "..", hidden */
        char path[PATH_MAX];
        if (kl_snprintf(path, sizeof path, "%s/%s", dir, e->d_name) < 0)
            continue;
        struct stat st;
        if (fstatat(dirfd(d), e->d_name, &st, AT_SYMLINK_NOFOLLOW) < 0)
            continue;
        if (S_ISDIR(st.st_mode)) {
            if (depth >= KL_LIB_MAX_DEPTH || skipped_dir(e->d_name, is_root ? 0 : 1))
                continue;
            char sub[PATH_MAX];
            if (kl_snprintf(sub, sizeof sub, "%s%s%s", rel, *rel ? "/" : "", e->d_name) < 0)
                continue;
            scan_dir(l, path, sub, depth + 1, 0);
        } else if (S_ISREG(st.st_mode)) {
            kl_format_t f = kl_format_of(e->d_name);
            if (f != KL_FMT_NONE && kl_library_add(l, path, rel, (uint64_t)st.st_size,
                                              (int64_t)st.st_mtime, f) < 0 &&
                l->truncated)
                break;
        }
    }
    closedir(d);
}

int64_t kl_book_read_at(const kl_book_t *b, const char *root)
{
    char f[PATH_MAX];
    struct stat st;
    if (b->key[0] && root &&
        kl_snprintf(f, sizeof f, "%s/kindling/reader/%s.pos", root, b->key) == 0 &&
        stat(f, &st) == 0 && S_ISREG(st.st_mode))
        return (int64_t)st.st_mtime;
    return 0;
}

void kl_library_recency(kl_booklist_t *l, const char *root)
{
    for (int i = 0; i < l->n; i++)
        l->v[i].read_at = kl_book_read_at(&l->v[i], root);
}

int kl_book_cmp(const kl_book_t *x, const kl_book_t *y)
{
    if ((x->read_at != 0) != (y->read_at != 0))
        return x->read_at ? -1 : 1;
    if (x->read_at != y->read_at)
        return x->read_at > y->read_at ? -1 : 1;
    if (x->mtime != y->mtime)
        return x->mtime > y->mtime ? -1 : 1;
    char dx[PATH_MAX], dy[PATH_MAX];
    int c = kl_natcmp(kl_book_display(x, dx, sizeof dx), kl_book_display(y, dy, sizeof dy));
    if (c)
        return c;
    return strcmp(x->path, y->path);
}

static int book_qcmp(const void *a, const void *b)
{
    return kl_book_cmp(a, b);
}

void kl_library_sort(kl_booklist_t *l)
{
    if (l->n > 1)
        qsort(l->v, (size_t)l->n, sizeof *l->v, book_qcmp);
}

void kl_library_free(kl_booklist_t *l)
{
    for (int i = 0; i < l->n; i++) {
        free(l->v[i].path);
        free(l->v[i].dir);
        free(l->v[i].shelf);
        free(l->v[i].title);
        free(l->v[i].author);
    }
    free(l->v);
    l->v = NULL;
    l->n = l->cap = 0;
    l->truncated = 0;
}

int kl_library_scan(const char *root, kl_booklist_t *l)
{
    kl_library_free(l);
    scan_dir(l, root, "", 0, 1);
    char docs[PATH_MAX];
    struct stat st;
    if (kl_snprintf(docs, sizeof docs, "%s/documents", root) == 0 &&
        lstat(docs, &st) == 0 && S_ISDIR(st.st_mode))
        scan_dir(l, docs, "documents", 0, 0);
    kl_library_sort(l);
    return l->n;
}
