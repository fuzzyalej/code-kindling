/* Host tests: sleepprefs.c (sleep screen style, owner line, cover choice,
 * last-book) and the Reading defaults' file handling. */
#define _GNU_SOURCE
#include "sleepprefs.h"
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
            fprintf(stderr, "%s:%d: CHECK_EQ_STR failed: \"%s\" vs \"%s\"\n",     \
                    __FILE__, __LINE__, th_x, th_y);                             \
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

static const char *P(const char *rel)
{
    static char b[4][PATH_MAX];
    static int i;
    i = (i + 1) % 4;
    snprintf(b[i], sizeof b[i], "%s/%s", tmp, rel);
    return b[i];
}

static void put(const char *path, const char *text)
{
    FILE *f = fopen(path, "w");
    if (f) {
        fputs(text, f);
        fclose(f);
    }
}

static int ends_with(const char *s, const char *suf)
{
    size_t a = strlen(s), b = strlen(suf);
    return a >= b && !strcmp(s + a - b, suf);
}

static void test_style(void)
{
    CHECK_EQ_INT(kl_sleep_style_parse("cover"), KL_SLEEP_COVER);
    CHECK_EQ_INT(kl_sleep_style_parse("blank"), KL_SLEEP_BLANK);
    CHECK_EQ_INT(kl_sleep_style_parse("graffiti"), KL_SLEEP_GRAFFITI);
    CHECK_EQ_INT(kl_sleep_style_parse("bogus"), KL_SLEEP_GRAFFITI);
    CHECK_EQ_INT(kl_sleep_style_parse(NULL), KL_SLEEP_GRAFFITI);
    CHECK_EQ_STR(kl_sleep_style_key(KL_SLEEP_COVER), "cover");
    CHECK_EQ_STR(kl_sleep_style_key(KL_SLEEP_BLANK), "blank");
    CHECK_EQ_STR(kl_sleep_style_key(KL_SLEEP_GRAFFITI), "graffiti");
    CHECK_EQ_INT(kl_sleep_style_next(KL_SLEEP_GRAFFITI), KL_SLEEP_COVER);
    CHECK_EQ_INT(kl_sleep_style_next(KL_SLEEP_COVER), KL_SLEEP_BLANK);
    CHECK_EQ_INT(kl_sleep_style_next(KL_SLEEP_BLANK), KL_SLEEP_GRAFFITI);
    CHECK_EQ_STR(kl_sleep_style_label(KL_SLEEP_COVER), "Book cover");
}

static void test_owner_line(void)
{
    char o[400];
    CHECK_EQ_INT(kl_owner_line("Alej", "", "a@b.dk", o, sizeof o), 0);
    CHECK_EQ_STR(o, "If found, please contact: Alej \xc2\xb7 a@b.dk");
    CHECK_EQ_INT(kl_owner_line("", "", "", o, sizeof o), -1);
    CHECK_EQ_STR(o, "");
    CHECK_EQ_INT(kl_owner_line(NULL, "+45 12", NULL, o, sizeof o), 0);
    CHECK_EQ_STR(o, "If found, please contact: +45 12");
    CHECK_EQ_INT(kl_owner_line("A", "B", "C", o, sizeof o), 0);
    CHECK_EQ_STR(o, "If found, please contact: A \xc2\xb7 B \xc2\xb7 C");
    /* too small: cut, never inside a UTF-8 sequence */
    char s[30];
    CHECK_EQ_INT(kl_owner_line("\xc3\x85\xc3\x85\xc3\x85", "", "", s, sizeof s), 0);
    CHECK_EQ_STR(s, "If found, please contact: \xc3\x85");
    /* three max-length fields still give a valid (cut) line */
    char big[128];
    memset(big, 'x', 127);
    big[127] = '\0';
    CHECK_EQ_INT(kl_owner_line(big, big, big, o, sizeof o), 0);
    CHECK_EQ_INT((int)strlen(o), (int)sizeof o - 1);
}

static void test_sleep_plan(void)
{
    char d[PATH_MAX];
    snprintf(d, sizeof d, "%s/k", tmp);
    mkdir(d, 0755);
    mkdir(P("k/covers"), 0755);
    put(P("k/covers/1111111111111111-sleep.pgm"), "P5\n");
    kl_sleep_plan_t p;
    kl_sleep_plan(d, "KINDLING_SLEEP_SCREEN=cover\n", "1111111111111111", NULL, &p);
    CHECK_EQ_INT(p.style, KL_SLEEP_COVER);
    CHECK(ends_with(p.cover, "covers/1111111111111111-sleep.pgm"));
    CHECK_EQ_STR(p.owner, "");
    kl_sleep_plan(d, "KINDLING_SLEEP_SCREEN=cover\n", NULL,
                  "/mnt/us/documents/A.epub\n1111111111111111\n", &p);
    CHECK_EQ_INT(p.style, KL_SLEEP_COVER);
    CHECK(ends_with(p.cover, "covers/1111111111111111-sleep.pgm"));
    kl_sleep_plan(d, "KINDLING_SLEEP_SCREEN=cover\n", "2222222222222222", NULL, &p);
    CHECK_EQ_INT(p.style, KL_SLEEP_GRAFFITI);
    CHECK_EQ_STR(p.cover, "");
    /* no book open, no / bad last-book */
    kl_sleep_plan(d, "KINDLING_SLEEP_SCREEN=cover\n", NULL, NULL, &p);
    CHECK_EQ_INT(p.style, KL_SLEEP_GRAFFITI);
    kl_sleep_plan(d, "KINDLING_SLEEP_SCREEN=cover\n", NULL, "/x.epub\n../../etc/passw\n", &p);
    CHECK_EQ_INT(p.style, KL_SLEEP_GRAFFITI);
    kl_sleep_plan(d, "KINDLING_SLEEP_SCREEN=cover\n", "../../../etc", NULL, &p);
    CHECK_EQ_INT(p.style, KL_SLEEP_GRAFFITI);
    kl_sleep_plan(d, "KINDLING_SLEEP_SCREEN=blank\nKINDLING_OWNER_NAME='Alej'\n", NULL, NULL, &p);
    CHECK_EQ_INT(p.style, KL_SLEEP_BLANK);
    CHECK_EQ_STR(p.owner, "If found, please contact: Alej");
    kl_sleep_plan(d, "KINDLING_SLEEP_SCREEN=bogus\n", NULL, NULL, &p);
    CHECK_EQ_INT(p.style, KL_SLEEP_GRAFFITI);
    kl_sleep_plan(d, NULL, NULL, NULL, &p);
    CHECK_EQ_INT(p.style, KL_SLEEP_GRAFFITI);
    CHECK_EQ_STR(p.owner, "");
    kl_sleep_plan(d, "KINDLING_OWNER_EMAIL='o'\\''b@x.dk'\nKINDLING_OWNER_PHONE=''\n", NULL, NULL, &p);
    CHECK_EQ_STR(p.owner, "If found, please contact: o'b@x.dk");
}

