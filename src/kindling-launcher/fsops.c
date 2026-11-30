/* fsops.c — see fsops.h. */
#define _GNU_SOURCE
#include "fsops.h"
#include "util.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

int kl_name_valid(const char *name)
{
    if (!name || !*name || !strcmp(name, ".") || !strcmp(name, ".."))
        return 0;
    return strchr(name, '/') == NULL;
}

int kl_path_within(const char *root, const char *path)
{
    if (!root || !path || path[0] != '/')
        return 0;
    size_t rl = strlen(root);
    if (rl == 1 && root[0] == '/')
        rl = 0; /* root "/" */
    if (strncmp(path, root, rl) != 0)
        return 0;
    if (path[rl] != '\0' && path[rl] != '/')
        return 0;
    /* no ".." / "." components below the root */
    for (const char *p = path + rl; *p;) {
        while (*p == '/')
            p++;
        const char *e = strchr(p, '/');
        size_t l = e ? (size_t)(e - p) : strlen(p);
        if ((l == 1 && p[0] == '.') || (l == 2 && p[0] == '.' && p[1] == '.'))
            return 0;
        p += l;
    }
    return 1;
}

int kl_path_child(const char *root, const char *dir, const char *name, char *out, size_t n)
{
    if (!kl_name_valid(name) || !kl_path_within(root, dir))
        return -1;
    return kl_snprintf(out, n, "%s/%s", strcmp(dir, "/") ? dir : "", name);
}

int kl_path_parent(const char *root, const char *dir, char *out, size_t n)
{
    if (!kl_path_within(root, dir) || !strcmp(root, dir))
        return -1;
    const char *slash = strrchr(dir, '/');
    size_t len = (size_t)(slash - dir);
    if (len == 0)
        len = 1; /* parent is "/" */
    if (len >= n)
        return -1;
    memcpy(out, dir, len);
    out[len] = '\0';
    return kl_path_within(root, out) ? 0 : -1;
}

int kl_path_confined(const char *root, const char *path)
{
    char *rr = realpath(root, NULL), *rp = realpath(path, NULL);
    int ok = rr && rp && kl_path_within(rr, rp);
    free(rr);
    free(rp);
    return ok;
}

void kl_path_display(const char *root, const char *path, char *out, size_t n)
{
    size_t rl = strlen(root);
    if (!kl_path_within(root, path) || !path[rl])
        kl_strlcpy(out, "/", n);
    else
        kl_strlcpy(out, path + rl, n);
}

int kl_path_protected(const char *root, const char *path)
{
    char k[PATH_MAX];
    if (kl_snprintf(k, sizeof k, "%s/kindling", root) < 0)
        return 1;
    return kl_path_within(k, path);
}

void kl_entries_free(kl_entries_t *e)
{
    for (int i = 0; i < e->n; i++)
        free(e->v[i].name);
    free(e->v);
    e->v = NULL;
    e->n = e->cap = 0;
}

static int entry_cmp(const void *a, const void *b)
{
    const kl_entry_t *x = a, *y = b;
    if (x->is_dir != y->is_dir)
        return y->is_dir - x->is_dir;
    int c = kl_strcasecmp(x->name, y->name);
    return c ? c : strcmp(x->name, y->name);
}

