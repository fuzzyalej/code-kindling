/* Host tests: background jobs (exec.c kl_job_*) and the System group's file
 * logic (sysupd.c: update checks and staging, scripts list, log tails). */
#define _GNU_SOURCE
#include "exec.h"
#include "sysupd.h"
#include "util.h"
#include "test-harness.h"

#include <errno.h>
#include <ftw.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <time.h>
#include <unistd.h>

#define CHECK_EQ_STR(a, b)                                                       \
    do {                                                                         \
        const char *th_x = (a), *th_y = (b);                                     \
        th_checks++;                                                             \
        if (!th_x || !th_y || strcmp(th_x, th_y) != 0) {                         \
            th_failures++;                                                       \
            fprintf(stderr, "%s:%d: CHECK_EQ_STR failed: \"%s\" vs \"%s\"\n",     \
                    __FILE__, __LINE__, th_x ? th_x : "(null)", th_y ? th_y : "(null)"); \
        }                                                                        \
    } while (0)

static char tmp[256];

static int rm_cb(const char *p, const struct stat *s, int f, struct FTW *w)
{
    (void)s;
    (void)f;
    (void)w;
    return remove(p);
}

static void rm_tree(const char *path)
{
    nftw(path, rm_cb, 16, FTW_DEPTH | FTW_PHYS);
}

static const char *P(const char *rel)
{
    static char b[8][PATH_MAX];
    static int i;
    i = (i + 1) % 8;
    snprintf(b[i], sizeof b[i], "%s/%s", tmp, rel);
    return b[i];
}

static void put(const char *path, const char *text)
{
    kl_write_file_atomic(path, text, strlen(text));
}

static int exists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0;
}

static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* Poll until done or ms elapsed; 1 done. */
static int run_until_done(kl_job_t *j, int ms)
{
    long long end = now_ms() + ms;
    while (now_ms() < end)
        if (kl_job_poll(j, 50))
            return 1;
    return 0;
}

/* ---- S1: background jobs ---- */

static void test_job_ok(void)
{
    kl_job_t j;
    const char *argv[] = {"sh", "-c", "echo hi; exit 3", NULL};
    CHECK_EQ_INT(kl_job_start(&j, argv, NULL, 1024, 5000), 0);
    CHECK(run_until_done(&j, 3000));
    CHECK_EQ_INT(j.done, 1);
    CHECK_EQ_INT(j.status, 3);
    CHECK_EQ_INT(j.len, 3);
    CHECK(j.buf && memcmp(j.buf, "hi\n", 3) == 0);
    CHECK_EQ_INT(j.truncated, 0);
    kl_job_free(&j);
}

static void test_job_cwd(void)
{
    kl_job_t j;
    const char *argv[] = {"pwd", NULL};
    CHECK_EQ_INT(kl_job_start(&j, argv, tmp, 1024, 5000), 0);
    CHECK(run_until_done(&j, 3000));
    char want[PATH_MAX], got[PATH_MAX];
    CHECK(realpath(tmp, want) != NULL);
    snprintf(got, sizeof got, "%.*s", (int)(j.len ? j.len - 1 : 0), j.buf ? j.buf : "");
    CHECK_EQ_STR(got, want);
    kl_job_free(&j);
}

static void test_job_timeout_kills_group(void)
{
    char cmd[PATH_MAX + 64];
    snprintf(cmd, sizeof cmd, "sleep 300 & echo $! > %s; sleep 300", P("child.pid"));
    const char *argv[] = {"sh", "-c", cmd, NULL};
    kl_job_t j;
    long long t0 = now_ms();
    CHECK_EQ_INT(kl_job_start(&j, argv, NULL, 1024, 300), 0);
    CHECK(run_until_done(&j, 2000));
    CHECK(now_ms() - t0 < 2000);
    CHECK_EQ_INT(j.status, KL_RUN_TIMEOUT);
    usleep(100000); /* the orphaned child is reaped by init */
    char buf[32] = "";
    kl_read_file(P("child.pid"), buf, sizeof buf);
    long child = atol(buf);
    CHECK(child > 0);
    errno = 0;
    CHECK(child > 0 && kill((pid_t)child, 0) == -1 && errno == ESRCH);
    kl_job_free(&j);
}

