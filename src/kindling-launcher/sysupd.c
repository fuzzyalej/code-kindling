/* sysupd.c — see sysupd.h. */
#define _GNU_SOURCE
#include "sysupd.h"

#include "exec.h"
#include "paths.h"
#include "util.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* ---- install update ---- */

static int is_regular(const char *path, struct stat *st)
{
    struct stat tmp;
    if (!st)
        st = &tmp;
    return stat(path, st) == 0 && S_ISREG(st->st_mode);
}

int kl_md5_parse(const char *text, char hex[33])
{
    if (!text)
        return -1;
    while (*text == ' ' || *text == '\t')
        text++;
    for (int i = 0; i < 32; i++) {
        if (!isxdigit((unsigned char)text[i]))
            return -1;
    }
    char end = text[32];
    if (end != '\0' && end != ' ' && end != '\t' && end != '\n' && end != '\r')
        return -1;
    for (int i = 0; i < 32; i++)
        hex[i] = (char)tolower((unsigned char)text[i]);
    hex[32] = '\0';
    return 0;
}

/* Read a .md5 file and parse it; 0 / -1. */
static int md5_file(const char *path, char hex[33])
{
    char buf[256];
    if (kl_read_file(path, buf, sizeof buf) < 0)
        return -1;
    return kl_md5_parse(buf, hex);
}

int kl_update_probe(const char *kindling_dir, kl_update_t *u)
{
    memset(u, 0, sizeof *u);
    char p[PATH_MAX];
    struct stat st;
    snprintf(p, sizeof p, "%s/update/rootfs.ext3", kindling_dir);
    if (stat(p, &st) < 0) {
        if (errno != ENOENT && errno != ENOTDIR)
            return -1;
    } else if (S_ISREG(st.st_mode)) {
        u->present = 1;
        u->size = (uint64_t)st.st_size;
        u->mtime = st.st_mtime;
    }
    snprintf(p, sizeof p, "%s/update/rootfs.ext3.md5", kindling_dir);
    if (is_regular(p, NULL)) {
        u->has_md5 = 1;
        if (md5_file(p, u->md5) < 0)
            u->md5[0] = '\0';
    }
    snprintf(p, sizeof p, "%s/update/emergency.sh", kindling_dir);
    u->has_emergency = is_regular(p, NULL);
    return 0;
}

int kl_ext_magic_ok(const char *path)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return 0;
    unsigned char m[2];
    ssize_t r = pread(fd, m, 2, 1080);
    close(fd);
    return r == 2 && m[0] == 0x53 && m[1] == 0xEF;
}

/* Copy src to dst (created 0755, truncated), fsync. 0 / -1 (errno). */
static int copy_file_sync(const char *src, const char *dst)
{
    int in = open(src, O_RDONLY | O_CLOEXEC);
    if (in < 0)
        return -1;
    int out = open(dst, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0755);
    if (out < 0) {
        int e = errno;
        close(in);
        errno = e;
        return -1;
    }
    char buf[8192];
    int rc = 0;
    for (;;) {
        ssize_t r = read(in, buf, sizeof buf);
        if (r < 0 && errno == EINTR)
            continue;
        if (r < 0) {
            rc = -1;
            break;
        }
        if (r == 0)
            break;
        for (ssize_t off = 0; off < r;) {
            ssize_t w = write(out, buf + off, (size_t)(r - off));
            if (w < 0 && errno == EINTR)
                continue;
            if (w <= 0) {
                rc = -1;
                break;
            }
            off += w;
        }
        if (rc < 0)
            break;
    }
    if (rc == 0 && fsync(out) < 0)
        rc = -1;
    int e = errno;
    close(in);
    if (close(out) < 0 && rc == 0) {
        rc = -1;
        e = errno;
    }
    errno = e;
    return rc;
}

/* Install upd/emergency.sh over <root>/emergency.sh the way deploy.sh does.
 * 0 / -1 with msg. */
static int install_emergency(const char *root, const char *src, char *msg, size_t n)
{
    char out[512];
    const char *sh = kl_env("KINDLING_SH", "sh");
    const char *argv[] = {sh, "-n", src, NULL};
    int rc = kl_run(argv, out, sizeof out, 10000);
    if (rc != 0) {
        kl_rstrip(out);
        snprintf(msg, n, "kindling/update/emergency.sh has a syntax error%s%s. Nothing was changed.",
                 out[0] ? ": " : "", out);
        return -1;
    }
    char tmp[PATH_MAX], dst[PATH_MAX];
    snprintf(tmp, sizeof tmp, "%s/emergency.sh.new", root);
    snprintf(dst, sizeof dst, "%s/emergency.sh", root);
    if (copy_file_sync(src, tmp) < 0) {
        snprintf(msg, n, "Could not copy emergency.sh: %s. Nothing was changed.", strerror(errno));
        unlink(tmp);
        return -1;
    }
    chmod(tmp, 0755); /* vfat: no modes, ignored */
    if (rename(tmp, dst) < 0) {
        snprintf(msg, n, "Could not install emergency.sh: %s. Nothing was changed.", strerror(errno));
        unlink(tmp);
        return -1;
    }
    return 0;
}