int kl_dir_list(const char *dir, kl_entries_t *out)
{
    kl_entries_free(out);
    DIR *d = opendir(dir);
    if (!d)
        return -1;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.')
            continue;
        struct stat st;
        if (fstatat(dirfd(d), de->d_name, &st, AT_SYMLINK_NOFOLLOW) < 0)
            continue;
        kl_entry_t e = {0};
        if (S_ISLNK(st.st_mode)) {
            e.is_link = 1;
            struct stat t;
            if (fstatat(dirfd(d), de->d_name, &t, 0) == 0) {
                e.is_dir = S_ISDIR(t.st_mode);
                e.size = S_ISREG(t.st_mode) ? (uint64_t)t.st_size : 0;
            }
        } else {
            e.is_dir = S_ISDIR(st.st_mode);
            e.size = S_ISREG(st.st_mode) ? (uint64_t)st.st_size : 0;
        }
        if (out->n == out->cap) {
            int nc = out->cap ? out->cap * 2 : 32;
            if (nc > 100000)
                break;
            kl_entry_t *nv = realloc(out->v, (size_t)nc * sizeof *nv);
            if (!nv)
                break;
            out->v = nv;
            out->cap = nc;
        }
        e.name = strdup(de->d_name);
        if (!e.name)
            break;
        out->v[out->n++] = e;
    }
    closedir(d);
    if (out->n > 1)
        qsort(out->v, (size_t)out->n, sizeof *out->v, entry_cmp);
    return out->n;
}

int kl_next_folder_name(const char *dir, char *out, size_t n)
{
    for (int i = 1; i < 1000; i++) {
        char name[32], path[PATH_MAX];
        if (i == 1)
            snprintf(name, sizeof name, "New Folder");
        else
            snprintf(name, sizeof name, "New Folder %d", i);
        if (kl_snprintf(path, sizeof path, "%s/%s", dir, name) < 0)
            return -1;
        struct stat st;
        if (lstat(path, &st) < 0 && errno == ENOENT)
            return kl_strlcpy(out, name, n) ? -1 : 0;
    }
    errno = EEXIST;
    return -1;
}

int kl_make_folder(const char *root, const char *dir, char *out, size_t n)
{
    char path[PATH_MAX];
    if (!kl_path_within(root, dir)) {
        errno = EPERM;
        return -1;
    }
    for (int tries = 0; tries < 3; tries++) {
        if (kl_next_folder_name(dir, out, n) < 0 ||
            kl_path_child(root, dir, out, path, sizeof path) < 0)
            return -1;
        if (mkdir(path, 0755) == 0)
            return 0;
        if (errno != EEXIST)
            return -1;
    }
    return -1;
}

static long cnt_files, cnt_dirs;

static int count_cb(const char *p, const struct stat *s, int flag, struct FTW *f)
{
    (void)p;
    (void)s;
    if (f->level == 0)
        return 0;
    if (flag == FTW_D || flag == FTW_DP)
        cnt_dirs++;
    else
        cnt_files++;
    return 0;
}

void kl_count_tree(const char *path, long *files, long *dirs)
{
    cnt_files = cnt_dirs = 0;
    nftw(path, count_cb, 16, FTW_PHYS | FTW_MOUNT);
    *files = cnt_files;
    *dirs = cnt_dirs;
}

static int rm_cb(const char *p, const struct stat *s, int flag, struct FTW *f)
{
    (void)s;
    (void)f;
    if (flag == FTW_DP)
        return rmdir(p) < 0 ? -1 : 0;
    if (flag == FTW_DNR || flag == FTW_NS)
        return -1;
    return unlink(p) < 0 ? -1 : 0;
}

int kl_delete_path(const char *root, const char *path)
{
    if (!kl_path_within(root, path) || !strcmp(root, path)) {
        errno = EINVAL;
        return -1;
    }
    if (kl_path_protected(root, path)) {
        errno = EPERM;
        return -1;
    }
    /* The containing directory must really be inside the root (a symlinked
     * parent could otherwise redirect us outside). */
    char parent[PATH_MAX];
    if (kl_path_parent(root, path, parent, sizeof parent) < 0 || !kl_path_confined(root, parent)) {
        errno = EPERM;
        return -1;
    }
    struct stat st;
    if (lstat(path, &st) < 0)
        return -1;
    if (!S_ISDIR(st.st_mode))
        return unlink(path); /* files, and symlinks themselves */
    if (!kl_path_confined(root, path)) {
        errno = EPERM;
        return -1;
    }
    return nftw(path, rm_cb, 16, FTW_DEPTH | FTW_PHYS | FTW_MOUNT) == 0 ? 0 : -1;
}