static void test_job_output_capped(void)
{
    const char *argv[] = {"sh", "-c", "yes | head -c 200000", NULL};
    kl_job_t j;
    CHECK_EQ_INT(kl_job_start(&j, argv, NULL, 65536, 5000), 0);
    CHECK(run_until_done(&j, 3000));
    CHECK_EQ_INT(j.len, 65536);
    CHECK_EQ_INT(j.truncated, 1);
    CHECK_EQ_INT(j.status, 0);
    kl_job_free(&j);
}

static void test_job_kill(void)
{
    const char *argv[] = {"sleep", "300", NULL};
    kl_job_t j;
    CHECK_EQ_INT(kl_job_start(&j, argv, NULL, 1024, -1), 0);
    CHECK_EQ_INT(kl_job_poll(&j, 0), 0);
    kl_job_kill(&j);
    CHECK_EQ_INT(j.done, 1);
    CHECK_EQ_INT(j.status, 137);
    kl_job_free(&j);
}

static void test_job_exec_failed(void)
{
    const char *argv[] = {"/nonexistent/kl-no-such-cmd", NULL};
    kl_job_t j;
    CHECK_EQ_INT(kl_job_start(&j, argv, NULL, 1024, 5000), 0);
    CHECK(run_until_done(&j, 3000));
    CHECK_EQ_INT(j.status, KL_RUN_EXEC_FAILED);
    kl_job_free(&j);
}


/* ---- S2: install update ---- */

/* R = tmp/R: a storage root with kindling/update/. */
static void fresh_root(void)
{
    rm_tree(P("R"));
    mkdir(P("R"), 0755);
    mkdir(P("R/kindling"), 0755);
    mkdir(P("R/kindling/update"), 0755);
}

/* size bytes of a repeating pattern; the ext magic at 1080 if magic. */
static void make_image(const char *path, size_t size, int magic)
{
    FILE *f = fopen(path, "wb");
    if (!f)
        return;
    for (size_t i = 0; i < size; i++) {
        int c = magic ? (int)((i * 7) & 0xff) : 0;
        if (magic && i == 1080)
            c = 0x53;
        else if (magic && i == 1081)
            c = 0xEF;
        fputc(c, f);
    }
    fclose(f);
}

static int same_file(const char *a, const char *b)
{
    FILE *fa = fopen(a, "rb"), *fb = fopen(b, "rb");
    int same = fa && fb;
    while (same) {
        int ca = fgetc(fa), cb = fgetc(fb);
        if (ca != cb)
            same = 0;
        if (ca == EOF || cb == EOF)
            break;
    }
    if (fa)
        fclose(fa);
    if (fb)
        fclose(fb);
    return same;
}

/* The real md5 of path, via the host md5sum. */
static void host_md5(const char *path, char hex[33])
{
    char cmd[PATH_MAX + 32];
    snprintf(cmd, sizeof cmd, "md5sum '%s'", path);
    FILE *p = popen(cmd, "r");
    hex[0] = '\0';
    if (p) {
        char line[256] = "";
        if (fgets(line, sizeof line, p))
            kl_md5_parse(line, hex);
        pclose(p);
    }
}

static void test_md5_parse(void)
{
    char hex[33];
    CHECK_EQ_INT(kl_md5_parse("D41D8CD98F00B204E9800998ECF8427E  rootfs.ext3\n", hex), 0);
    CHECK_EQ_STR(hex, "d41d8cd98f00b204e9800998ecf8427e");
    CHECK_EQ_INT(kl_md5_parse("  d41d8cd98f00b204e9800998ecf8427e", hex), 0);
    CHECK_EQ_STR(hex, "d41d8cd98f00b204e9800998ecf8427e");
    CHECK_EQ_INT(kl_md5_parse("xyz", hex), -1);
    CHECK_EQ_INT(kl_md5_parse("d41d8cd98f00b204e9800998ecf8427", hex), -1);   /* 31 digits */
    CHECK_EQ_INT(kl_md5_parse("d41d8cd98f00b204e9800998ecf8427e0", hex), -1); /* 33 */
    CHECK_EQ_INT(kl_md5_parse("", hex), -1);
}

