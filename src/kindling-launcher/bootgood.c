/* bootgood.c — see bootgood.h. */
#define _GNU_SOURCE
#include "bootgood.h"
#include "paths.h"
#include "util.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

/* Free KiB on the filesystem holding path, -1 if unknown. */
static long long statvfs_free_kb(const char *path)
{
    struct statvfs sv;
    if (statvfs(path, &sv) < 0)
        return -1;
    return (long long)((unsigned long long)sv.f_bavail * sv.f_frsize / 1024);
}

long long (*kl_bootgood_free_kb)(const char *path) = statvfs_free_kb;

void kl_bootgood_init(kl_bootgood_t *b, long long now_ms)
{
    memset(b, 0, sizeof *b);
    b->start_ms = now_ms;
    b->min_ms = KL_BOOTGOOD_MIN_MS;
}

void kl_bootgood_refreshed(kl_bootgood_t *b)
{
    b->refreshed = 1;
}

void kl_bootgood_touched(kl_bootgood_t *b)
{
    b->touched = 1;
}

long long kl_bootgood_wait_ms(const kl_bootgood_t *b, long long now_ms)
{
    if (b->done || !b->refreshed || !b->touched)
        return -1;
    long long left = b->start_ms + b->min_ms - now_ms;
    return left > 0 ? left : 0;
}

static int remove_marker(const char *name)
{
    char p[PATH_MAX];
    kl_snprintf(p, sizeof p, "%s/%s", kl_kindling_dir(), name);
    if (unlink(p) == 0 || errno == ENOENT)
        return 0;
    fprintf(stderr, "kindling-launcher: boot good: cannot remove %s: %s\n", p, strerror(errno));
    return -1;
}

void kl_bootgood_trim_old(void)
{
    char old[PATH_MAX], cur[PATH_MAX];
    struct stat st;
    kl_snprintf(old, sizeof old, "%s/rootfs.ext3.old", kl_kindling_dir());
    if (stat(old, &st) != 0 || !S_ISREG(st.st_mode))
        return;
    /* Still on trial (or the marker could not be removed): .old is the
     * rollback target. */
    kl_snprintf(cur, sizeof cur, "%s/update.trial", kl_kindling_dir());
    if (access(cur, F_OK) == 0)
        return;
    kl_snprintf(cur, sizeof cur, "%s/rootfs.ext3", kl_kindling_dir());
    if (stat(cur, &st) != 0)
        return; /* no running image to size the next update by */
    long long avail = kl_bootgood_free_kb(kl_storage_root());
    if (avail < 0)
        return;
    long long need = (long long)st.st_size / 1024 + KL_BOOTGOOD_ROOM_KB;
    if (avail >= need)
        return;
    if (unlink(old) != 0) {
        fprintf(stderr, "kindling-launcher: bootgood: cannot remove %s: %s\n", old, strerror(errno));
        return;
    }
    sync();
    fprintf(stderr, "kindling-launcher: bootgood: removed rootfs.ext3.old (%lld MB free, the next update needs %lld MB)\n",
            avail / 1024, need / 1024);
}

int kl_bootgood_check(kl_bootgood_t *b, long long now_ms)
{
    if (kl_bootgood_wait_ms(b, now_ms) != 0)
        return 0;
    int rc = remove_marker("boot.attempts");
    rc |= remove_marker("update.trial");
    sync();
    if (rc != 0) {
        /* Retry in 10 s rather than spinning the event loop. */
        b->min_ms = now_ms - b->start_ms + 10000;
        return 0;
    }
    b->done = 1;
    fprintf(stderr, "kindling-launcher: boot good: cleared boot.attempts/update.trial\n");
    kl_bootgood_trim_old();
    return 1;
}
