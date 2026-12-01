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
#include <strings.h>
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

/* ---- Organize: books and shelves ------------------------------------------- */

#define KL_NAME_LIMIT 200 /* bytes, well inside FAT's 255 UTF-16 units */

static int is_blank(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f';
}

void kl_name_trim(char *s)
{
    if (!s)
        return;
    size_t a = 0, n = strlen(s);
    while (a < n && is_blank(s[a]))
        a++;
    while (n > a && is_blank(s[n - 1]))
        n--;
    memmove(s, s + a, n - a);
    s[n - a] = '\0';
}

const char *kl_name_problem(const char *name)
{
    if (!name || !*name)
        return "Enter a name.";
    if (!strcmp(name, ".") || !strcmp(name, ".."))
        return "A name can't be . or ..";
    for (const unsigned char *p = (const unsigned char *)name; *p; p++)
        if (*p < 0x20 || strchr("\\/:*?\"<>|", *p))
            return "A name can't contain \\ / : * ? \" < > |";
    size_t n = strlen(name);
    if (n > KL_NAME_LIMIT)
        return "That name is too long.";
    if (name[n - 1] == '.')
        return "A name can't end with a dot.";
    return NULL;
}

const char *kl_shelf_name_problem(const char *name)
{
    const char *m = kl_name_problem(name);
    if (m)
        return m;
    size_t n = strlen(name);
    if (name[0] == '.')
        return "A shelf name can't start with a dot.";
    if (n >= 4 && !kl_strcasecmp(name + n - 4, ".sdr"))
        return "A shelf name can't end with .sdr.";
    return NULL;
}

int kl_dir_has_ci(const char *dir, const char *name, const char *except)
{
    DIR *d = opendir(dir);
    if (!d)
        return -1;
    int found = 0;
    struct dirent *e;
    errno = 0;
    while ((e = readdir(d)) != NULL) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
            continue;
        if (kl_strcasecmp(e->d_name, name) == 0 && !(except && !strcmp(e->d_name, except))) {
            found = 1;
            break;
        }
    }
    if (!found && errno)
        found = -1; /* readdir failed: unknown, so taken */
    closedir(d);
    return found;
}

/* 1 if the filesystem's own lookup finds dir/name as an entry other than
 * `self` (an exact name in dir, may be NULL): FAT also folds non-ASCII case.
 * Any doubt counts as taken. */
static int lookup_taken(const char *dir, const char *name, const char *self)
{
    char p[PATH_MAX], q[PATH_MAX];
    struct stat st, ss;
    if (kl_snprintf(p, sizeof p, "%s/%s", dir, name) < 0)
        return 1;
    if (lstat(p, &st) < 0)
        return errno != ENOENT;
    /* found under another spelling of self itself (case-only change on FAT) */
    if (self && kl_snprintf(q, sizeof q, "%s/%s", dir, self) == 0 && lstat(q, &ss) == 0 &&
        ss.st_dev == st.st_dev && ss.st_ino == st.st_ino)
        return 0;
    return 1;
}

/* 1 if name is taken in dir by an entry other than self: a case-insensitive
 * readdir match or a lookup hit. */
static int name_taken(const char *dir, const char *name, const char *self)
{
    return kl_dir_has_ci(dir, name, self) != 0 || lookup_taken(dir, name, self);
}

/* 1 if name is free in dir, 0 if taken, -1 if dir can't be read. */
static int name_free(const char *dir, const char *name)
{
    int ci = kl_dir_has_ci(dir, name, NULL);
    if (ci)
        return ci < 0 ? -1 : 0;
    return !lookup_taken(dir, name, NULL);
}

/* i == 1: name; else "<stem> (i)<.ext>" (the suffix at the end without an
 * extension or with only a leading dot). */
static int suffixed(const char *name, int i, char *out, size_t n)
{
    const char *dot = strrchr(name, '.');
    if (dot == name)
        dot = NULL;
    int stem = (int)(dot ? (size_t)(dot - name) : strlen(name));
    if (i == 1)
        return kl_snprintf(out, n, "%s", name);
    return kl_snprintf(out, n, "%.*s (%d)%s", stem, name, i, dot ? dot : "");
}