static void test_update_probe(void)
{
    fresh_root();
    kl_update_t u;
    CHECK_EQ_INT(kl_update_probe(P("R/kindling"), &u), 0);
    CHECK_EQ_INT(u.present, 0);
    CHECK_EQ_INT(u.has_md5, 0);
    CHECK_EQ_INT(u.has_emergency, 0);
    make_image(P("R/kindling/update/rootfs.ext3"), 2097152, 1);
    put(P("R/kindling/update/rootfs.ext3.md5"), "D41D8CD98F00B204E9800998ECF8427E  rootfs.ext3\n");
    put(P("R/kindling/update/emergency.sh"), "#!/bin/sh\nexit 0\n");
    CHECK_EQ_INT(kl_update_probe(P("R/kindling"), &u), 0);
    CHECK_EQ_INT(u.present, 1);
    CHECK_EQ_INT(u.size, 2097152);
    CHECK(u.mtime > 0);
    CHECK_EQ_INT(u.has_md5, 1);
    CHECK_EQ_STR(u.md5, "d41d8cd98f00b204e9800998ecf8427e");
    CHECK_EQ_INT(u.has_emergency, 1);
    /* missing kindling dir: nothing there, not an error */
    CHECK_EQ_INT(kl_update_probe(P("nope/kindling"), &u), 0);
    CHECK_EQ_INT(u.present, 0);
}

static void test_ext_magic(void)
{
    fresh_root();
    make_image(P("R/a"), 4096, 1);
    make_image(P("R/b"), 4096, 0);
    make_image(P("R/c"), 1000, 1); /* too short for the superblock */
    CHECK_EQ_INT(kl_ext_magic_ok(P("R/a")), 1);
    CHECK_EQ_INT(kl_ext_magic_ok(P("R/b")), 0);
    CHECK_EQ_INT(kl_ext_magic_ok(P("R/c")), 0);
    CHECK_EQ_INT(kl_ext_magic_ok(P("R/none")), 0);
}

static void test_update_not_ext_refused(void)
{
    char msg[256];
    fresh_root();
    make_image(P("R/kindling/update/rootfs.ext3"), 2097152, 0);
    CHECK_EQ_INT(kl_update_stage(P("R"), msg, sizeof msg), -1);
    CHECK(strstr(msg, "not a Code Kindling image") != NULL);
    CHECK(exists(P("R/kindling/update/rootfs.ext3")));
    CHECK(!exists(P("R/kindling/rootfs.ext3.new")));

    fresh_root();
    make_image(P("R/kindling/update/rootfs.ext3"), 100 * 1024, 1);
    CHECK_EQ_INT(kl_update_stage(P("R"), msg, sizeof msg), -1);
    CHECK(strstr(msg, "too small") != NULL);
    CHECK(exists(P("R/kindling/update/rootfs.ext3")));
    CHECK(!exists(P("R/kindling/rootfs.ext3.new")));

    fresh_root();
    CHECK_EQ_INT(kl_update_stage(P("R"), msg, sizeof msg), -1);
    CHECK(strstr(msg, "rootfs.ext3") != NULL);
}

static void test_update_md5_mismatch_untouched(void)
{
    char msg[256];
    fresh_root();
    make_image(P("R/kindling/update/rootfs.ext3"), 2097152, 1);
    put(P("R/kindling/update/rootfs.ext3.md5"), "00000000000000000000000000000000  rootfs.ext3\n");
    put(P("R/kindling/update/emergency.sh"), "#!/bin/sh\nexit 0\n");
    put(P("R/emergency.sh"), "old\n");
    CHECK_EQ_INT(kl_update_stage(P("R"), msg, sizeof msg), -1);
    CHECK(strstr(msg, "checksum") != NULL);
    CHECK(exists(P("R/kindling/update/rootfs.ext3")));
    CHECK(exists(P("R/kindling/update/rootfs.ext3.md5")));
    CHECK(exists(P("R/kindling/update/emergency.sh")));
    CHECK(!exists(P("R/kindling/rootfs.ext3.new")));
    char buf[16] = "";
    kl_read_file(P("R/emergency.sh"), buf, sizeof buf);
    CHECK_EQ_STR(buf, "old\n");
    /* an unreadable .md5 is refused too */
    put(P("R/kindling/update/rootfs.ext3.md5"), "garbage\n");
    CHECK_EQ_INT(kl_update_stage(P("R"), msg, sizeof msg), -1);
    CHECK(strstr(msg, "checksum") != NULL);
    CHECK(exists(P("R/kindling/update/rootfs.ext3")));
}

