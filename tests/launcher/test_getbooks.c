/* Host tests: Get Books records, editions, network state, sentences
 * (gbstore.c). */
#define _GNU_SOURCE
#include "gbstore.h"
#include "test-harness.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CHECK_EQ_STR(a, b)                                                       \
    do {                                                                         \
        const char *th_x = (a), *th_y = (b);                                     \
        th_checks++;                                                             \
        if (!th_x || strcmp(th_x, th_y) != 0) {                                  \
            th_failures++;                                                       \
            fprintf(stderr, "%s:%d: CHECK_EQ_STR failed: \"%s\" vs \"%s\"\n",     \
                    __FILE__, __LINE__, th_x ? th_x : "(null)", th_y);           \
        }                                                                        \
    } while (0)

static char tmp[256];

static const char *P(const char *rel)
{
    static char b[4][512];
    static int i;
    i = (i + 1) % 4;
    snprintf(b[i], sizeof b[i], "%s/%s", tmp, rel);
    return b[i];
}

static void put(const char *path, const char *mode, const char *text)
{
    FILE *f = fopen(path, mode);
    if (!f) {
        perror(path);
        exit(1);
    }
    fputs(text, f);
    fclose(f);
}

static void test_gb_records(void)
{
    mkdir(P("documents"), 0755);
    mkdir(P("documents/Downloaded"), 0755);
    put(P("documents/Downloaded/Jane Austen - Emma.epub"), "w", "x");
    put(P("documents/Downloaded/Other.epub"), "w", "y");
    const char *rec = P("downloads");
    unlink(rec);
    CHECK_EQ_INT(gb_record_append(rec, "gutenberg", "158", "https://x/158.epub",
                                  "documents/Downloaded/Jane Austen - Emma.epub"), 0);
    put(rec, "a", "bad\tthree\tfields\n");
    /* hostile fields: tabs and newlines can't break the line */
    CHECK_EQ_INT(gb_record_append(rec, "wikisource", "Emma\t(es)\n", "https://y",
                                  "documents/Downloaded/Other.epub"), 0);
    gb_records_t r = {0};
    CHECK_EQ_INT(gb_records_load(rec, &r), 0);
    CHECK_EQ_INT(r.n, 2);
    if (r.n == 2) {
        CHECK_EQ_STR(r.v[0].source, "gutenberg");
        CHECK_EQ_STR(r.v[0].id, "158");
        CHECK_EQ_STR(r.v[1].id, "Emma (es)");
    }
    char buf[PATH_MAX];
    const char *p = gb_on_shelf(&r, tmp, "gutenberg", "158", buf, sizeof buf);
    CHECK_EQ_STR(p, P("documents/Downloaded/Jane Austen - Emma.epub"));
    CHECK(gb_on_shelf(&r, tmp, "gutenberg", "159", buf, sizeof buf) == NULL);
    CHECK(gb_on_shelf(&r, tmp, "archive", "158", buf, sizeof buf) == NULL);
    unlink(P("documents/Downloaded/Jane Austen - Emma.epub"));
    CHECK(gb_on_shelf(&r, tmp, "gutenberg", "158", buf, sizeof buf) == NULL);
    gb_records_free(&r);
    /* a missing file is zero records */
    CHECK_EQ_INT(gb_records_load(P("no-such-file"), &r), 0);
    CHECK_EQ_INT(r.n, 0);
    gb_records_free(&r);
    /* a record pointing outside the root is ignored */
    put(rec, "w", "x\t1\tu\t../escape.epub\nx\t2\tu\t/etc/passwd\n");
    CHECK_EQ_INT(gb_records_load(rec, &r), 0);
    CHECK(gb_on_shelf(&r, tmp, "x", "1", buf, sizeof buf) == NULL);
    CHECK(gb_on_shelf(&r, tmp, "x", "2", buf, sizeof buf) == NULL);
    gb_records_free(&r);
}

static void test_gb_norm(void)
{
    char a[256], b[256];
    gb_norm_author("Austen, Jane", a, sizeof a);
    gb_norm_author("Jane Austen", b, sizeof b);
    CHECK_EQ_STR(a, "jane austen");
    CHECK_EQ_STR(b, "jane austen");
    gb_norm_title("The Adventures of Tom Sawyer!", a, sizeof a);
    gb_norm_title("adventures of tom sawyer", b, sizeof b);
    CHECK_EQ_STR(a, b);
    CHECK_EQ_STR(a, "adventures of tom sawyer");
    gb_norm_title("A", a, sizeof a);
    CHECK_EQ_STR(a, "a");
    gb_norm_title("  An   Essay -- on Man ", a, sizeof a);
    CHECK_EQ_STR(a, "essay on man");
    gb_norm_author("", a, sizeof a);
    CHECK_EQ_STR(a, "");
    gb_norm_author("Galdós, Benito Pérez", a, sizeof a);
    CHECK_EQ_STR(a, "benito pérez galdós");
    /* a tiny buffer is still terminated */
    gb_norm_title("Pride and Prejudice", a, 5);
    CHECK_EQ_INT((int)strlen(a), 4);
}

