/* Host tests: covercache.c (cover index file, PGM parsing, gray scaling). */
#define _GNU_SOURCE
#include "covercache.h"
#include "test-harness.h"

#include <ftw.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define K1 "0123456789abcdef"
#define K2 "fedcba9876543210"

static void test_cindex_roundtrip(void)
{
    kl_cindex_t x = {0};
    CHECK_EQ_INT(kl_cindex_put(&x, "documents/b.epub", 100, 5, K1, 'c', "Title B", "Auth"), 0);
    CHECK_EQ_INT(kl_cindex_put(&x, "a.pdf", 7, -3, K2, 'n', NULL, NULL), 0);
    CHECK_EQ_INT(kl_cindex_put(&x, "documents/S/c.epub", 1ULL << 40, 1700000000, K1, 'c', "T", ""), 0);
    CHECK_EQ_INT(x.n, 3);
    char *text;
    size_t len;
    CHECK_EQ_INT(kl_cindex_format(&x, &text, &len), 0);
    CHECK_EQ_INT(len, strlen(text));
    CHECK(strncmp(text, KL_CINDEX_HEADER "\n", strlen(KL_CINDEX_HEADER) + 1) == 0);
    kl_cindex_t y;
    CHECK_EQ_INT(kl_cindex_parse(text, &y), 0);
    free(text);
    CHECK_EQ_INT(y.n, 3);
    CHECK_EQ_INT(y.dirty, 0);
    if (y.n == 3) {
        CHECK(strcmp(y.v[0].path, "a.pdf") == 0);
        CHECK(strcmp(y.v[1].path, "documents/S/c.epub") == 0);
        CHECK(strcmp(y.v[2].path, "documents/b.epub") == 0);
        CHECK(strcmp(y.v[0].key, K2) == 0 && y.v[0].state == 'n');
        CHECK(y.v[0].title == NULL && y.v[0].author == NULL);
        CHECK_EQ_INT(y.v[0].mtime, -3);
        CHECK(strcmp(y.v[1].title, "T") == 0 && y.v[1].author == NULL);
        CHECK(y.v[1].size == (1ULL << 40) && y.v[1].mtime == 1700000000);
        CHECK(strcmp(y.v[2].title, "Title B") == 0 && strcmp(y.v[2].author, "Auth") == 0);
        CHECK(y.v[2].size == 100 && y.v[2].state == 'c');
    }
    kl_cindex_free(&x);
    kl_cindex_free(&y);
}

static void test_cindex_parse_garbage(void)
{
    const char *t =
        KL_CINDEX_HEADER "\n"
        K1 "\tc\t10\t20\tGood\t\"\"\tgood.epub\n"
        K1 "\tc\t10\n"
        "0123456789abcde\tc\t10\t20\t\"\"\t\"\"\tshortkey.epub\n"
        K1 "\tx\t10\t20\t\"\"\t\"\"\tbadstate.epub\n"
        "\n"
        K2 "\tn\t1\t2\t\"\"\t\"\"\tok2.epub\n"
        "0123456789ABCDEF\tc\t10\t20\t\"\"\t\"\"\tupper.epub\n"
        K1 "\tc\t10\t20\t\"\"\t\"\"\ttruncated.epub";
    kl_cindex_t x;
    CHECK_EQ_INT(kl_cindex_parse(t, &x), 0);
    CHECK_EQ_INT(x.n, 2);
    CHECK(kl_cindex_find(&x, "good.epub") != NULL);
    CHECK(kl_cindex_find(&x, "ok2.epub") != NULL);
    CHECK(kl_cindex_find(&x, "truncated.epub") == NULL);
    CHECK(kl_cindex_find(&x, "upper.epub") == NULL);
    kl_cindex_free(&x);
    CHECK_EQ_INT(kl_cindex_parse(K1 "\tc\t10\t20\t\"\"\t\"\"\tx.epub\n", &x), 0);
    CHECK_EQ_INT(x.n, 0);
    kl_cindex_free(&x);
    CHECK_EQ_INT(kl_cindex_parse("kindling-covers 2\n" K1 "\tc\t1\t2\t\"\"\t\"\"\tx\n", &x), 0);
    CHECK_EQ_INT(x.n, 0);
    kl_cindex_free(&x);
}

