/* Host tests for reader.c: routing table and reader_launch() against fake
 * kindling-reader scripts. */
#define _GNU_SOURCE
#include "reader.h"
#include "util.h"
#include "test-harness.h"

#include <ftw.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CHECK_EQ_STR(a, b)                                                       \
    do {                                                                         \
        const char *th_x = (a), *th_y = (b);                                     \
        th_checks++;                                                             \
        if (strcmp(th_x, th_y) != 0) {                                           \
            th_failures++;                                                       \
            fprintf(stderr, "%s:%d: CHECK_EQ_STR failed: %s == %s (\"%s\" vs \"%s\")\n", \
                    __FILE__, __LINE__, #a, #b, th_x, th_y);                     \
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

static const char *path_in(const char *rel)
{
    static char p[4][PATH_MAX];
    static int i;
    i = (i + 1) % 4;
    snprintf(p[i], sizeof p[i], "%s/%s", tmp, rel);
    return p[i];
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

static void test_handles(void)
{
    CHECK(reader_handles(KL_FMT_EPUB));
    CHECK(reader_handles(KL_FMT_PDF));
    CHECK(reader_handles(KL_FMT_CBZ));
    CHECK(reader_handles(KL_FMT_FB2));
    CHECK(reader_handles(KL_FMT_XPS));
    CHECK(!reader_handles(KL_FMT_CBR));
    CHECK(!reader_handles(KL_FMT_DJVU));
    CHECK(!reader_handles(KL_FMT_MOBI));
    CHECK(!reader_handles(KL_FMT_AZW));
    CHECK(!reader_handles(KL_FMT_AZW3));
    CHECK(!reader_handles(KL_FMT_TXT));
    CHECK(!reader_handles(KL_FMT_NONE));
}

static void test_bin(void)
{
    unsetenv("KINDLING_READER");
    CHECK_EQ_STR(reader_bin(), "/usr/bin/kindling-reader");
    setenv("KINDLING_READER", "/x/reader", 1);
    CHECK_EQ_STR(reader_bin(), "/x/reader");
    unsetenv("KINDLING_READER");
}

static void test_launch(void)
{
    char script[512];
    snprintf(script, sizeof script, "#!/bin/sh\nprintf '%%s|%%s\\n' \"$1\" \"$#\" > %s/arg\nexit 0\n", tmp);
    write_file(path_in("ok"), script, 0755);
    CHECK_EQ_INT(reader_available(path_in("ok")), 1);
    const char *file = "/books/My \"weird\" book; $(rm -rf x).epub";
    CHECK_EQ_INT(reader_launch(path_in("ok"), file), 0);
    char got[512], want[512];
    if (kl_read_file(path_in("arg"), got, sizeof got) < 0)
        got[0] = '\0';
    snprintf(want, sizeof want, "%s|1\n", file);
    CHECK_EQ_STR(got, want);

    write_file(path_in("fail2"), "#!/bin/sh\nexit 2\n", 0755);
    CHECK_EQ_INT(reader_launch(path_in("fail2"), "/x"), 2);
    write_file(path_in("fail3"), "#!/bin/sh\nexit 3\n", 0755);
    CHECK_EQ_INT(reader_launch(path_in("fail3"), "/x"), 3);
    write_file(path_in("segv"), "#!/bin/sh\nkill -SEGV $$\n", 0755);
    CHECK_EQ_INT(reader_launch(path_in("segv"), "/x"), 128 + 11);
    write_file(path_in("badinterp"), "#!/nonexistent/interpreter\n", 0755);
    CHECK_EQ_INT(reader_launch(path_in("badinterp"), "/x"), 127);

    CHECK_EQ_INT(reader_available(path_in("nope")), 0);
    CHECK_EQ_INT(reader_launch(path_in("nope"), "/x"), -1);
    write_file(path_in("noexec"), "#!/bin/sh\nexit 0\n", 0644);
    CHECK_EQ_INT(reader_available(path_in("noexec")), 0);
    CHECK_EQ_INT(reader_launch(path_in("noexec"), "/x"), -1);
    CHECK_EQ_INT(reader_available(NULL), 0);
    CHECK_EQ_INT(reader_launch(NULL, "/x"), -1);
}

static void test_strerror(void)
{
    char b[256];
    reader_strerror(-1, b, sizeof b);
    CHECK_EQ_STR(b, "kindling-reader is not installed or could not be started.");
    reader_strerror(KL_READER_EXIT_OPEN, b, sizeof b);
    CHECK_EQ_STR(b, "The file is damaged or not a format the reader can open.");
    reader_strerror(KL_READER_EXIT_DISPLAY, b, sizeof b);
    CHECK_EQ_STR(b, "The reader could not open the display.");
    reader_strerror(127, b, sizeof b);
    CHECK_EQ_STR(b, "kindling-reader could not be started (missing program or library).");
    reader_strerror(139, b, sizeof b);
    CHECK_EQ_STR(b, "The reader stopped unexpectedly (signal 11).");
    reader_strerror(1, b, sizeof b);
    CHECK_EQ_STR(b, "The reader exited with error 1.");
}

int main(void)
{
    snprintf(tmp, sizeof tmp, "%s/kl-rd-XXXXXX", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
    if (!mkdtemp(tmp))
        return 1;
    printf("test_reader_launch\n");
    RUN(test_handles);
    RUN(test_bin);
    RUN(test_launch);
    RUN(test_strerror);
    nftw(tmp, rm_cb, 16, FTW_DEPTH | FTW_PHYS);
    return TEST_SUMMARY("test_reader_launch");
}