static void test_gb_have_edition(void)
{
    kl_booklist_t l = {0};
    CHECK_EQ_INT(kl_library_add(&l, "/x/pp.epub", "", 1, 0, KL_FMT_EPUB), 0);
    CHECK_EQ_INT(kl_library_add(&l, "/x/nometa.epub", "", 1, 0, KL_FMT_EPUB), 0);
    CHECK_EQ_INT(kl_book_set_meta(&l.v[0], "Pride and Prejudice", "Jane Austen"), 0);
    CHECK_EQ_INT(gb_have_edition(&l, "PRIDE AND PREJUDICE", "Austen, Jane"), 1);
    CHECK_EQ_INT(gb_have_edition(&l, "Pride and Prejudice", ""), 0);
    CHECK_EQ_INT(gb_have_edition(&l, "Emma", "Jane Austen"), 0);
    CHECK_EQ_INT(gb_have_edition(&l, "", ""), 0);
    CHECK_EQ_INT(gb_have_edition(NULL, "Emma", "Jane Austen"), 0);
    kl_library_free(&l);
}

static void test_gb_net_state(void)
{
    CHECK_EQ_INT(gb_net_state(1, 1, 0), GB_NET_OK);
    CHECK_EQ_INT(gb_net_state(0, 1, 1), GB_NET_AIRPLANE);
    CHECK_EQ_INT(gb_net_state(0, 0, 0), GB_NET_WIFI_OFF);
    CHECK_EQ_INT(gb_net_state(0, 0, 1), GB_NET_NOT_CONNECTED);
}

static void test_gb_error_text_tls_mentions_clock(void)
{
    CHECK(strstr(gb_error_text(11), "clock") != NULL);
    /* 18: an untrusted certificate is not the clock */
    CHECK_EQ_STR(gb_error_text(18),
                 "This site's certificate isn't trusted by the Kindle. Try another source.");
    CHECK(strstr(gb_error_text(18), "clock") == NULL);
    for (int c = 10; c <= 18; c++) {
        const char *t = gb_error_text(c);
        size_t n = strlen(t);
        CHECK(n > 1 && t[n - 1] == '.');
    }
    CHECK_EQ_STR(gb_error_text(42), "Something went wrong (code 42).");
    CHECK(strstr(gb_error_text(17), "100 MB") != NULL);
}

static void test_gb_row_meta(void)
{
    fk_result_t r;
    char m[256];
    memset(&r, 0, sizeof r);
    strcpy(r.author, "Jane Austen");
    strcpy(r.lang, "es");
    strcpy(r.source, "gutenberg");
    strcpy(r.format, "epub");
    gb_row_meta(&r, m, sizeof m);
    CHECK_EQ_STR(m, "Jane Austen \xc2\xb7 ES \xc2\xb7 Gutenberg");
    strcpy(r.source, "wikipedia");
    strcpy(r.format, "pdf");
    gb_row_meta(&r, m, sizeof m);
    CHECK_EQ_STR(m, "Jane Austen \xc2\xb7 ES \xc2\xb7 Wikipedia \xc2\xb7 Article");
    memset(&r, 0, sizeof r);
    strcpy(r.source, "archive");
    strcpy(r.format, "pdf");
    gb_row_meta(&r, m, sizeof m);
    CHECK_EQ_STR(m, "Internet Archive \xc2\xb7 PDF");
    strcpy(r.format, "cbz");
    gb_row_meta(&r, m, sizeof m);
    CHECK_EQ_STR(m, "Internet Archive \xc2\xb7 CBZ");
    strcpy(r.source, "nosuch");
    strcpy(r.format, "epub");
    gb_row_meta(&r, m, sizeof m);
    CHECK_EQ_STR(m, "nosuch");
}

static void test_gb_details_text(void)
{
    fk_result_t r;
    char m[1024];
    memset(&r, 0, sizeof r);
    strcpy(r.author, "Jane Austen");
    strcpy(r.source, "gutenberg");
    strcpy(r.format, "epub");
    strcpy(r.summary, "A novel.");
    gb_details_text(&r, 0, m, sizeof m);
    CHECK_EQ_STR(m, "Jane Austen \xc2\xb7 Gutenberg\n\nA novel.");
    /* a failed download: the reason, every time, before the summary */
    gb_details_text(&r, 18, m, sizeof m);
    CHECK_EQ_STR(m, "Jane Austen \xc2\xb7 Gutenberg\n\nDownload failed: This site's certificate "
                    "isn't trusted by the Kindle. Try another source.\n\nA novel.");
    r.summary[0] = '\0';
    gb_details_text(&r, 11, m, sizeof m);
    CHECK(!strncmp(m, "Jane Austen \xc2\xb7 Gutenberg\n\nDownload failed: Couldn't check", 52));
    CHECK(strstr(m, "clock") != NULL && m[strlen(m) - 1] == '.');
    gb_details_text(&r, 0, m, sizeof m);
    CHECK_EQ_STR(m, "Jane Austen \xc2\xb7 Gutenberg");
    gb_details_text(&r, 18, m, 40); /* cut, still terminated */
    CHECK(strlen(m) == 39);
}

int main(void)
{
    snprintf(tmp, sizeof tmp, "%s/kl-gb.XXXXXX", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
    if (!mkdtemp(tmp)) {
        perror("mkdtemp");
        return 1;
    }
    printf("test_getbooks\n");
    RUN(test_gb_records);
    RUN(test_gb_norm);
    RUN(test_gb_have_edition);
    RUN(test_gb_net_state);
    RUN(test_gb_error_text_tls_mentions_clock);
    RUN(test_gb_row_meta);
    RUN(test_gb_details_text);
    char cmd[300];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", tmp);
    if (system(cmd) != 0)
        fprintf(stderr, "could not remove %s\n", tmp);
    return TEST_SUMMARY("test_getbooks");
}