static void test_cindex_find_put_replace(void)
{
    kl_cindex_t x = {0};
    CHECK_EQ_INT(x.dirty, 0);
    CHECK_EQ_INT(kl_cindex_put(&x, "b.epub", 1, 1, K1, 'c', "A\tB\nC", NULL), 0);
    CHECK_EQ_INT(x.dirty, 1);
    CHECK_EQ_INT(kl_cindex_put(&x, "b.epub", 2, 2, K2, 'n', NULL, NULL), 0);
    CHECK_EQ_INT(x.n, 1);
    const kl_cidx_entry_t *e = kl_cindex_find(&x, "b.epub");
    CHECK(e && strcmp(e->key, K2) == 0 && e->size == 2 && e->title == NULL);
    CHECK(kl_cindex_find(&x, "zzz") == NULL);
    CHECK_EQ_INT(kl_cindex_put(&x, "bad\tpath", 1, 1, K1, 'c', NULL, NULL), -1);
    CHECK_EQ_INT(kl_cindex_put(&x, "bad\npath", 1, 1, K1, 'c', NULL, NULL), -1);
    CHECK_EQ_INT(x.n, 1);
    CHECK_EQ_INT(kl_cindex_put(&x, "k.epub", 1, 1, "0123456789ABCDEF", 'c', NULL, NULL), -1);
    CHECK_EQ_INT(kl_cindex_put(&x, "k.epub", 1, 1, "abc", 'c', NULL, NULL), -1);
    CHECK_EQ_INT(kl_cindex_put(&x, "k.epub", 1, 1, K1, 'x', NULL, NULL), -1);
    CHECK_EQ_INT(kl_cindex_rename(&x, "b.epub", NULL), -1);
    CHECK_EQ_INT(x.n, 1);
    CHECK_EQ_INT(kl_cindex_put(&x, "t.epub", 1, 1, K1, 'c', "A\tB\nC", NULL), 0);
    e = kl_cindex_find(&x, "t.epub");
    CHECK(e && strcmp(e->title, "A B C") == 0);
    CHECK_EQ_INT(kl_cindex_put(&x, "m.epub", 1, 1, K1, 'c', NULL, NULL), 0);
    CHECK_EQ_INT(kl_cindex_rename(&x, "b.epub", "z.epub"), 0);
    CHECK_EQ_INT(kl_cindex_rename(&x, "nope", "q"), -1);
    CHECK_EQ_INT(x.n, 3);
    CHECK(strcmp(x.v[0].path, "m.epub") == 0 && strcmp(x.v[1].path, "t.epub") == 0 &&
          strcmp(x.v[2].path, "z.epub") == 0);
    CHECK(kl_cindex_find(&x, "b.epub") == NULL);
    CHECK(strcmp(kl_cindex_find(&x, "z.epub")->key, K2) == 0);
    kl_cindex_remove(&x, "z.epub");
    kl_cindex_remove(&x, "t.epub");
    kl_cindex_remove(&x, "m.epub");
    kl_cindex_remove(&x, "m.epub");
    CHECK_EQ_INT(x.n, 0);
    kl_cindex_free(&x);
}

static int rm_cb(const char *p, const struct stat *s, int f, struct FTW *w)
{
    (void)s;
    (void)f;
    (void)w;
    return remove(p);
}