/* First free candidate for the file name `name` in dir; with_sdr: its
 * <stem>.sdr must be free too, so a moved sidecar never meets an orphan. */
static int unique_name(const char *dir, const char *name, int with_sdr, char *out, size_t n)
{
    if (!kl_name_valid(name)) {
        errno = EINVAL;
        return -1;
    }
    for (int i = 1; i < 10000; i++) {
        char cand[NAME_MAX + 1], sdr[NAME_MAX + 1];
        if (suffixed(name, i, cand, sizeof cand) < 0 ||
            (with_sdr && kl_sdr_path(cand, sdr, sizeof sdr) < 0)) {
            errno = ENAMETOOLONG;
            return -1;
        }
        int f = name_free(dir, cand);
        if (f > 0 && with_sdr)
            f = name_free(dir, sdr);
        if (f < 0)
            return -1;
        if (f) {
            if (kl_strlcpy(out, cand, n)) {
                errno = ENAMETOOLONG;
                return -1;
            }
            return 0;
        }
    }
    errno = EEXIST;
    return -1;
}

int kl_unique_name(const char *dir, const char *name, char *out, size_t n)
{
    return unique_name(dir, name, 0, out, n);
}

int kl_sdr_path(const char *book, char *out, size_t n)
{
    const char *slash = strrchr(book, '/');
    const char *base = slash ? slash + 1 : book;
    const char *dot = strrchr(base, '.');
    size_t len = dot && dot != base ? (size_t)(dot - book) : strlen(book);
    return kl_snprintf(out, n, "%.*s.sdr", (int)len, book);
}

/* The resolved storage root, its filesystem, and the identity of
 * <root>/kindling (if it exists). */
const char *kl_book_stem_problem(const char *stem)
{
    const char *m = kl_name_problem(stem);
    if (m)
        return m;
    if (stem[0] == '.')
        return "A book name can't start with a dot.";
    return NULL;
}

typedef struct {
    char root[PATH_MAX];
    dev_t dev;
    int has_k;
    dev_t kdev;
    ino_t kino;
} fs_ctx_t;

static int resolve(const char *path, char *out)
{
    char *r = realpath(path, NULL);
    if (!r)
        return -1;
    int bad = kl_strlcpy(out, r, PATH_MAX);
    free(r);
    if (bad) {
        errno = ENAMETOOLONG;
        return -1;
    }
    return 0;
}

static int ctx_init(fs_ctx_t *c, const char *root)
{
    struct stat st, k;
    char kp[PATH_MAX];
    if (!root || root[0] != '/') {
        errno = EINVAL;
        return -1;
    }
    if (resolve(root, c->root) < 0 || stat(c->root, &st) < 0)
        return -1;
    if (!S_ISDIR(st.st_mode)) {
        errno = EINVAL;
        return -1;
    }
    c->dev = st.st_dev;
    /* on FAT this lookup also finds "Kindling", "KINDLING", ... Only a clear
     * "doesn't exist" disables the identity guard: any other failure refuses
     * the operation (fail closed). */
    if (kl_snprintf(kp, sizeof kp, "%s/kindling", c->root) < 0) {
        errno = EPERM;
        return -1;
    }
    c->has_k = stat(kp, &k) == 0;
    if (!c->has_k && errno != ENOENT) {
        errno = EPERM;
        return -1;
    }
    c->kdev = c->has_k ? k.st_dev : 0;
    c->kino = c->has_k ? k.st_ino : 0;
    return 0;
}

/* 1 if a and b are the same file (dev + ino). */
static int same_file(const char *a, const char *b)
{
    struct stat x, y;
    return stat(a, &x) == 0 && stat(b, &y) == 0 && x.st_dev == y.st_dev && x.st_ino == y.st_ino;
}

