/* Host tests for koreader_launch(): a fake KOReader directory whose "luajit"
 * is a shell script recording its arguments, cwd and environment. */
#define _GNU_SOURCE
#include "koreader.h"
#include "util.h"
#include "test-harness.h"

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

static void write_file(const char *path, const char *text, mode_t mode)
{
    FILE *f = fopen(path, "w");
    if (!f) {
        perror(path);
        return;
    }
    fputs(text, f);
    fclose(f);
    chmod(path, mode);
}

/* Make <tmp>/<name> with reader.lua and a luajit script body. */
static void make_ko(const char *name, const char *luajit_body, mode_t luajit_mode)
{
    char d[PATH_MAX], p[PATH_MAX];
    snprintf(d, sizeof d, "%s/%s", tmp, name);
    mkdir(d, 0755);
    snprintf(p, sizeof p, "%s/reader.lua", d);
    write_file(p, "#!./luajit\n", 0644);
    if (luajit_body) {
        snprintf(p, sizeof p, "%s/luajit", d);
        write_file(p, luajit_body, luajit_mode);
    }
}

static const char *path_in(const char *rel)
{
    static char p[4][PATH_MAX];
    static int i;
    i = (i + 1) % 4;
    snprintf(p[i], sizeof p[i], "%s/%s", tmp, rel);
    return p[i];
}

static void read_into(const char *path, char *buf, size_t n)
{
    if (kl_read_file(path, buf, n) < 0)
        buf[0] = '\0';
}

static void test_missing(void)
{
    CHECK_EQ_INT(koreader_available(path_in("nope")), 0);
    CHECK_EQ_INT(koreader_launch_in(path_in("nope"), path_in("home"), "/x.epub"), -1);
    /* reader.lua present but luajit missing */
    make_ko("noluajit", NULL, 0);
    CHECK_EQ_INT(koreader_available(path_in("noluajit")), 0);
    CHECK_EQ_INT(koreader_launch_in(path_in("noluajit"), path_in("home"), "/x.epub"), -1);
    /* luajit not executable */
    make_ko("noexec", "#!/bin/sh\nexit 0\n", 0644);
    CHECK_EQ_INT(koreader_available(path_in("noexec")), 0);
    CHECK_EQ_INT(koreader_launch_in(path_in("noexec"), path_in("home"), "/x.epub"), -1);
    CHECK_EQ_INT(koreader_launch_in(NULL, NULL, "/x.epub"), -1);
}

static void test_args_env(void)
{
    char script[1024];
    snprintf(script, sizeof script,
             "#!/bin/sh\n"
             "{ echo \"argv=$0|$1|$2|$#\"; echo \"cwd=$(pwd)\"; echo \"home=$KO_HOME\";\n"
             "  echo \"grab=$KO_DONT_GRAB_INPUT\"; echo \"kodir=$KOREADER_DIR\";\n"
             "  echo \"lc=$LC_ALL\"; echo \"dict=$STARDICT_DATA_DIR\"; } > %s/out\n"
             "echo to-stdout; echo to-stderr >&2\n"
             "exit 0\n",
             tmp);
    make_ko("ok", script, 0755);
    CHECK_EQ_INT(koreader_available(path_in("ok")), 1);
    const char *file = "/books/My \"weird\" book; $(rm -rf x).epub";
    CHECK_EQ_INT(koreader_launch_in(path_in("ok"), path_in("kohome/sub"), file), 0);
    char out[2048];
    read_into(path_in("out"), out, sizeof out);
    char want[1024];
    snprintf(want, sizeof want, "argv=./luajit|reader.lua|%s|2\n", file);
    CHECK(strstr(out, want) != NULL);
    snprintf(want, sizeof want, "cwd=%s\n", path_in("ok"));
    CHECK(strstr(out, want) != NULL);
    snprintf(want, sizeof want, "home=%s\n", path_in("kohome/sub"));
    CHECK(strstr(out, want) != NULL);
    CHECK(strstr(out, "grab=1\n") != NULL);
    snprintf(want, sizeof want, "kodir=%s\n", path_in("ok"));
    CHECK(strstr(out, want) != NULL);
    CHECK(strstr(out, "lc=en_US.UTF-8\n") != NULL);
    CHECK(strstr(out, "dict=data/dict\n") != NULL);
    /* KO_HOME created, stdout+stderr appended to crash.log */
    char log[256];
    read_into(path_in("kohome/sub/crash.log"), log, sizeof log);
    CHECK_EQ_INT(strcmp(log, "to-stdout\nto-stderr\n"), 0);
    CHECK_EQ_INT(koreader_launch_in(path_in("ok"), path_in("kohome/sub"), file), 0);
    read_into(path_in("kohome/sub/crash.log"), log, sizeof log);
    CHECK_EQ_INT(strcmp(log, "to-stdout\nto-stderr\nto-stdout\nto-stderr\n"), 0);
}

