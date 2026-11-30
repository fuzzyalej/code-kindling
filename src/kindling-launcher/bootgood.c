/* bootgood.c — see bootgood.h. */
#define _GNU_SOURCE
#include "bootgood.h"
#include "paths.h"
#include "util.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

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
    return 1;
}