/* 1 if rdir (resolved, inside c->root) is <root>/kindling or below it: by
 * name, and by identity for every folder from rdir up to the root (FAT's
 * realpath keeps the caller's spelling, "Kindling" would pass a string
 * compare). Doubt counts as protected. */
static int in_kindling(const fs_ctx_t *c, const char *rdir)
{
    char p[PATH_MAX];
    if (kl_path_protected(c->root, rdir))
        return 1;
    if (!c->has_k)
        return 0;
    if (!kl_path_within(c->root, rdir) || kl_strlcpy(p, rdir, sizeof p))
        return 1;
    for (;;) {
        struct stat st;
        if (stat(p, &st) < 0)
            return 1;
        if (st.st_dev == c->kdev && st.st_ino == c->kino)
            return 1;
        if (!strcmp(p, c->root))
            return 0;
        char *s = strrchr(p, '/');
        if (!s || s == p)
            return 1;
        *s = '\0';
    }
}

/* dir must be lexically inside root and not protected, and resolve (rdir) to
 * a real directory inside the resolved root, not in kindling/, on the root's
 * filesystem. */
static int check_dir(const fs_ctx_t *c, const char *root, const char *dir, char *rdir)
{
    struct stat st;
    if (!kl_path_within(root, dir)) {
        errno = EINVAL;
        return -1;
    }
    if (kl_path_protected(root, dir)) {
        errno = EPERM;
        return -1;
    }
    if (resolve(dir, rdir) < 0)
        return -1;
    if (!kl_path_within(c->root, rdir) || in_kindling(c, rdir)) {
        errno = EPERM;
        return -1;
    }
    if (lstat(rdir, &st) < 0)
        return -1;
    if (!S_ISDIR(st.st_mode)) {
        errno = EINVAL;
        return -1;
    }
    if (st.st_dev != c->dev) {
        errno = EXDEV;
        return -1;
    }
    return 0;
}

/* book: a regular file (not a symlink) with a book extension, in a checked
 * folder. rdir = its resolved folder, name = its file name. */
static int check_book(const fs_ctx_t *c, const char *root, const char *book, char *rdir,
                      char *name)
{
    char parent[PATH_MAX], p[PATH_MAX];
    struct stat st;
    if (!kl_path_within(root, book) || !strcmp(root, book) ||
        kl_path_parent(root, book, parent, sizeof parent) < 0) {
        errno = EINVAL;
        return -1;
    }
    if (kl_path_protected(root, book)) {
        errno = EPERM;
        return -1;
    }
    const char *base = strrchr(book, '/') + 1;
    if (!kl_name_valid(base) || kl_format_of(base) == KL_FMT_NONE ||
        kl_strlcpy(name, base, NAME_MAX + 1)) {
        errno = EINVAL;
        return -1;
    }
    if (check_dir(c, root, parent, rdir) < 0)
        return -1;
    if (kl_snprintf(p, sizeof p, "%s/%s", rdir, name) < 0) {
        errno = ENAMETOOLONG;
        return -1;
    }
    if (lstat(p, &st) < 0)
        return -1;
    if (!S_ISREG(st.st_mode)) {
        errno = EINVAL;
        return -1;
    }
    if (st.st_dev != c->dev) {
        errno = EXDEV;
        return -1;
    }
    return 0;
}

/* Rename sdir/sname to ddir/dname (resolved folders) without ever replacing
 * anything: EEXIST if dname is taken there (rename(2) would silently replace
 * a file or an empty folder). A case-only change in one folder goes through a
 * temporary name, because FAT sees both spellings as the same entry; if the
 * second step fails the first is rolled back. */