static void test_exit_codes(void)
{
    make_ko("fail3", "#!/bin/sh\nexit 3\n", 0755);
    CHECK_EQ_INT(koreader_launch_in(path_in("fail3"), path_in("h"), "/x"), 3);
    /* exec failure in the child (bad interpreter) -> 127 */
    make_ko("badinterp", "#!/nonexistent/interpreter\n", 0755);
    CHECK_EQ_INT(koreader_launch_in(path_in("badinterp"), path_in("h"), "/x"), 127);
    /* killed by a signal -> 128 + n */
    make_ko("segv", "#!/bin/sh\nkill -SEGV $$\n", 0755);
    CHECK_EQ_INT(koreader_launch_in(path_in("segv"), path_in("h"), "/x"), 128 + 11);
}

static void test_restart(void)
{
    /* exit 85 twice, then 0: launched 3 times */
    char script[1024];
    snprintf(script, sizeof script,
             "#!/bin/sh\necho run >> %s/runs\n"
             "n=$(wc -l < %s/runs)\n[ \"$n\" -lt 3 ] && exit 85\nexit 0\n",
             tmp, tmp);
    make_ko("restart", script, 0755);
    CHECK_EQ_INT(koreader_launch_in(path_in("restart"), path_in("h"), "/x"), 0);
    char runs[64];
    read_into(path_in("runs"), runs, sizeof runs);
    CHECK_EQ_INT(strcmp(runs, "run\nrun\nrun\n"), 0);
    /* always 85: bounded */
    make_ko("loop", "#!/bin/sh\nexit 85\n", 0755);
    CHECK_EQ_INT(koreader_launch_in(path_in("loop"), path_in("h"), "/x"), 85);
}

static void test_log_trim(void)
{
    make_ko("quiet", "#!/bin/sh\nexit 0\n", 0755);
    mkdir(path_in("trim"), 0755);
    FILE *f = fopen(path_in("trim/crash.log"), "w");
    for (int i = 0; i < KL_KOREADER_LOG_MAX / 10 + 1000; i++)
        fprintf(f, "line%05d\n", i % 100000);
    fprintf(f, "LAST\n");
    fclose(f);
    CHECK_EQ_INT(koreader_launch_in(path_in("quiet"), path_in("trim"), "/x"), 0);
    struct stat st;
    CHECK_EQ_INT(stat(path_in("trim/crash.log"), &st), 0);
    CHECK_EQ_INT(st.st_size, KL_KOREADER_LOG_MAX);
    char *buf = malloc(KL_KOREADER_LOG_MAX + 1);
    kl_read_file(path_in("trim/crash.log"), buf, KL_KOREADER_LOG_MAX + 1);
    CHECK(strcmp(buf + KL_KOREADER_LOG_MAX - 5, "LAST\n") == 0);
    free(buf);
}

/* A runaway log written during a session is capped after KOReader exits, and
 * between restarts (exit 85) too, not only before the first start. */
static void test_log_trim_during_session(void)
{
    char script[1024];
    /* Each run first records crash.log's size, then writes 400 KB to stdout
     * (= crash.log). Runs 1 and 2 ask for a restart. */
    snprintf(script, sizeof script,
             "#!/bin/sh\n"
             "wc -c < \"$KO_HOME/crash.log\" >> %s/sizes\n"
             "head -c 400000 /dev/zero | tr '\\0' x\n"
             "echo END\n"
             "n=$(wc -l < %s/sizes)\n[ \"$n\" -lt 3 ] && exit 85\nexit 0\n",
             tmp, tmp);
    make_ko("noisy", script, 0755);
    CHECK_EQ_INT(koreader_launch_in(path_in("noisy"), path_in("noisyhome"), "/x"), 0);
    char sizes[128];
    read_into(path_in("sizes"), sizes, sizeof sizes);
    long s1 = -1, s2 = -1, s3 = -1;
    CHECK_EQ_INT(sscanf(sizes, "%ld %ld %ld", &s1, &s2, &s3), 3);
    CHECK_EQ_INT(s1, 0);
    CHECK_EQ_INT(s2, 400004);
    CHECK_EQ_INT(s3, KL_KOREADER_LOG_MAX); /* 800008 bytes trimmed before run 3 */
    struct stat st;
    CHECK_EQ_INT(stat(path_in("noisyhome/crash.log"), &st), 0);
    CHECK_EQ_INT(st.st_size, KL_KOREADER_LOG_MAX); /* trimmed after the last exit */
    char *buf = malloc(KL_KOREADER_LOG_MAX + 1);
    kl_read_file(path_in("noisyhome/crash.log"), buf, KL_KOREADER_LOG_MAX + 1);
    CHECK(strcmp(buf + KL_KOREADER_LOG_MAX - 4, "END\n") == 0);
    free(buf);
}

static int exists(const char *rel)
{
    struct stat st;
    return lstat(path_in(rel), &st) == 0;
}