static void test_update_bad_emergency_untouched(void)
{
    char msg[256], hex[33];
    fresh_root();
    make_image(P("R/kindling/update/rootfs.ext3"), 2097152, 1);
    host_md5(P("R/kindling/update/rootfs.ext3"), hex);
    char md5line[64];
    snprintf(md5line, sizeof md5line, "%s  rootfs.ext3\n", hex);
    put(P("R/kindling/update/rootfs.ext3.md5"), md5line);
    put(P("R/kindling/update/emergency.sh"), "if then\n");
    put(P("R/emergency.sh"), "old\n");
    CHECK_EQ_INT(kl_update_stage(P("R"), msg, sizeof msg), -1);
    CHECK(strstr(msg, "emergency.sh") != NULL);
    char buf[16] = "";
    kl_read_file(P("R/emergency.sh"), buf, sizeof buf);
    CHECK_EQ_STR(buf, "old\n");
    CHECK(!exists(P("R/emergency.sh.new")));
    CHECK(exists(P("R/kindling/update/rootfs.ext3")));
    CHECK(exists(P("R/kindling/update/rootfs.ext3.md5")));
    CHECK(!exists(P("R/kindling/rootfs.ext3.new")));
}

static void test_update_stage_ok(void)
{
    char msg[256] = "", hex[33];
    fresh_root();
    make_image(P("R/kindling/update/rootfs.ext3"), 2097152, 1);
    make_image(P("expected"), 2097152, 1);
    host_md5(P("expected"), hex);
    char md5line[64];
    snprintf(md5line, sizeof md5line, "%s  rootfs.ext3\n", hex);
    put(P("R/kindling/update/rootfs.ext3.md5"), md5line);
    const char *em = "#!/bin/sh\necho new\n";
    put(P("R/kindling/update/emergency.sh"), em);
    put(P("R/emergency.sh"), "old\n");
    unlink(P("stub.log"));
    CHECK_EQ_INT(kl_update_stage(P("R"), msg, sizeof msg), 0);
    if (msg[0])
        fprintf(stderr, "  msg: %s\n", msg);
    CHECK(same_file(P("R/kindling/rootfs.ext3.new"), P("expected")));
    char buf[64] = "";
    kl_read_file(P("R/emergency.sh"), buf, sizeof buf);
    CHECK_EQ_STR(buf, em);
    struct statfs sf;
    struct stat st;
    if (statfs(P("R"), &sf) == 0 && sf.f_type != 0x4d44 /* MSDOS_SUPER_MAGIC */ &&
        stat(P("R/emergency.sh"), &st) == 0)
        CHECK_EQ_INT(st.st_mode & 07777, 0755);
    CHECK(!exists(P("R/emergency.sh.new")));
    CHECK(!exists(P("R/kindling/update/rootfs.ext3")));
    CHECK(!exists(P("R/kindling/update/rootfs.ext3.md5")));
    CHECK(!exists(P("R/kindling/update/emergency.sh")));
    /* the checksum came from $KINDLING_MD5SUM (the stub logs its argument) */
    char log[512] = "";
    kl_read_file(P("stub.log"), log, sizeof log);
    CHECK(strstr(log, "md5sum|") != NULL);

    /* no .md5, no emergency.sh: just the rename */
    fresh_root();
    make_image(P("R/kindling/update/rootfs.ext3"), 2097152, 1);
    put(P("R/emergency.sh"), "old\n");
    CHECK_EQ_INT(kl_update_stage(P("R"), msg, sizeof msg), 0);
    CHECK(same_file(P("R/kindling/rootfs.ext3.new"), P("expected")));
    CHECK(!exists(P("R/kindling/update/rootfs.ext3")));
    kl_read_file(P("R/emergency.sh"), buf, sizeof buf);
    CHECK_EQ_STR(buf, "old\n");
}

/* ---- S3: scripts ---- */

static void test_scripts_list(void)
{
    rm_tree(P("K"));
    mkdir(P("K"), 0755);
    char **names = NULL;
    CHECK_EQ_INT(kl_scripts_list(P("K"), &names, 100), 0); /* no scripts/ */
    mkdir(P("K/scripts"), 0755);
    put(P("K/scripts/b10.sh"), "echo 10\n");
    put(P("K/scripts/b2.sh"), "echo 2\n");
    put(P("K/scripts/notes.txt"), "x\n");
    put(P("K/scripts/.sh"), "x\n");
    mkdir(P("K/scripts/dir.sh"), 0755);
    int n = kl_scripts_list(P("K"), &names, 100);
    CHECK_EQ_INT(n, 2);
    if (n == 2) {
        CHECK_EQ_STR(names[0], "b2.sh");
        CHECK_EQ_STR(names[1], "b10.sh");
    }
    kl_names_free(names, n);
    n = kl_scripts_list(P("K"), &names, 1); /* at most max */
    CHECK_EQ_INT(n, 1);
    kl_names_free(names, n);
}