static void test_cindex_save_load(void)
{
    char dir[PATH_MAX], file[PATH_MAX];
    snprintf(dir, sizeof dir, "%s/kl-cc-XXXXXX", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
    CHECK(mkdtemp(dir) != NULL);
    snprintf(file, sizeof file, "%s/index", dir);
    kl_cindex_t x = {0}, y;
    CHECK_EQ_INT(kl_cindex_load(file, &y), 0);
    CHECK_EQ_INT(y.n, 0);
    kl_cindex_free(&y);
    kl_cindex_put(&x, "a.epub", 5, 6, K1, 'c', "T", "A");
    kl_cindex_put(&x, "d/b.pdf", 7, 8, K2, 'n', NULL, NULL);
    CHECK_EQ_INT(x.dirty, 1);
    CHECK_EQ_INT(kl_cindex_save(file, &x), 0);
    CHECK_EQ_INT(x.dirty, 0);
    CHECK_EQ_INT(kl_cindex_load(file, &y), 0);
    CHECK_EQ_INT(y.n, 2);
    if (y.n == 2) {
        CHECK(strcmp(y.v[0].path, "a.epub") == 0 && strcmp(y.v[0].title, "T") == 0 &&
              strcmp(y.v[0].author, "A") == 0 && y.v[0].size == 5 && y.v[0].mtime == 6);
        CHECK(strcmp(y.v[1].path, "d/b.pdf") == 0 && y.v[1].state == 'n' && y.v[1].title == NULL);
    }
    kl_cindex_free(&x);
    kl_cindex_free(&y);
    nftw(dir, rm_cb, 8, FTW_DEPTH | FTW_PHYS);
}

static size_t mk_pgm(uint8_t *buf, const char *hdr, size_t px)
{
    size_t h = strlen(hdr);
    memcpy(buf, hdr, h);
    memset(buf + h, 7, px);
    return h + px;
}

static void test_pgm_parse(void)
{
    uint8_t b[64];
    kl_gray_t g;
    size_t n = mk_pgm(b, "P5\n2 2\n255\n", 4);
    CHECK_EQ_INT(kl_pgm_parse(b, n, &g), 0);
    CHECK(g.w == 2 && g.h == 2 && g.px && g.px[3] == 7);
    kl_gray_free(&g);
    n = mk_pgm(b, "P5\n# x\n2 2\n255\n", 4);
    CHECK_EQ_INT(kl_pgm_parse(b, n, &g), 0);
    CHECK(g.w == 2 && g.h == 2);
    kl_gray_free(&g);
    n = mk_pgm(b, "P5\n2 2\n65535\n", 8);
    CHECK_EQ_INT(kl_pgm_parse(b, n, &g), -1);
    n = mk_pgm(b, "P5\n2 2\n255\n", 3);
    CHECK_EQ_INT(kl_pgm_parse(b, n, &g), -1);
    n = mk_pgm(b, "P5\n0 2\n255\n", 4);
    CHECK_EQ_INT(kl_pgm_parse(b, n, &g), -1);
    n = mk_pgm(b, "P5\n2000 2\n255\n", 4);
    CHECK_EQ_INT(kl_pgm_parse(b, n, &g), -1);
    n = mk_pgm(b, "P6\n2 2\n255\n", 12);
    CHECK_EQ_INT(kl_pgm_parse(b, n, &g), -1);
}

static void test_gray_scale(void)
{
    uint8_t px[16];
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++)
            px[y * 4 + x] = x < 2 ? 0 : 255;
    kl_gray_t g = {4, 4, px};
    uint8_t d[4];
    kl_gray_scale(&g, d, 2, 2);
    CHECK(d[0] == 0 && d[1] == 255 && d[2] == 0 && d[3] == 255);

    uint8_t *big = malloc(150 * 200);
    memset(big, 128, 150 * 200);
    kl_gray_t g2 = {150, 200, big};
    uint8_t *out = malloc(48 * 64);
    kl_gray_scale(&g2, out, 48, 64);
    int ok = 1;
    for (int i = 0; i < 48 * 64; i++)
        ok &= out[i] == 128;
    CHECK(ok);
    free(big);
    free(out);

    uint8_t p3[9] = {0, 10, 20, 30, 40, 50, 60, 70, 81}; /* sum 361 -> 40.1 */
    kl_gray_t g3 = {3, 3, p3};
    uint8_t one;
    kl_gray_scale(&g3, &one, 1, 1);
    CHECK_EQ_INT(one, 40);
}

int main(void)
{
    printf("test_covercache\n");
    RUN(test_cindex_roundtrip);
    RUN(test_cindex_parse_garbage);
    RUN(test_cindex_find_put_replace);
    RUN(test_cindex_save_load);
    RUN(test_pgm_parse);
    RUN(test_gray_scale);
    return TEST_SUMMARY("test_covercache");
}