/* Leftovers of KOReader's OTA updater are removed before a launch. */
static void test_ota_cleanup(void)
{
    char script[512];
    /* KOReader must not see them either. */
    snprintf(script, sizeof script,
             "#!/bin/sh\nls -A . \"$KO_HOME/ota\" > %s/seen 2>&1\nexit 0\n", tmp);
    make_ko("otako", script, 0755);
    write_file(path_in("otako/rcksum-Ab12Cd"), "zsync temp", 0600);
    write_file(path_in("otako/rcksum-x"), "", 0600);
    mkdir(path_in("otako/rcksum-dir"), 0755);           /* a directory: kept */
    write_file(path_in("otako/rcksum-dir/f"), "f", 0644);
    write_file(path_in("otako/keep-rcksum-1"), "k", 0644); /* no prefix: kept */
    write_file(path_in("outside"), "target", 0644);
    symlink(path_in("outside"), path_in("otako/rcksum-link")); /* link removed, target kept */
    mkdir(path_in("otahome"), 0755);
    mkdir(path_in("otahome/ota"), 0755);
    write_file(path_in("otahome/ota/koreader.installed.tar"), "tar", 0644);
    write_file(path_in("otahome/ota/koreader-kindlepw2-latest-stable.zsync"), "z", 0644);
    write_file(path_in("otahome/ota/koreader.updated.tar.part"), "p", 0644);
    write_file(path_in("otahome/ota/.hidden"), "h", 0644);
    mkdir(path_in("otahome/ota/sub"), 0755);              /* a directory: kept */
    write_file(path_in("otahome/ota/sub/f"), "f", 0644);
    symlink(path_in("outside"), path_in("otahome/ota/link"));
    write_file(path_in("otahome/settings.reader.lua"), "s", 0644); /* outside ota/: kept */

    CHECK_EQ_INT(koreader_launch_in(path_in("otako"), path_in("otahome"), "/x"), 0);

    CHECK_EQ_INT(exists("otako/rcksum-Ab12Cd"), 0);
    CHECK_EQ_INT(exists("otako/rcksum-x"), 0);
    CHECK_EQ_INT(exists("otako/rcksum-link"), 0);
    CHECK_EQ_INT(exists("otako/rcksum-dir/f"), 1);
    CHECK_EQ_INT(exists("otako/keep-rcksum-1"), 1);
    CHECK_EQ_INT(exists("otako/luajit"), 1);
    CHECK_EQ_INT(exists("otako/reader.lua"), 1);
    CHECK_EQ_INT(exists("outside"), 1);
    CHECK_EQ_INT(exists("otahome/ota"), 1);
    CHECK_EQ_INT(exists("otahome/ota/koreader.installed.tar"), 0);
    CHECK_EQ_INT(exists("otahome/ota/koreader-kindlepw2-latest-stable.zsync"), 0);
    CHECK_EQ_INT(exists("otahome/ota/koreader.updated.tar.part"), 0);
    CHECK_EQ_INT(exists("otahome/ota/.hidden"), 0);
    CHECK_EQ_INT(exists("otahome/ota/link"), 0);
    CHECK_EQ_INT(exists("otahome/ota/sub/f"), 1);
    CHECK_EQ_INT(exists("otahome/settings.reader.lua"), 1);
    char seen[512];
    read_into(path_in("seen"), seen, sizeof seen);
    CHECK(strstr(seen, "rcksum-A") == NULL);
    CHECK(strstr(seen, "installed") == NULL);
    CHECK(strstr(seen, "sub") != NULL);

    /* Nothing (left) to do, missing dirs, NULL arguments. */
    CHECK_EQ_INT(koreader_cleanup(path_in("otako"), path_in("otahome")), 0);
    CHECK_EQ_INT(koreader_cleanup(path_in("nope"), path_in("nope")), 0);
    CHECK_EQ_INT(koreader_cleanup(NULL, NULL), 0);
    write_file(path_in("otahome/ota/again.zsync"), "z", 0644);
    CHECK_EQ_INT(koreader_cleanup(NULL, path_in("otahome")), 1);
}

static void test_strerror(void)
{
    char b[256];
    koreader_strerror(-1, b, sizeof b);
    CHECK(strstr(b, "not installed") != NULL);
    koreader_strerror(127, b, sizeof b);
    CHECK(strstr(b, "could not be started") != NULL);
    koreader_strerror(139, b, sizeof b);
    CHECK(strstr(b, "signal 11") != NULL);
    koreader_strerror(3, b, sizeof b);
    CHECK(strstr(b, "code 3") != NULL);
}

int main(void)
{
    snprintf(tmp, sizeof tmp, "%s/kl-ko-XXXXXX", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
    if (!mkdtemp(tmp))
        return 1;
    setenv("KINDLING_STORAGE", tmp, 1);
    printf("test_koreader\n");
    RUN(test_missing);
    RUN(test_args_env);
    RUN(test_exit_codes);
    RUN(test_restart);
    RUN(test_log_trim);
    RUN(test_log_trim_during_session);
    RUN(test_ota_cleanup);
    RUN(test_strerror);
    nftw(tmp, rm_cb, 16, FTW_DEPTH | FTW_PHYS);
    return TEST_SUMMARY("test_koreader");
}