/* ---- S4: logs and credits ---- */

static void test_read_tail(void)
{
    put(P("tail.txt"), "a\nbb\nccc\n");
    size_t len = 99;
    char *t = kl_read_tail(P("tail.txt"), 5, &len);
    CHECK_EQ_STR(t, "ccc\n");
    CHECK_EQ_INT(len, 4);
    free(t);
    t = kl_read_tail(P("tail.txt"), 100, &len);
    CHECK_EQ_STR(t, "a\nbb\nccc\n");
    CHECK_EQ_INT(len, 9);
    free(t);
    t = kl_read_tail(P("tail.txt"), 9, &len); /* exactly the file */
    CHECK_EQ_STR(t, "a\nbb\nccc\n");
    free(t);
    t = kl_read_tail(P("tail.txt"), 7, &len); /* starts right after a newline: kept whole */
    CHECK_EQ_STR(t, "bb\nccc\n");
    free(t);
    put(P("empty.txt"), "");
    t = kl_read_tail(P("empty.txt"), 100, &len);
    CHECK_EQ_STR(t, "");
    CHECK_EQ_INT(len, 0);
    free(t);
    put(P("oneline.txt"), "0123456789");
    t = kl_read_tail(P("oneline.txt"), 4, &len); /* no line start in the tail: the bytes */
    CHECK_EQ_STR(t, "6789");
    free(t);
    CHECK(kl_read_tail(P("missing.txt"), 100, &len) == NULL);
}

static void test_credits_complete(void)
{
    static char text[64 * 1024];
    ssize_t r = kl_read_file("../../board/kindle/pw2/rootfs-overlay/usr/share/kindling/CREDITS.txt",
                             text, sizeof text);
    CHECK(r > 0);
    if (r <= 0)
        return;
    const char *need[] = {"fuzzyalej", "Linux", "Buildroot", "BusyBox", "glibc", "runit", "Dropbear",
                          "gesftpserver", "wpa_supplicant", "FreeType", "MuPDF", "DejaVu",
                          "Literata", "Inter", "GPL-2.0", "AGPL-3.0", "OFL-1.1",
                          "MIT", "BSD"};
    for (size_t i = 0; i < sizeof need / sizeof need[0]; i++) {
        int found = strstr(text, need[i]) != NULL;
        if (!found)
            fprintf(stderr, "  CREDITS.txt lacks \"%s\"\n", need[i]);
        CHECK(found);
    }
    /* no firmware section, and no claims about proprietary/Amazon parts */
    const char *gone[] = {"Firmware", "proprietary", "Amazon"};
    for (size_t i = 0; i < sizeof gone / sizeof gone[0]; i++) {
        int found = strstr(text, gone[i]) != NULL;
        if (found)
            fprintf(stderr, "  CREDITS.txt still mentions \"%s\"\n", gone[i]);
        CHECK(!found);
    }
    /* each project carries a "  License: " line */
    int licenses = 0;
    for (const char *p = text; (p = strstr(p, "\n  License: ")); p++)
        licenses++;
    CHECK(licenses >= 20);
}

int main(void)
{
    snprintf(tmp, sizeof tmp, "%s/kl-sysupd.XXXXXX", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
    if (!mkdtemp(tmp)) {
        perror("mkdtemp");
        return 1;
    }
    char cwd[PATH_MAX], stub[PATH_MAX + 32];
    if (getcwd(cwd, sizeof cwd)) {
        snprintf(stub, sizeof stub, "%s/stubs/md5sum", cwd);
        setenv("KINDLING_MD5SUM", stub, 1);
    }
    setenv("KL_STUB_LOG", P("stub.log"), 1);
    puts("test_sysupd");
    RUN(test_job_ok);
    RUN(test_job_cwd);
    RUN(test_job_timeout_kills_group);
    RUN(test_job_output_capped);
    RUN(test_job_kill);
    RUN(test_job_exec_failed);
    RUN(test_md5_parse);
    RUN(test_update_probe);
    RUN(test_ext_magic);
    RUN(test_update_not_ext_refused);
    RUN(test_update_md5_mismatch_untouched);
    RUN(test_update_bad_emergency_untouched);
    RUN(test_update_stage_ok);
    RUN(test_scripts_list);
    RUN(test_read_tail);
    RUN(test_credits_complete);
    rm_tree(tmp);
    return TEST_SUMMARY("test_sysupd");
}
