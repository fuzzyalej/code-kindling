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

static const char *const skip_top[] = {"kindling", "system", "extensions", "koreader", "documents"};

int kl_library_add(kl_booklist_t *l, const char *path, const char *reldir, uint64_t size,
                   kl_format_t fmt)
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
    if (!p || !d) {
        free(p);
        free(d);
        return -1;
    }
    kl_book_t *b = &l->v[l->n++];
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
    size_t n = strlen(name);
    if (n >= 4 && kl_strcasecmp(name + n - 4, ".sdr") == 0)
        return 1;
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
            if (f != KL_FMT_NONE && kl_library_add(l, path, rel, (uint64_t)st.st_size, f) < 0 &&
                l->truncated)
                break;
        }
    }
    closedir(d);
}

static int book_cmp(const void *a, const void *b)
{
    const kl_book_t *x = a, *y = b;
    int c = kl_strcasecmp(x->name, y->name);
    if (c)
        return c;
    c = strcmp(x->name, y->name);
    if (c)
        return c;
    return strcmp(x->path, y->path);
}

void kl_library_sort(kl_booklist_t *l)
{
    if (l->n > 1)
        qsort(l->v, (size_t)l->n, sizeof *l->v, book_cmp);
}

void kl_library_free(kl_booklist_t *l)
{
    for (int i = 0; i < l->n; i++) {
        free(l->v[i].path);
        free(l->v[i].dir);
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