static void test_last_book_write(void)
{
    char d[PATH_MAX], buf[256];
    snprintf(d, sizeof d, "%s/lb", tmp);
    mkdir(d, 0755);
    CHECK_EQ_INT(kl_last_book_write(d, "/x/A.epub", "1111111111111111"), 0);
    CHECK(kl_read_file(P("lb/last-book"), buf, sizeof buf) > 0);
    CHECK_EQ_STR(buf, "/x/A.epub\n1111111111111111\n");
    char k[17];
    CHECK_EQ_INT(kl_last_book_key(buf, k), 0);
    CHECK_EQ_STR(k, "1111111111111111");
    CHECK_EQ_INT(kl_last_book_write(d, "/x/B\n.epub", "1111111111111111"), -1);
    CHECK_EQ_INT(kl_last_book_write(d, "/x/B.epub", "not-a-key-0000000"), -1);
    CHECK(kl_read_file(P("lb/last-book"), buf, sizeof buf) > 0);
    CHECK_EQ_STR(buf, "/x/A.epub\n1111111111111111\n");
    CHECK_EQ_INT(kl_last_book_write(P("missing"), "/x/A.epub", "1111111111111111"), -1);
    CHECK_EQ_INT(kl_last_book_key("/x/A.epub\n", k), -1);
    CHECK_EQ_INT(kl_last_book_key("/x/A.epub\n1111111111111111\r\n", k), 0);
}

/* Review focus 1: Settings > Reading writes single keys of the reader's
 * file in place; the reader's SIZE/FACE stay. */
static void test_reading_write_keeps_other_keys(void)
{
    mkdir(P("reader"), 0755);
    const char *path = P("reader/settings.conf");
    char buf[256];
    put(path, "SIZE=2\nFACE=literata\n");
    CHECK_EQ_INT(kl_conf_file_set(path, "FULL_EVERY", "20", KL_VAL_WORD), 0);
    CHECK(kl_read_file(path, buf, sizeof buf) > 0);
    CHECK_EQ_STR(buf, "SIZE=2\nFACE=literata\nFULL_EVERY=20\n");
    CHECK_EQ_INT(kl_conf_file_set(path, "SIZE", "5", KL_VAL_WORD), 0);
    CHECK(kl_read_file(path, buf, sizeof buf) > 0);
    CHECK_EQ_STR(buf, "SIZE=5\nFACE=literata\nFULL_EVERY=20\n");
    CHECK_EQ_INT(kl_conf_file_set(path, "FACE", "inter", KL_VAL_WORD), 0);
    CHECK(kl_read_file(path, buf, sizeof buf) > 0);
    CHECK_EQ_STR(buf, "SIZE=5\nFACE=inter\nFULL_EVERY=20\n");
}

static void test_full_every_cycle(void)
{
    CHECK_EQ_INT(kl_full_every_next(1), 3);
    CHECK_EQ_INT(kl_full_every_next(3), 6);
    CHECK_EQ_INT(kl_full_every_next(6), 10);
    CHECK_EQ_INT(kl_full_every_next(10), 20);
    CHECK_EQ_INT(kl_full_every_next(20), 0);
    CHECK_EQ_INT(kl_full_every_next(0), 1);
    CHECK_EQ_INT(kl_full_every_next(7), 10);
    CHECK_EQ_INT(kl_full_every_next(99), 0);
}

int main(void)
{
    printf("test_sleepprefs:\n");
    snprintf(tmp, sizeof tmp, "/tmp/test-sleepprefs-XXXXXX");
    if (!mkdtemp(tmp)) {
        perror("mkdtemp");
        return 1;
    }
    RUN(test_style);
    RUN(test_owner_line);
    RUN(test_sleep_plan);
    RUN(test_last_book_write);
    RUN(test_reading_write_keeps_other_keys);
    RUN(test_full_every_cycle);
    nftw(tmp, rm_cb, 16, FTW_DEPTH | FTW_PHYS);
    return TEST_SUMMARY("test_sleepprefs");
}