int kl_update_stage(const char *storage_root, char *msg, size_t n)
{
    char img[PATH_MAX], md5p[PATH_MAX], em[PATH_MAX], dst[PATH_MAX];
    snprintf(img, sizeof img, "%s/kindling/update/rootfs.ext3", storage_root);
    snprintf(md5p, sizeof md5p, "%s/kindling/update/rootfs.ext3.md5", storage_root);
    snprintf(em, sizeof em, "%s/kindling/update/emergency.sh", storage_root);
    snprintf(dst, sizeof dst, "%s/kindling/rootfs.ext3.new", storage_root);
    msg[0] = '\0';

    struct stat st;
    if (!is_regular(img, &st)) {
        snprintf(msg, n, "There is no rootfs.ext3 in kindling/update/.");
        return -1;
    }
    if ((uint64_t)st.st_size < KL_UPDATE_MIN_BYTES) {
        char sz[32];
        kl_human_size((uint64_t)st.st_size, sz, sizeof sz);
        snprintf(msg, n, "rootfs.ext3 is too small (%s) to be a system image. Nothing was changed.", sz);
        return -1;
    }
    if (!kl_ext_magic_ok(img)) {
        snprintf(msg, n, "rootfs.ext3 is not a Code Kindling image (no ext2/3 file system). "
                         "Nothing was changed.");
        return -1;
    }
    if (is_regular(md5p, NULL)) {
        char want[33], got[33], out[256];
        if (md5_file(md5p, want) < 0) {
            snprintf(msg, n, "The checksum file rootfs.ext3.md5 can't be read (no MD5 in it). "
                             "Nothing was changed.");
            return -1;
        }
        const char *argv[] = {kl_env("KINDLING_MD5SUM", "md5sum"), img, NULL};
        int rc = kl_run(argv, out, sizeof out, KL_UPDATE_MD5_MS);
        if (rc != 0 || kl_md5_parse(out, got) < 0) {
            snprintf(msg, n, "Could not compute the checksum of rootfs.ext3. Nothing was changed.");
            return -1;
        }
        if (strcmp(want, got) != 0) {
            snprintf(msg, n, "The checksum doesn't match rootfs.ext3.md5: the copy is incomplete "
                             "or damaged. Copy it again. Nothing was changed.");
            return -1;
        }
    }
    int has_em = is_regular(em, NULL);
    if (has_em && install_emergency(storage_root, em, msg, n) < 0)
        return -1;
    if (rename(img, dst) < 0) {
        snprintf(msg, n, "Could not move rootfs.ext3 into place: %s.%s", strerror(errno),
                 has_em ? " (emergency.sh was updated.)" : "");
        return -1;
    }
    unlink(md5p);
    if (has_em)
        unlink(em);
    sync();
    return 0;
}

/* ---- scripts ---- */

static int name_cmp(const void *a, const void *b)
{
    return kl_natcmp(*(char *const *)a, *(char *const *)b);
}

void kl_names_free(char **names, int n)
{
    if (!names)
        return;
    for (int i = 0; i < n; i++)
        free(names[i]);
    free(names);
}

int kl_scripts_list(const char *kindling_dir, char ***names, int max)
{
    *names = NULL;
    char dir[PATH_MAX];
    snprintf(dir, sizeof dir, "%s/scripts", kindling_dir);
    DIR *d = opendir(dir);
    if (!d)
        return errno == ENOENT || errno == ENOTDIR ? 0 : -1;
    char **v = NULL;
    int n = 0, cap = 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        size_t len = strlen(e->d_name);
        if (len <= 3 || strcmp(e->d_name + len - 3, ".sh") != 0 || e->d_name[0] == '.')
            continue;
        char p[PATH_MAX];
        if (kl_snprintf(p, sizeof p, "%s/%s", dir, e->d_name) < 0 || !is_regular(p, NULL))
            continue;
        if (n == cap) {
            int nc = cap ? cap * 2 : 16;
            char **nv = realloc(v, (size_t)nc * sizeof *nv);
            if (!nv)
                break;
            v = nv;
            cap = nc;
        }
        if (!(v[n] = strdup(e->d_name)))
            break;
        n++;
    }
    closedir(d);
    if (n == 0) {
        free(v);
        return 0;
    }
    qsort(v, (size_t)n, sizeof *v, name_cmp);
    while (n > max && n > 0)
        free(v[--n]); /* the first max in natural order */
    if (n == 0) {
        free(v);
        return 0;
    }
    *names = v;
    return n;
}

/* ---- log tails ---- */

char *kl_read_tail(const char *path, size_t max, size_t *len)
{
    *len = 0;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return NULL;
    struct stat st;
    if (fstat(fd, &st) < 0) {
        close(fd);
        return NULL;
    }
    /* a log may grow while we read: never take more than max */
    uint64_t size = S_ISREG(st.st_mode) ? (uint64_t)st.st_size : 0;
    off_t start = size > max ? (off_t)(size - max) : 0;
    size_t want = size > max ? max : (size_t)size;
    char *buf = malloc(want + 1);
    if (!buf) {
        close(fd);
        return NULL;
    }
    /* one byte before the tail tells whether it starts a line */
    char before = '\n';
    if (start > 0 && pread(fd, &before, 1, start - 1) != 1)
        before = '\n';
    size_t got = 0;
    while (got < want) {
        ssize_t r = pread(fd, buf + got, want - got, start + (off_t)got);
        if (r < 0 && errno == EINTR)
            continue;
        if (r <= 0)
            break;
        got += (size_t)r;
    }
    close(fd);
    size_t from = 0;
    if (before != '\n') {
        char *nl = memchr(buf, '\n', got);
        if (nl)
            from = (size_t)(nl - buf) + 1; /* drop the partial first line */
    }
    memmove(buf, buf + from, got - from);
    *len = got - from;
    buf[*len] = '\0';
    return buf;
}