static int move_entry(const char *sdir, const char *sname, const char *ddir, const char *dname)
{
    char src[PATH_MAX], dst[PATH_MAX], tmp[PATH_MAX], tn[64];
    if (kl_snprintf(src, sizeof src, "%s/%s", sdir, sname) < 0 ||
        kl_snprintf(dst, sizeof dst, "%s/%s", ddir, dname) < 0) {
        errno = ENAMETOOLONG;
        return -1;
    }
    int same_dir = !strcmp(sdir, ddir) || same_file(sdir, ddir);
    if (same_dir && !strcmp(sname, dname))
        return 0;
    if (!same_dir || kl_strcasecmp(sname, dname) != 0) {
        if (name_taken(ddir, dname, NULL)) {
            errno = EEXIST;
            return -1;
        }
        return rename(src, dst);
    }
    /* case-only change */
    if (name_taken(ddir, dname, sname)) {
        errno = EEXIST;
        return -1;
    }
    int i;
    for (i = 0; i < 100; i++) {
        snprintf(tn, sizeof tn, ".kl-rename-%d-%d", (int)getpid(), i);
        if (!name_taken(sdir, tn, NULL))
            break;
    }
    if (i == 100 || kl_snprintf(tmp, sizeof tmp, "%s/%s", sdir, tn) < 0) {
        errno = EEXIST;
        return -1;
    }
    if (rename(src, tmp) < 0)
        return -1;
    int e = EEXIST;
    if (!name_taken(ddir, dname, NULL)) {
        if (rename(tmp, dst) == 0)
            return 0;
        e = errno;
    }
    if (name_taken(sdir, sname, NULL) || rename(tmp, src) < 0)
        fprintf(stderr, "fsops: cannot restore %s, it is kept as %s\n", src, tmp);
    errno = e;
    return -1;
}

/* ---- KOReader sidecars ----
 * KOReader keeps a book's state in <stem>.sdr/metadata.<ext>.lua; books with
 * the same stem in one folder (Dune.epub, Dune.pdf) share the folder. */

enum { SDR_NONE, SDR_OWN, SDR_SHARED, SDR_KEEP };

static void stem_of(const char *name, char *out, size_t n)
{
    const char *dot = strrchr(name, '.');
    size_t l = dot && dot != name ? (size_t)(dot - name) : strlen(name);
    snprintf(out, n, "%.*s", (int)l, name);
}

/* 1 if another book in dir has name's stem (any case); doubt counts as yes. */
static int stem_shared(const char *dir, const char *name)
{
    char stem[NAME_MAX + 1], s[NAME_MAX + 1];
    stem_of(name, stem, sizeof stem);
    DIR *d = opendir(dir);
    if (!d)
        return 1;
    int shared = 0;
    struct dirent *e;
    while (!shared && (e = readdir(d)) != NULL) {
        if (!strcmp(e->d_name, name) || kl_format_of(e->d_name) == KL_FMT_NONE)
            continue;
        stem_of(e->d_name, s, sizeof s);
        shared = !kl_strcasecmp(s, stem);
    }
    closedir(d);
    return shared;
}

/* 1 if the folder only holds files, none of them a book (a real sidecar, not
 * a folder that happens to be called *.sdr). */
static int plain_sidecar(const char *path)
{
    DIR *d = opendir(path);
    if (!d)
        return 0;
    int ok = 1;
    struct dirent *e;
    while (ok && (e = readdir(d)) != NULL) {
        struct stat st;
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
            continue;
        ok = fstatat(dirfd(d), e->d_name, &st, AT_SYMLINK_NOFOLLOW) == 0 && !S_ISDIR(st.st_mode) &&
             kl_format_of(e->d_name) == KL_FMT_NONE;
    }
    closedir(d);
    return ok;
}

/* 1 if the sidecar at path holds KOReader metadata of another extension
 * (metadata.<x>.lua or .lua.old, <x> != the book's extension in any case):
 * KOReader opens more formats than the launcher lists (html, rtf, md, chm, ...),
 * so that file's book shares the folder. Doubt counts as yes. */
