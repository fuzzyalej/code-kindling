/* Host tests: bootgood.c (boot-loop counter cleared only when the boot is
 * proven good: >= 60 s up, a full refresh, a touch). */
#define _GNU_SOURCE
#include "bootgood.h"
#include "test-harness.h"

#include <errno.h>
#include <ftw.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char tmp[256];

static int rm_cb(const char *p, const struct stat *s, int f, struct FTW *w)
{
    (void)s;
    (void)f;
    (void)w;
    return remove(p);
}

static const char *P(const char *rel)
{
    static char b[4][PATH_MAX];
    static int i;
    i = (i + 1) % 4;
    snprintf(b[i], sizeof b[i], "%s/storage/kindling/%s", tmp, rel);
    return b[i];
}

static void markers(void)
{
    FILE *f = fopen(P("boot.attempts"), "w");
    if (f) {
        fputs("2\n", f);
        fclose(f);
    }
    f = fopen(P("update.trial"), "w");
    if (f)
        fclose(f);
}

static int exists(const char *p)
{
    return access(p, F_OK) == 0;
}

static void test_needs_all_three(void)
{
    kl_bootgood_t b;
    markers();
    kl_bootgood_init(&b, 1000);
    /* nothing yet */
    CHECK_EQ_INT(kl_bootgood_wait_ms(&b, 1000), -1);
    CHECK_EQ_INT(kl_bootgood_check(&b, 1000 + 120000), 0);
    /* refresh only, long uptime: not good (no touch = dead input) */
    kl_bootgood_refreshed(&b);
    CHECK_EQ_INT(kl_bootgood_check(&b, 1000 + 120000), 0);
    CHECK(exists(P("boot.attempts")));
    /* touch only: not good (no refresh = dead display) */
    kl_bootgood_init(&b, 1000);
    kl_bootgood_touched(&b);
    CHECK_EQ_INT(kl_bootgood_check(&b, 1000 + 120000), 0);
    CHECK(exists(P("boot.attempts")));
    /* refresh + touch but only 59.999 s: not yet */
    kl_bootgood_refreshed(&b);
    CHECK_EQ_INT(kl_bootgood_wait_ms(&b, 1000 + 59999), 1);
    CHECK_EQ_INT(kl_bootgood_check(&b, 1000 + 59999), 0);
    CHECK(exists(P("boot.attempts")));
    CHECK(exists(P("update.trial")));
    /* at 60 s: cleared, once */
    CHECK_EQ_INT(kl_bootgood_wait_ms(&b, 1000 + 60000), 0);
    CHECK_EQ_INT(kl_bootgood_check(&b, 1000 + 60000), 1);
    CHECK(!exists(P("boot.attempts")));
    CHECK(!exists(P("update.trial")));
    CHECK_EQ_INT(b.done, 1);
    CHECK_EQ_INT(kl_bootgood_wait_ms(&b, 1000 + 70000), -1);
    markers();
    CHECK_EQ_INT(kl_bootgood_check(&b, 1000 + 70000), 0); /* only once per run */
    CHECK(exists(P("boot.attempts")));
}

static void test_wait_ms(void)
{
    kl_bootgood_t b;
    kl_bootgood_init(&b, 5000);
    CHECK_EQ_INT(b.min_ms, KL_BOOTGOOD_MIN_MS);
    kl_bootgood_touched(&b);
    kl_bootgood_refreshed(&b);
    CHECK_EQ_INT(kl_bootgood_wait_ms(&b, 5000), 60000);
    CHECK_EQ_INT(kl_bootgood_wait_ms(&b, 35000), 30000);
    CHECK_EQ_INT(kl_bootgood_wait_ms(&b, 999999), 0);
}

static void test_missing_markers_ok(void)
{
    kl_bootgood_t b;
    unlink(P("boot.attempts"));
    unlink(P("update.trial"));
    kl_bootgood_init(&b, 0);
    kl_bootgood_touched(&b);
    kl_bootgood_refreshed(&b);
    CHECK_EQ_INT(kl_bootgood_check(&b, 60000), 1);
    CHECK_EQ_INT(b.done, 1);
}

static void test_retry_on_error(void)
{
    if (geteuid() == 0) /* root ignores directory permissions */
        return;
    kl_bootgood_t b;
    markers();
    char dir[PATH_MAX];
    snprintf(dir, sizeof dir, "%s/storage/kindling", tmp);
    chmod(dir, 0555);
    kl_bootgood_init(&b, 0);
    kl_bootgood_touched(&b);
    kl_bootgood_refreshed(&b);
    CHECK_EQ_INT(kl_bootgood_check(&b, 60000), 0);
    CHECK_EQ_INT(b.done, 0);
    /* no busy loop: next attempt 10 s later */
    CHECK_EQ_INT(kl_bootgood_wait_ms(&b, 60000), 10000);
    chmod(dir, 0755);
    CHECK_EQ_INT(kl_bootgood_check(&b, 65000), 0);
    CHECK_EQ_INT(kl_bootgood_check(&b, 70000), 1);
    CHECK(!exists(P("boot.attempts")));
}

int main(void)
{
    snprintf(tmp, sizeof tmp, "%s/kl-bg-XXXXXX", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
    if (!mkdtemp(tmp))
        return 1;
    char d[PATH_MAX];
    snprintf(d, sizeof d, "%s/storage", tmp);
    mkdir(d, 0755);
    setenv("KINDLING_STORAGE", d, 1);
    snprintf(d, sizeof d, "%s/storage/kindling", tmp);
    mkdir(d, 0755);
    printf("test_bootgood\n");
    RUN(test_needs_all_three);
    RUN(test_wait_ms);
    RUN(test_missing_markers_ok);
    RUN(test_retry_on_error);
    nftw(tmp, rm_cb, 16, FTW_DEPTH | FTW_PHYS);
    return TEST_SUMMARY("test_bootgood");
}