static int foreign_metadata(const char *path, const char *name)
{
    const char *ext = strrchr(name, '.') + 1;
    DIR *d = opendir(path);
    if (!d)
        return 1;
    int foreign = 0;
    struct dirent *e;
    while (!foreign && (e = readdir(d)) != NULL) {
        const char *n = e->d_name;
        size_t l = strlen(n);
        if (l < 9 || strncasecmp(n, "metadata.", 9) != 0)
            continue;
        size_t xl;
        if (l >= 13 && !kl_strcasecmp(n + l - 8, ".lua.old"))
            xl = l - 9 - 8;
        else if (l >= 9 + 4 && !kl_strcasecmp(n + l - 4, ".lua"))
            xl = l - 9 - 4;
        else
            continue;
        foreign = !(xl == strlen(ext) && !strncasecmp(n + 9, ext, xl));
    }
    closedir(d);
    return foreign;
}

/* The sidecar of book `name` in rdir: sdr gets its name. SDR_OWN: a plain
 * sidecar folder only this book uses (it may move or go with the book);
 * SDR_SHARED: another book has the same stem; SDR_KEEP: anything else (why
 * says what). */
static int sidecar_state(const fs_ctx_t *c, const char *rdir, const char *name, char *sdr,
                         const char **why)
{
    char p[PATH_MAX];
    struct stat st;
    *why = NULL;
    if (kl_sdr_path(name, sdr, NAME_MAX + 1) < 0 ||
        kl_snprintf(p, sizeof p, "%s/%s", rdir, sdr) < 0 || lstat(p, &st) < 0)
        return SDR_NONE;
    if (!S_ISDIR(st.st_mode) || st.st_dev != c->dev) {
        *why = "not a folder here";
        return SDR_KEEP;
    }
    if (stem_shared(rdir, name) || foreign_metadata(p, name)) {
        *why = "shared with another book";
        return SDR_SHARED;
    }
    if (!plain_sidecar(p)) {
        *why = "holds folders or books";
        return SDR_KEEP;
    }
    return SDR_OWN;
}

/* After the book went from sdir/old to ddir/new: an own sidecar follows it
 * (to <new stem>.sdr); otherwise, or if that fails, it stays and is logged. */
static void finish_sidecar(int state, const char *why, const char *sdir, const char *sdr,
                           const char *ddir, const char *new)
{
    char ns[NAME_MAX + 1];
    if (state == SDR_NONE || kl_sdr_path(new, ns, sizeof ns) < 0)
        return;
    if (!strcmp(sdir, ddir) && !strcmp(sdr, ns))
        return; /* nothing changed */
    if (state != SDR_OWN) {
        fprintf(stderr, "fsops: sidecar %s/%s left in place (%s)\n", sdir, sdr, why);
        return;
    }
    if (move_entry(sdir, sdr, ddir, ns) < 0)
        fprintf(stderr, "fsops: sidecar %s/%s left in place (%s/%s: %s)\n", sdir, sdr, ddir, ns,
                strerror(errno));
}

/* Remove only the book's own metadata.<ext>.lua (and KOReader's .old backup)
 * from a shared sidecar: regular files, extension matched in any case. */
static void delete_shared_metadata(const char *sdrpath, const char *name)
{
    const char *ext = strrchr(name, '.') + 1;
    char m[NAME_MAX + 1], mo[NAME_MAX + 1], victims[2][NAME_MAX + 1];
    int nv = 0;
    if (kl_snprintf(m, sizeof m, "metadata.%s.lua", ext) < 0 ||
        kl_snprintf(mo, sizeof mo, "metadata.%s.lua.old", ext) < 0)
        return;
    DIR *d = opendir(sdrpath);
    if (!d)
        return;
    struct dirent *e;
    while (nv < 2 && (e = readdir(d)) != NULL) {
        struct stat st;
        if ((!kl_strcasecmp(e->d_name, m) || !kl_strcasecmp(e->d_name, mo)) &&
            fstatat(dirfd(d), e->d_name, &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISREG(st.st_mode))
            kl_strlcpy(victims[nv++], e->d_name, NAME_MAX + 1);
    }
    closedir(d);
    for (int i = 0; i < nv; i++) {
        char p[PATH_MAX];
        if (kl_snprintf(p, sizeof p, "%s/%s", sdrpath, victims[i]) == 0 && unlink(p) < 0)
            fprintf(stderr, "fsops: delete %s: %s\n", p, strerror(errno));
    }
}

static int set_out(char *out, size_t n, const char *dir, const char *name)
{
    if (!out)
        return 0;
    if (kl_snprintf(out, n, "%s/%s", dir, name) < 0) {
        errno = ENAMETOOLONG;
        return -1;
    }
    return 0;
}

static int docs_dir(const fs_ctx_t *c, int create, char *docs);

int kl_book_move(const char *root, const char *book, const char *dest_dir, char *out, size_t n)
{
    fs_ctx_t c;
    char rdir[PATH_MAX], rdest[PATH_MAX], name[NAME_MAX + 1], nn[NAME_MAX + 1], sdr[NAME_MAX + 1];
    const char *why;
    if (ctx_init(&c, root) < 0 || check_book(&c, root, book, rdir, name) < 0)
        return -1;
    /* Unshelved without a documents/ folder yet: made like kl_shelf_create does
     * (only <root>/documents, never any other missing folder). */
    char docs[PATH_MAX];
    struct stat st;
    if (kl_snprintf(docs, sizeof docs, "%s/documents", root) == 0 && !strcmp(dest_dir, docs) &&
        lstat(dest_dir, &st) < 0 && errno == ENOENT && docs_dir(&c, 1, docs) < 0)
        return -1;
    if (check_dir(&c, root, dest_dir, rdest) < 0)
        return -1;
    if (!strcmp(rdir, rdest) || same_file(rdir, rdest)) /* already there */
        return out && kl_strlcpy(out, book, n) ? (errno = ENAMETOOLONG, -1) : 0;
    int state = sidecar_state(&c, rdir, name, sdr, &why);
    for (int tries = 0;; tries++) {
        if (unique_name(rdest, name, state == SDR_OWN, nn, sizeof nn) < 0 ||
            set_out(out, n, dest_dir, nn) < 0)
            return -1;
        if (move_entry(rdir, name, rdest, nn) == 0)
            break;
        if (errno != EEXIST || tries >= 2)
            return -1;
    }
    finish_sidecar(state, why, rdir, sdr, rdest, nn);
    return 0;
}

int kl_book_rename(const char *root, const char *book, const char *stem, char *out, size_t n)
{
    fs_ctx_t c;
    char rdir[PATH_MAX], parent[PATH_MAX], name[NAME_MAX + 1], s[PATH_MAX], nn[NAME_MAX + 1],
        sdr[NAME_MAX + 1];
    const char *why;
    if (ctx_init(&c, root) < 0 || check_book(&c, root, book, rdir, name) < 0)
        return -1;
    if (!stem || kl_strlcpy(s, stem, sizeof s)) {
        errno = EINVAL;
        return -1;
    }
    kl_name_trim(s);
    const char *ext = strrchr(name, '.'); /* a book name always has one */
    if (kl_book_stem_problem(s) || kl_snprintf(nn, sizeof nn, "%s%s", s, ext) < 0 ||
        kl_name_problem(nn)) {
        errno = EINVAL;
        return -1;
    }
    if (kl_path_parent(root, book, parent, sizeof parent) < 0 ||
        set_out(out, n, parent, nn) < 0)
        return -1;
    int state = sidecar_state(&c, rdir, name, sdr, &why);
    if (move_entry(rdir, name, rdir, nn) < 0)
        return -1;
    finish_sidecar(state, why, rdir, sdr, rdir, nn);
    return 0;
}

int kl_book_delete(const char *root, const char *book)
{
    fs_ctx_t c;
    char rdir[PATH_MAX], name[NAME_MAX + 1], p[PATH_MAX], sdr[NAME_MAX + 1], sp[PATH_MAX];
    const char *why;
    if (ctx_init(&c, root) < 0 || check_book(&c, root, book, rdir, name) < 0)
        return -1;
    if (kl_snprintf(p, sizeof p, "%s/%s", rdir, name) < 0) {
        errno = ENAMETOOLONG;
        return -1;
    }
    int state = sidecar_state(&c, rdir, name, sdr, &why);
    if (unlink(p) < 0)
        return -1;
    if (state == SDR_NONE || kl_snprintf(sp, sizeof sp, "%s/%s", rdir, sdr) < 0)
        return 0;
    if (state == SDR_OWN) {
        if (kl_delete_path(c.root, sp) < 0)
            fprintf(stderr, "fsops: delete %s: %s\n", sp, strerror(errno));
    } else if (state == SDR_SHARED) {
        delete_shared_metadata(sp, name);
    } else {
        fprintf(stderr, "fsops: sidecar %s kept (%s)\n", sp, why);
    }
    return 0;
}

/* docs = <resolved root>/documents, a real folder on the root's filesystem
 * (created if missing and create is set). */
static int docs_dir(const fs_ctx_t *c, int create, char *docs)
{
    struct stat st;
    if (kl_snprintf(docs, PATH_MAX, "%s/documents", c->root) < 0) {
        errno = ENAMETOOLONG;
        return -1;
    }
    if (lstat(docs, &st) < 0) {
        if (errno != ENOENT || !create)
            return -1;
        if (mkdir(docs, 0755) < 0 && errno != EEXIST)
            return -1;
        if (lstat(docs, &st) < 0)
            return -1;
    }
    if (!S_ISDIR(st.st_mode)) {
        errno = EPERM;
        return -1;
    }
    if (st.st_dev != c->dev) {
        errno = EXDEV;
        return -1;
    }
    return 0;
}

/* Trimmed, acceptable shelf name into out (PATH_MAX). */
static int shelf_name(const char *in, char *out)
{
    if (!in || kl_strlcpy(out, in, PATH_MAX)) {
        errno = EINVAL;
        return -1;
    }
    kl_name_trim(out);
    if (kl_shelf_name_problem(out)) {
        errno = EINVAL;
        return -1;
    }
    return 0;
}

/* path = docs/name, an existing real folder on the root's filesystem. */
static int shelf_path(const fs_ctx_t *c, const char *docs, const char *name, char *path)
{
    struct stat st;
    if (!kl_name_valid(name) || kl_snprintf(path, PATH_MAX, "%s/%s", docs, name) < 0) {
        errno = EINVAL;
        return -1;
    }
    if (lstat(path, &st) < 0)
        return -1;
    if (!S_ISDIR(st.st_mode)) {
        errno = EINVAL;
        return -1;
    }
    if (st.st_dev != c->dev) {
        errno = EXDEV;
        return -1;
    }
    return 0;
}

int kl_shelf_create(const char *root, const char *name)
{
    fs_ctx_t c;
    char nm[PATH_MAX], docs[PATH_MAX], p[PATH_MAX];
    if (ctx_init(&c, root) < 0 || shelf_name(name, nm) < 0 || docs_dir(&c, 1, docs) < 0)
        return -1;
    if (name_taken(docs, nm, NULL)) {
        errno = EEXIST;
        return -1;
    }
    if (kl_snprintf(p, sizeof p, "%s/%s", docs, nm) < 0) {
        errno = ENAMETOOLONG;
        return -1;
    }
    return mkdir(p, 0755); /* never replaces anything */
}

int kl_shelf_rename(const char *root, const char *old, const char *name)
{
    fs_ctx_t c;
    char nm[PATH_MAX], docs[PATH_MAX], p[PATH_MAX];
    if (ctx_init(&c, root) < 0 || shelf_name(name, nm) < 0 || docs_dir(&c, 0, docs) < 0 ||
        shelf_path(&c, docs, old, p) < 0)
        return -1;
    return move_entry(docs, old, docs, nm);
}

/* nftw has no user pointer: the shelf walk state. */
static struct {
    char **v;
    int n, cap, oom;
    size_t base; /* length of the shelf path */
    int kept, removed;
} sw;

/* 1 if rel (below the shelf) goes through a hidden entry or a *.sdr folder:
 * the library doesn't list those books, so they stay where they are. */
static int skipped_rel(const char *rel)
{
    for (const char *p = rel; *p;) {
        while (*p == '/')
            p++;
        const char *e = strchr(p, '/');
        size_t l = e ? (size_t)(e - p) : strlen(p);
        if (l && p[0] == '.')
            return 1;
        if (e && l >= 4 && !strncasecmp(e - 4, ".sdr", 4))
            return 1;
        p += l;
    }
    return 0;
}

static int collect_cb(const char *p, const struct stat *s, int flag, struct FTW *f)
{
    if (f->level == 0 || flag != FTW_F || !S_ISREG(s->st_mode) ||
        kl_format_of(p + f->base) == KL_FMT_NONE || skipped_rel(p + sw.base))
        return 0;
    if (sw.n == sw.cap) {
        int nc = sw.cap ? sw.cap * 2 : 32;
        char **nv = realloc(sw.v, (size_t)nc * sizeof *nv);
        if (!nv) {
            sw.oom = 1;
            return 1;
        }
        sw.v = nv;
        sw.cap = nc;
    }
    if (!(sw.v[sw.n] = strdup(p))) {
        sw.oom = 1;
        return 1;
    }
    sw.n++;
    return 0;
}

static int sweep_cb(const char *p, const struct stat *s, int flag, struct FTW *f)
{
    (void)s;
    if (flag == FTW_DP) {
        if (rmdir(p) == 0 && f->level == 0) /* only empty folders go */
            sw.removed = 1;
        return 0;
    }
    sw.kept++; /* files, symlinks, unreadable folders: never deleted */
    return 0;
}

int kl_shelf_delete(const char *root, const char *name, kl_shelf_del_t *res)
{
    return kl_shelf_delete_cb(root, name, res, NULL, NULL);
}

int kl_shelf_delete_cb(const char *root, const char *name, kl_shelf_del_t *res,
                       kl_moved_fn moved, void *ctx)
{
    fs_ctx_t c;
    char docs[PATH_MAX], shelf[PATH_MAX];
    kl_shelf_del_t r = {0, 0, 0, 0};
    if (res)
        *res = r;
    if (ctx_init(&c, root) < 0 || docs_dir(&c, 0, docs) < 0 || shelf_path(&c, docs, name, shelf) < 0)
        return -1;
    /* 1: collect the books (walk first, move after: the tree changes) */
    memset(&sw, 0, sizeof sw);
    sw.base = strlen(shelf);
    nftw(shelf, collect_cb, 16, FTW_PHYS | FTW_MOUNT | FTW_DEPTH);
    if (sw.oom) {
        for (int i = 0; i < sw.n; i++)
            free(sw.v[i]);
        free(sw.v);
        memset(&sw, 0, sizeof sw);
        errno = ENOMEM;
        return -1;
    }
    char **v = sw.v;
    int nv = sw.n;
    memset(&sw, 0, sizeof sw);
    /* 2: move them, with their sidecars, into documents/ */
    for (int i = 0; i < nv; i++) {
        char out[PATH_MAX];
        if (kl_book_move(c.root, v[i], docs, out, sizeof out) == 0) {
            r.moved++;
            if (moved)
                moved(v[i], out, ctx);
        } else {
            r.failed++;
            fprintf(stderr, "fsops: shelf delete: move %s: %s\n", v[i], strerror(errno));
        }
        free(v[i]);
    }
    free(v);
    /* 3: remove the folders left empty, bottom-up; count what stays */
    nftw(shelf, sweep_cb, 16, FTW_PHYS | FTW_MOUNT | FTW_DEPTH);
    r.kept_files = sw.kept;
    r.removed = sw.removed;
    memset(&sw, 0, sizeof sw);
    if (res)
        *res = r;
    return 0;
}
