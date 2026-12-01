/* Host unit tests for kindling-reader's pure modules. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "coverfmt.h"
#include "events.h"
#include "kindle-eink.h"
#include "menu.h"
#include "policy.h"
#include "store.h"
#include "style.h"
#include "test-harness.h"
#include "toc.h"

static void test_size_ladder(void)
{
    CHECK_EQ_INT(rd_size_px[RD_SIZE_DEFAULT], 36);
    for (int i = 1; i < RD_SIZE_COUNT; i++)
        CHECK(rd_size_px[i] > rd_size_px[i - 1]);
    CHECK_EQ_INT(rd_size_clamp(-1), 0);
    CHECK_EQ_INT(rd_size_clamp(9), 5);
    CHECK_EQ_INT(rd_size_clamp(3), 3);
}

static void test_faces(void)
{
    rd_face_t f = RD_FACE_INTER;
    CHECK(strcmp(rd_face_name(RD_FACE_INTER), "Inter") == 0);
    CHECK(strcmp(rd_face_name(RD_FACE_LITERATA), "Literata") == 0);
    CHECK(strcmp(rd_face_key(RD_FACE_LITERATA), "literata") == 0);
    CHECK(rd_face_from_key("literata", &f) == 0 && f == RD_FACE_LITERATA);
    CHECK(rd_face_from_key("inter", &f) == 0 && f == RD_FACE_INTER);
    CHECK(rd_face_from_key("Comic", &f) == -1);
}

static void test_user_css(void)
{
    char buf[4096], small[16];
    CHECK_EQ_INT(rd_user_css(RD_FACE_INTER, "/f", buf, sizeof buf), 0);
    CHECK(strstr(buf, "src: url(/f/Inter-Regular.ttf)") != NULL);
    CHECK(strstr(buf, "src: url(/f/Inter-Bold.ttf)") != NULL);
    CHECK(strstr(buf, "src: url(/f/Inter-Italic.ttf)") != NULL);
    CHECK(strstr(buf, "src: url(/f/Inter-BoldItalic.ttf)") != NULL);
    CHECK(strncmp(buf, "@font-face", 10) == 0);
    CHECK(strstr(buf, "font-family: \"Inter\" !important") != NULL);
    CHECK(strstr(buf, "text-align: left") != NULL);
    CHECK(strstr(buf, "@page { margin: 40px 32px 56px 32px }") != NULL);
    CHECK(strstr(buf, "html, body { margin: 0 !important; padding: 0 !important; }") != NULL);
    CHECK_EQ_INT(RD_LAYOUT_VERSION, 2);
    CHECK(strstr(buf, "hyphens: auto") == NULL);
    CHECK(strstr(buf, "justify") == NULL);
    CHECK_EQ_INT(rd_user_css(RD_FACE_INTER, "/f", small, sizeof small), -1);
}

static void test_font_dir(void)
{
    unsetenv("KINDLING_READER_FONTS");
    CHECK(strcmp(rd_font_dir(), RD_FONT_DIR) == 0);
    setenv("KINDLING_READER_FONTS", "/x", 1);
    CHECK(strcmp(rd_font_dir(), "/x") == 0);
    setenv("KINDLING_READER_FONTS", "", 1);
    CHECK(strcmp(rd_font_dir(), RD_FONT_DIR) == 0);
    unsetenv("KINDLING_READER_FONTS");
}

/* ---- store ------------------------------------------------------------- */

static char tmpl_dir[256];

static void mk_tmp(void)
{
    const char *base = getenv("TMPDIR");
    snprintf(tmpl_dir, sizeof tmpl_dir, "%s/rdstore-XXXXXX", base ? base : "/tmp");
    if (!mkdtemp(tmpl_dir)) {
        perror("mkdtemp");
        exit(2);
    }
}

static void rm_tmp(void)
{
    char cmd[320];
    snprintf(cmd, sizeof cmd, "chmod -R u+rwx '%s'; rm -rf '%s'", tmpl_dir, tmpl_dir);
    if (system(cmd) != 0)
        fprintf(stderr, "cleanup failed\n");
}

static void put_file(const char *name, const unsigned char *d, size_t n)
{
    char path[512];
    snprintf(path, sizeof path, "%s/%s", tmpl_dir, name);
    FILE *f = fopen(path, "wb");
    if (!f || fwrite(d, 1, n, f) != n)
        exit(2);
    fclose(f);
}

static int key_of(const char *name, rd_key_t *k)
{
    char path[512];
    snprintf(path, sizeof path, "%s/%s", tmpl_dir, name);
    return rd_book_key(path, k);
}

static void test_fnv1a64(void)
{
    CHECK(rd_fnv1a64(0xcbf29ce484222325ULL, "a", 1) == 0xaf63dc4c8601ec8cULL);
    CHECK(rd_fnv1a64(0xcbf29ce484222325ULL, "", 0) == 0xcbf29ce484222325ULL);
}

static void test_book_key(void)
{
    mk_tmp();
    static unsigned char buf[100 * 1024];
    for (size_t i = 0; i < sizeof buf; i++)
        buf[i] = (unsigned char)(i * 7 + 3);
    put_file("a.epub", buf, sizeof buf);
    put_file("b.epub", buf, sizeof buf);
    rd_key_t ka, kb, kc, kd;
    CHECK_EQ_INT(key_of("a.epub", &ka), 0);
    CHECK_EQ_INT(key_of("b.epub", &kb), 0);
    CHECK(strcmp(ka.hex, kb.hex) == 0);
    CHECK_EQ_INT(strlen(ka.hex), 16);
    for (int i = 0; i < 16; i++)
        CHECK((ka.hex[i] >= '0' && ka.hex[i] <= '9') || (ka.hex[i] >= 'a' && ka.hex[i] <= 'f'));
    buf[100] ^= 1;
    put_file("c.epub", buf, sizeof buf);
    CHECK_EQ_INT(key_of("c.epub", &kc), 0);
    CHECK(strcmp(ka.hex, kc.hex) != 0);
    buf[100] ^= 1;
    buf[80000] ^= 1; /* beyond the first 64 KiB: documented collision */
    put_file("d.epub", buf, sizeof buf);
    CHECK_EQ_INT(key_of("d.epub", &kd), 0);
    CHECK(strcmp(ka.hex, kd.hex) == 0);
    CHECK_EQ_INT(key_of("missing.epub", &kd), -1);
    rm_tmp();
}

static void test_pos_roundtrip(void)
{
    int chf[3] = {0, 999999, 500000};
    for (int i = 0; i < 3; i++) {
        rd_pos_t p = {7, 12, chf[i], 4, RD_FACE_INTER, RD_LAYOUT_VERSION}, q;
        char buf[256];
        memset(&q, 0xAA, sizeof q);
        CHECK_EQ_INT(rd_pos_format(&p, buf, sizeof buf), 0);
        CHECK_EQ_INT(rd_pos_parse(buf, &q), 0);
        CHECK(q.chapter == 7 && q.page == 12 && q.chfrac == chf[i] && q.size_idx == 4 &&
              q.face == RD_FACE_INTER && q.layout == RD_LAYOUT_VERSION);
    }
    rd_pos_t p = {0, 0, 0, 0, RD_FACE_LITERATA, 1};
    char tiny[8];
    CHECK_EQ_INT(rd_pos_format(&p, tiny, sizeof tiny), -1);
}

static void test_pos_parse_garbage(void)
{
    rd_pos_t q;
    const char *ok = "VERSION=1\nCHAPTER=3\nPAGE=4\nCHFRAC=5\nSIZE=2\nFACE=inter\nLAYOUT=1\n";
    CHECK_EQ_INT(rd_pos_parse(ok, &q), 0);
    CHECK_EQ_INT(rd_pos_parse("", &q), -1);
    CHECK_EQ_INT(rd_pos_parse("CHFRAC=x\n", &q), -1);
    CHECK_EQ_INT(rd_pos_parse("VERSION=2\nCHAPTER=3\nPAGE=4\nCHFRAC=5\nSIZE=2\nFACE=inter\nLAYOUT=1\n", &q), -1);
    CHECK_EQ_INT(rd_pos_parse("VERSION=1\nCHAPTER=-1\nPAGE=4\nCHFRAC=5\nSIZE=2\nFACE=inter\nLAYOUT=1\n", &q), -1);
    CHECK_EQ_INT(rd_pos_parse("VERSION=1\nCHAPTER=3\nPAGE=4\nCHFRAC=1000000\nSIZE=2\nFACE=inter\nLAYOUT=1\n", &q), -1);
    CHECK_EQ_INT(rd_pos_parse("VERSION=1\nCHAPTER=3\nPAGE=4\nCHFRAC=-1\nSIZE=2\nFACE=inter\nLAYOUT=1\n", &q), -1);
    CHECK_EQ_INT(rd_pos_parse("VERSION=1\nCHAPTER=3\nPAGE=4\nCHFRAC=5\nSIZE=2\nFACE=comic\nLAYOUT=1\n", &q), -1);
    CHECK_EQ_INT(rd_pos_parse("VERSION=1\nCHAPTER=3\nPAGE=4\nCHFRAC=5\nSIZE=2\nFACE=inter\nLAYOU", &q), -1);
    CHECK_EQ_INT(rd_pos_parse("VERSION=1\nCHAPTER=3\nPAGE=4\nCHFRAC=5\nSIZE=2\nFACE=inter\nLAYOUT=", &q), -1);
    CHECK_EQ_INT(rd_pos_parse("VERSION=1\nCHAPTER=3\nPAGE=4\nCHFRAC=5\nSIZE=2\nFACE=inter\nLAYOUT=1x\n", &q), -1);
}

static void test_pos_save_load(void)
{
    mk_tmp();
    setenv("KINDLING_STORAGE", tmpl_dir, 1);
    char dir[512], path[600];
    CHECK_EQ_INT(rd_state_dir(dir, sizeof dir), 0);
    CHECK_EQ_INT(rd_state_mkdir(), 0);
    CHECK_EQ_INT(rd_state_mkdir(), 0); /* idempotent */
    struct stat st;
    snprintf(path, sizeof path, "%s/kindling/reader", tmpl_dir);
    CHECK(strcmp(dir, path) == 0);
    CHECK(stat(path, &st) == 0 && S_ISDIR(st.st_mode));
    rd_key_t k = {"0123456789abcdef"};
    rd_pos_t p = {2, 9, 123456, 3, RD_FACE_INTER, 1}, q;
    CHECK_EQ_INT(rd_pos_load(&k, &q), -1);
    CHECK_EQ_INT(rd_pos_save(&k, &p), 0);
    CHECK_EQ_INT(rd_pos_load(&k, &q), 0);
    CHECK(q.chapter == 2 && q.page == 9 && q.chfrac == 123456 && q.size_idx == 3 &&
          q.face == RD_FACE_INTER && q.layout == 1);
    snprintf(path, sizeof path, "%s/kindling/reader/0123456789abcdef.pos.tmp", tmpl_dir);
    CHECK(stat(path, &st) != 0);
    unsetenv("KINDLING_STORAGE");
    rm_tmp();
}

static void test_pos_save_unwritable_dir(void)
{
    if (geteuid() == 0)
        return;
    mk_tmp();
    chmod(tmpl_dir, 0555);
    setenv("KINDLING_STORAGE", tmpl_dir, 1);
    rd_key_t k = {"0123456789abcdef"};
    rd_pos_t p = {0, 0, 0, 2, RD_FACE_LITERATA, 1};
    CHECK_EQ_INT(rd_state_mkdir(), -1);
    CHECK_EQ_INT(rd_pos_save(&k, &p), -1);
    unsetenv("KINDLING_STORAGE");
    rm_tmp();
}

static void test_pos_resolve(void)
{
    rd_pos_t p = {3, 30, 500000, 2, RD_FACE_LITERATA, 1};
    CHECK_EQ_INT(rd_pos_resolve(&p, 1, 2, RD_FACE_LITERATA, 100), 30);
    CHECK_EQ_INT(rd_pos_resolve(&p, 1, 2, RD_FACE_LITERATA, 10), 9);
    CHECK_EQ_INT(rd_pos_resolve(&p, 1, 3, RD_FACE_LITERATA, 40), 20);
    CHECK_EQ_INT(rd_pos_resolve(&p, 1, 2, RD_FACE_INTER, 40), 20);
    CHECK_EQ_INT(rd_pos_resolve(&p, 2, 2, RD_FACE_LITERATA, 40), 20);
    CHECK_EQ_INT(rd_pos_resolve(&p, 1, 2, RD_FACE_LITERATA, 0), 0);
    CHECK_EQ_INT(rd_pos_resolve(&p, 1, 3, RD_FACE_LITERATA, -5), 0);
    p.page = -4;
    CHECK_EQ_INT(rd_pos_resolve(&p, 1, 2, RD_FACE_LITERATA, 10), 0);
    p.chfrac = 999999;
    CHECK_EQ_INT(rd_pos_resolve(&p, 1, 3, RD_FACE_LITERATA, 2000000000), 1999998000);
}

static void test_chfrac(void)
{
    CHECK_EQ_INT(rd_chfrac(20, 40), 500000);
    CHECK_EQ_INT(rd_chfrac(39, 40), 975000);
    CHECK_EQ_INT(rd_chfrac(40, 40), 999999);
    CHECK_EQ_INT(rd_chfrac(99, 40), 999999);
    CHECK_EQ_INT(rd_chfrac(-3, 40), 0);
    CHECK_EQ_INT(rd_chfrac(5, 0), 0);
}

static void test_settings_defaults(void)
{
    mk_tmp();
    setenv("KINDLING_STORAGE", tmpl_dir, 1);
    rd_settings_t s = {99, RD_FACE_INTER};
    rd_settings_load(&s);
    CHECK(s.size_idx == RD_SIZE_DEFAULT && s.face == RD_FACE_LITERATA);
    CHECK_EQ_INT(rd_state_mkdir(), 0);
    rd_settings_t w = {4, RD_FACE_INTER};
    CHECK_EQ_INT(rd_settings_save(&w), 0);
    memset(&s, 0, sizeof s);
    rd_settings_load(&s);
    CHECK(s.size_idx == 4 && s.face == RD_FACE_INTER);
    unsetenv("KINDLING_STORAGE");
    rm_tmp();
}

static void write_settings(const char *data, size_t n)
{
    char path[600];
    snprintf(path, sizeof path, "%s/kindling/reader/settings.conf", tmpl_dir);
    FILE *f = fopen(path, "wb");
    if (!f || fwrite(data, 1, n, f) != n)
        exit(2);
    fclose(f);
}

static void test_settings_garbage_defaults(void)
{
    mk_tmp();
    setenv("KINDLING_STORAGE", tmpl_dir, 1);
    rd_state_mkdir();
    rd_settings_t s;
    write_settings("SIZE=99\nFACE=comic\n", 19);
    rd_settings_load(&s);
    CHECK(s.size_idx == 5 && s.face == RD_FACE_LITERATA);
    write_settings("SIZE=abc\nFACE=inter\n", 20);
    rd_settings_load(&s);
    CHECK(s.size_idx == RD_SIZE_DEFAULT && s.face == RD_FACE_INTER);
    write_settings("\xff\xfe\x00\x01 junk\x80\n=\n==", 15);
    rd_settings_load(&s);
    CHECK(s.size_idx == RD_SIZE_DEFAULT && s.face == RD_FACE_LITERATA);
    unsetenv("KINDLING_STORAGE");
    rm_tmp();
}

static rd_pages_t mkpages(int size_px, int n)
{
    static int ring[32][8], ri;
    int *arr = ring[ri++ % 32];
    for (int i = 0; i < n; i++)
        arr[i] = 10 * (i + 1) + size_px % 7;
    rd_pages_t e = {RD_LAYOUT_VERSION, size_px, RD_FACE_LITERATA, 758, 1024, n, arr, 0};
    return e;
}

static void test_pages_put_find(void)
{
    char a[4096], b[4096];
    rd_pages_t e36 = mkpages(36, 3), e40 = mkpages(40, 2), out;
    CHECK_EQ_INT(rd_pages_put(NULL, &e36, a, sizeof a), 0);
    CHECK_EQ_INT(rd_pages_put(a, &e40, b, sizeof b), 0);
    CHECK_EQ_INT(rd_pages_find(b, RD_LAYOUT_VERSION, 36, RD_FACE_LITERATA, 758, 1024, &out), 0);
    CHECK(out.nchapters == 3 && out.pages[0] == 10 + 36 % 7 && out.pages[2] == 30 + 36 % 7);
    CHECK_EQ_INT(out.total, 60 + 3 * (36 % 7));
    rd_pages_free(&out);
    CHECK_EQ_INT(rd_pages_find(b, RD_LAYOUT_VERSION, 40, RD_FACE_LITERATA, 758, 1024, &out), 0);
    CHECK(out.nchapters == 2);
    CHECK_EQ_INT(out.total, 30 + 2 * (40 % 7));
    rd_pages_free(&out);
    CHECK_EQ_INT(rd_pages_find(b, RD_LAYOUT_VERSION, 46, RD_FACE_LITERATA, 758, 1024, &out), -1);
    /* replace */
    rd_pages_t again = mkpages(36, 1);
    CHECK_EQ_INT(rd_pages_put(b, &again, a, sizeof a), 0);
    int lines = 0;
    for (const char *p = a; *p; p++)
        lines += *p == '\n';
    CHECK_EQ_INT(lines, 3); /* header + 2 entries */
    CHECK_EQ_INT(rd_pages_find(a, RD_LAYOUT_VERSION, 36, RD_FACE_LITERATA, 758, 1024, &out), 0);
    CHECK(out.nchapters == 1);
    rd_pages_free(&out);
    /* 14 distinct keep the newest 12 */
    char *cur = calloc(1, 16384), *nxt = calloc(1, 16384);
    for (int i = 0; i < 14; i++) {
        rd_pages_t e = mkpages(20 + i, 2);
        CHECK_EQ_INT(rd_pages_put(cur, &e, nxt, 16384), 0);
        char *t = cur; cur = nxt; nxt = t;
    }
    lines = 0;
    for (const char *p = cur; *p; p++)
        lines += *p == '\n';
    CHECK_EQ_INT(lines, 13);
    CHECK_EQ_INT(rd_pages_find(cur, RD_LAYOUT_VERSION, 20, RD_FACE_LITERATA, 758, 1024, &out), -1);
    CHECK_EQ_INT(rd_pages_find(cur, RD_LAYOUT_VERSION, 21, RD_FACE_LITERATA, 758, 1024, &out), -1);
    CHECK_EQ_INT(rd_pages_find(cur, RD_LAYOUT_VERSION, 22, RD_FACE_LITERATA, 758, 1024, &out), 0);
    rd_pages_free(&out);
    CHECK_EQ_INT(rd_pages_find(cur, RD_LAYOUT_VERSION, 33, RD_FACE_LITERATA, 758, 1024, &out), 0);
    rd_pages_free(&out);
    free(cur);
    free(nxt);
    /* too small output */
    char tiny[10];
    CHECK_EQ_INT(rd_pages_put(NULL, &e36, tiny, sizeof tiny), -1);
}

static void test_pages_other_layout_ignored(void)
{
    rd_pages_t out;
    const char *t = "kindling-reader-pages 1\nL0 36 literata 758x1024 2 10 20\n"
                    "L1 36 literata 600x800 2 10 20\n"
                    "L1 40 literata 758x1024 3 10 20\n";
    CHECK_EQ_INT(rd_pages_find(t, 1, 36, RD_FACE_LITERATA, 758, 1024, &out), -1);
    CHECK_EQ_INT(rd_pages_find(t, 0, 36, RD_FACE_LITERATA, 758, 1024, &out), 0);
    rd_pages_free(&out);
    CHECK_EQ_INT(rd_pages_find(t, 1, 36, RD_FACE_LITERATA, 600, 800, &out), 0);
    rd_pages_free(&out);
    CHECK_EQ_INT(rd_pages_find(t, 1, 40, RD_FACE_LITERATA, 758, 1024, &out), -1); /* short line */
    CHECK_EQ_INT(rd_pages_find("garbage", 1, 36, RD_FACE_LITERATA, 758, 1024, &out), -1);
    CHECK_EQ_INT(rd_pages_find("", 1, 36, RD_FACE_LITERATA, 758, 1024, &out), -1);
}

static void test_pages_save_load(void)
{
    mk_tmp();
    setenv("KINDLING_STORAGE", tmpl_dir, 1);
    rd_key_t k = {"fedcba9876543210"};
    rd_pages_t e = mkpages(36, 3), out;
    CHECK_EQ_INT(rd_pages_load(&k, RD_LAYOUT_VERSION, 36, RD_FACE_LITERATA, 758, 1024, &out), -1);
    CHECK_EQ_INT(rd_state_mkdir(), 0);
    CHECK_EQ_INT(rd_pages_save(&k, &e), 0);
    rd_pages_t e2 = mkpages(40, 2);
    CHECK_EQ_INT(rd_pages_save(&k, &e2), 0);
    CHECK_EQ_INT(rd_pages_load(&k, RD_LAYOUT_VERSION, 36, RD_FACE_LITERATA, 758, 1024, &out), 0);
    CHECK_EQ_INT(out.nchapters, 3);
    rd_pages_free(&out);
    CHECK_EQ_INT(rd_pages_load(&k, RD_LAYOUT_VERSION, 40, RD_FACE_LITERATA, 758, 1024, &out), 0);
    rd_pages_free(&out);
    unsetenv("KINDLING_STORAGE");
    rm_tmp();
}

static void test_pages_many_chapters(void)
{
    enum { N = 5000 };
    int *pg = malloc(sizeof(int) * N);
    for (int i = 0; i < N; i++)
        pg[i] = 10000 + i % 80000;
    rd_pages_t e = {RD_LAYOUT_VERSION, 36, RD_FACE_LITERATA, 758, 1024, N, pg, 0}, out;
    size_t cap = 3 * 1024 * 1024;
    char *a = malloc(cap), *b = malloc(cap);
    CHECK_EQ_INT(rd_pages_put(NULL, &e, a, cap), 0);
    CHECK_EQ_INT(rd_pages_put(a, &e, b, cap), 0); /* re-put keeps one entry */
    CHECK_EQ_INT(rd_pages_find(b, RD_LAYOUT_VERSION, 36, RD_FACE_LITERATA, 758, 1024, &out), 0);
    CHECK_EQ_INT(out.nchapters, N);
    CHECK(out.pages && out.pages[0] == 10000 && out.pages[N - 1] == 10000 + (N - 1));
    long long sum = 0;
    for (int i = 0; i < N; i++)
        sum += pg[i];
    CHECK_EQ_INT(out.total, sum);
    rd_pages_free(&out);
    /* bound enforced identically */
    e.nchapters = RD_PAGES_MAX_CHAPTERS + 1;
    int *big = malloc(sizeof(int) * (RD_PAGES_MAX_CHAPTERS + 1));
    for (int i = 0; i <= RD_PAGES_MAX_CHAPTERS; i++)
        big[i] = 1;
    e.pages = big;
    CHECK_EQ_INT(rd_pages_put(NULL, &e, a, cap), -1);
    e.nchapters = RD_PAGES_MAX_CHAPTERS;
    CHECK_EQ_INT(rd_pages_put(NULL, &e, a, cap), 0);
    CHECK_EQ_INT(rd_pages_find(a, RD_LAYOUT_VERSION, 36, RD_FACE_LITERATA, 758, 1024, &out), 0);
    rd_pages_free(&out);
    /* hand-written over-bound line is rejected by find */
    char *t = malloc(cap);
    int o = snprintf(t, cap, "kindling-reader-pages 1\nL1 36 literata 758x1024 %d",
                     RD_PAGES_MAX_CHAPTERS + 1);
    for (int i = 0; i <= RD_PAGES_MAX_CHAPTERS; i++)
        o += snprintf(t + o, cap - (size_t)o, " 1");
    t[o++] = '\n';
    t[o] = '\0';
    out.pages = (int *)&out; /* must be reset on failure */
    CHECK_EQ_INT(rd_pages_find(t, 1, 36, RD_FACE_LITERATA, 758, 1024, &out), -1);
    CHECK(out.pages == NULL);
    e.nchapters = 0;
    CHECK_EQ_INT(rd_pages_put(NULL, &e, a, cap), -1);
    free(t); free(a); free(b); free(pg); free(big);
}

static void test_pages_header_and_trailing(void)
{
    rd_pages_t out;
    const char *line = "L1 36 literata 758x1024 2 10 20\n";
    char t[256];
    snprintf(t, sizeof t, "kindling-reader-pages 2\n%s", line);
    CHECK_EQ_INT(rd_pages_find(t, 1, 36, RD_FACE_LITERATA, 758, 1024, &out), -1);
    CHECK_EQ_INT(rd_pages_find(line, 1, 36, RD_FACE_LITERATA, 758, 1024, &out), -1);
    snprintf(t, sizeof t, "kindling-reader-pages 1\n%s", line);
    CHECK_EQ_INT(rd_pages_find(t, 1, 36, RD_FACE_LITERATA, 758, 1024, &out), 0);
    rd_pages_free(&out);
    snprintf(t, sizeof t, "kindling-reader-pages 1\nL1 36 literata 758x1024 2 10 20 30\n");
    CHECK_EQ_INT(rd_pages_find(t, 1, 36, RD_FACE_LITERATA, 758, 1024, &out), -1);
    CHECK(out.pages == NULL);
    /* put over a foreign-version file starts fresh */
    char o[512];
    snprintf(t, sizeof t, "kindling-reader-pages 2\n%s", line);
    int pg[1] = {5};
    rd_pages_t e = {1, 40, RD_FACE_LITERATA, 758, 1024, 1, pg, 0};
    CHECK_EQ_INT(rd_pages_put(t, &e, o, sizeof o), 0);
    CHECK(strncmp(o, "kindling-reader-pages 1\nL1 40", 29) == 0 && strstr(o, "L1 36") == NULL);
}

static kindle_event_t tap(int x, int y)
{
    kindle_event_t e = {0};
    e.type = KINDLE_EVENT_TAP;
    e.tap.x = x;
    e.tap.y = y;
    return e;
}

static void test_tap_zones(void)
{
    kindle_event_t e;
    e = tap(100, 500); CHECK_EQ_INT(rd_page_action(&e, 758, 1024), RD_ACT_PREV);
    e = tap(251, 500); CHECK_EQ_INT(rd_page_action(&e, 758, 1024), RD_ACT_PREV);
    e = tap(252, 500); CHECK_EQ_INT(rd_page_action(&e, 758, 1024), RD_ACT_MENU);
    e = tap(379, 512); CHECK_EQ_INT(rd_page_action(&e, 758, 1024), RD_ACT_MENU);
    e = tap(504, 681); CHECK_EQ_INT(rd_page_action(&e, 758, 1024), RD_ACT_MENU);
    e = tap(505, 512); CHECK_EQ_INT(rd_page_action(&e, 758, 1024), RD_ACT_NEXT);
    e = tap(379, 100); CHECK_EQ_INT(rd_page_action(&e, 758, 1024), RD_ACT_NEXT);
    e = tap(379, 900); CHECK_EQ_INT(rd_page_action(&e, 758, 1024), RD_ACT_NEXT);
    e = tap(700, 100); CHECK_EQ_INT(rd_page_action(&e, 758, 1024), RD_ACT_NEXT);
}

static void test_swipes(void)
{
    kindle_event_t e = {0};
    e.type = KINDLE_EVENT_SWIPE;
    e.swipe.dir = KINDLE_SWIPE_LEFT;
    CHECK_EQ_INT(rd_page_action(&e, 758, 1024), RD_ACT_NEXT);
    e.swipe.dir = KINDLE_SWIPE_RIGHT;
    CHECK_EQ_INT(rd_page_action(&e, 758, 1024), RD_ACT_PREV);
    e.swipe.dir = KINDLE_SWIPE_UP;
    CHECK_EQ_INT(rd_page_action(&e, 758, 1024), RD_ACT_NONE);
    e.swipe.dir = KINDLE_SWIPE_DOWN;
    CHECK_EQ_INT(rd_page_action(&e, 758, 1024), RD_ACT_NONE);
    e.type = KINDLE_EVENT_LONG_PRESS;
    CHECK_EQ_INT(rd_page_action(&e, 758, 1024), RD_ACT_NONE);
}

static void clear_refresh_env(void)
{
    unsetenv("KINDLING_READER_FULL_EVERY");
    unsetenv("KINDLING_READER_TURN_MODE");
}

static void test_refresh_every_6(void)
{
    rd_refresh_t r;
    clear_refresh_env();
    rd_refresh_init(&r);
    for (int i = 1; i <= 12; i++)
        CHECK_EQ_INT(rd_refresh_pick(&r, RD_SHOW_TURN, 1),
                     i % 6 == 0 ? KINDLE_REFRESH_GC16 : RD_TURN_MODE_DEFAULT);
}

static void test_refresh_resets(void)
{
    rd_refresh_t r;
    clear_refresh_env();
    rd_refresh_init(&r);
    for (int i = 0; i < 3; i++)
        rd_refresh_pick(&r, RD_SHOW_TURN, 1);
    CHECK_EQ_INT(rd_refresh_pick(&r, RD_SHOW_CHAPTER_START, 1), KINDLE_REFRESH_GC16);
    for (int i = 0; i < 5; i++)
        CHECK_EQ_INT(rd_refresh_pick(&r, RD_SHOW_TURN, 1), RD_TURN_MODE_DEFAULT);
    CHECK_EQ_INT(rd_refresh_pick(&r, RD_SHOW_TURN, 1), KINDLE_REFRESH_GC16);
    rd_refresh_pick(&r, RD_SHOW_TURN, 1);
    CHECK_EQ_INT(rd_refresh_pick(&r, RD_SHOW_JUMP, 1), KINDLE_REFRESH_GC16);
    rd_refresh_pick(&r, RD_SHOW_TURN, 1);
    CHECK_EQ_INT(rd_refresh_pick(&r, RD_SHOW_REDRAW, 1), KINDLE_REFRESH_GC16);
    CHECK_EQ_INT(r.since_full, 0);
    for (int i = 0; i < 4; i++)
        CHECK_EQ_INT(rd_refresh_pick(&r, RD_SHOW_TURN, 0), KINDLE_REFRESH_GC16);
}

static void test_refresh_env(void)
{
    rd_refresh_t r;
    clear_refresh_env();
    setenv("KINDLING_READER_FULL_EVERY", "2", 1);
    rd_refresh_init(&r);
    CHECK_EQ_INT(rd_refresh_pick(&r, RD_SHOW_TURN, 1), RD_TURN_MODE_DEFAULT);
    CHECK_EQ_INT(rd_refresh_pick(&r, RD_SHOW_TURN, 1), KINDLE_REFRESH_GC16);
    clear_refresh_env();
    setenv("KINDLING_READER_TURN_MODE", "reagl", 1);
    rd_refresh_init(&r);
    CHECK_EQ_INT(r.turn_mode, KINDLE_REFRESH_REAGL);
    setenv("KINDLING_READER_TURN_MODE", "bogus", 1);
    setenv("KINDLING_READER_FULL_EVERY", "0", 1);
    rd_refresh_init(&r);
    CHECK_EQ_INT(r.turn_mode, RD_TURN_MODE_DEFAULT);
    CHECK_EQ_INT(r.full_every, RD_FULL_EVERY_DEFAULT);
    setenv("KINDLING_READER_FULL_EVERY", "101", 1);
    rd_refresh_init(&r);
    CHECK_EQ_INT(r.full_every, RD_FULL_EVERY_DEFAULT);
    clear_refresh_env();
}

static void test_progress(void)
{
    int pages[3] = {10, 20, 10};
    rd_pages_t pg = {1, 36, RD_FACE_LITERATA, 758, 1024, 3, pages, 40};
    CHECK(rd_progress_estimate(0, 10, 0, 5) == 0.0);
    CHECK(rd_progress_estimate(4, 10, 2, 4) > 0.4499 && rd_progress_estimate(4, 10, 2, 4) < 0.4501);
    CHECK(rd_progress_estimate(9, 10, 3, 5) < 1.0);
    CHECK(rd_progress_estimate(9, 10, 4, 5) == 1.0); /* the book's last page */
    CHECK(rd_progress_estimate(8, 10, 4, 5) < 0.9);  /* a chapter's last page: no */
    CHECK(rd_progress_estimate(0, 1, 2, 3) == 1.0);  /* one chapter (a PDF) */
    CHECK(rd_progress_estimate(3, 0, 1, 1) == 0.0);
    CHECK(rd_progress_estimate(1, 4, 3, 0) == 0.25);
    CHECK(rd_progress_exact(&pg, 1, 5) == 15 / 39.0);
    CHECK_EQ_INT(rd_progress_page_no(&pg, 1, 5), 16);
    /* first page 0, page N of N 1 */
    CHECK(rd_progress_exact(&pg, 0, 0) == 0.0);
    CHECK(rd_progress_exact(&pg, 2, 9) == 1.0);
    CHECK(rd_progress_exact(&pg, 2, 8) < 1.0);
    CHECK_EQ_INT(rd_progress_page_no(&pg, 2, 9), 40);
    char b[80];
    rd_progress_label(b, sizeof b, 3, rd_progress_exact(&pg, 2, 9), 40, 40);
    CHECK(strcmp(b, "Chapter 3 \xc2\xb7 100% \xc2\xb7 page 40 of 40") == 0);
    rd_progress_label(b, sizeof b, 1, rd_progress_exact(&pg, 0, 0), 1, 40);
    CHECK(strcmp(b, "Chapter 1 \xc2\xb7 0% \xc2\xb7 page 1 of 40") == 0);
    CHECK_EQ_INT(rd_progress_mark_len(rd_progress_exact(&pg, 2, 9), 758), 758);
    int one[1] = {1};
    rd_pages_t pg1 = {1, 36, RD_FACE_LITERATA, 758, 1024, 1, one, 1};
    CHECK(rd_progress_exact(&pg1, 0, 0) == 1.0);
}

static void test_progress_labels(void)
{
    char b[64];
    rd_progress_label(b, sizeof b, 1, 0.047, 0, 0);
    CHECK(strcmp(b, "Chapter 1 \xc2\xb7 4%") == 0);
    rd_progress_label(b, sizeof b, 3, 0.5, 57, 412);
    CHECK(strcmp(b, "Chapter 3 \xc2\xb7 50% \xc2\xb7 page 57 of 412") == 0);
    rd_progress_fixed_label(b, sizeof b, 12, 240);
    CHECK(strcmp(b, "Page 12 of 240") == 0);
    rd_progress_label(b, sizeof b, 2, 1.7, 0, 0);
    CHECK(strcmp(b, "Chapter 2 \xc2\xb7 100%") == 0);
    rd_progress_label(b, sizeof b, 2, -0.5, 0, 0);
    CHECK(strcmp(b, "Chapter 2 \xc2\xb7 0%") == 0);
    /* both forms share the chapter + percentage prefix */
    char a[64];
    rd_progress_label(a, sizeof a, 4, 0.123, 0, 0);
    rd_progress_label(b, sizeof b, 4, 0.123, 50, 6386);
    CHECK(strcmp(a, "Chapter 4 \xc2\xb7 12%") == 0);
    CHECK(strcmp(b, "Chapter 4 \xc2\xb7 12% \xc2\xb7 page 50 of 6386") == 0);
    CHECK(strncmp(a, b, strlen(a)) == 0);
}

static void test_link_hit(void)
{
    rd_link_t v[2] = {{.x0 = 40, .y0 = 100, .x1 = 200, .y1 = 140, .uri = (char *)"a"},
                      {.x0 = 40, .y0 = 150, .x1 = 200, .y1 = 190, .uri = (char *)"b"}};
    rd_links_t l = {v, 2};
    CHECK_EQ_INT(rd_link_hit(&l, 100, 120, RD_LINK_SLOP), 0);  /* inside */
    CHECK_EQ_INT(rd_link_hit(&l, 40, 100, RD_LINK_SLOP), 0);   /* top-left corner */
    CHECK_EQ_INT(rd_link_hit(&l, 100, 170, RD_LINK_SLOP), 1);
    CHECK_EQ_INT(rd_link_hit(&l, 206, 120, RD_LINK_SLOP), 0);  /* slop right (x1 half-open) */
    CHECK_EQ_INT(rd_link_hit(&l, 207, 120, RD_LINK_SLOP), 0);  /* 8 px past pixel 199 */
    CHECK_EQ_INT(rd_link_hit(&l, 208, 120, RD_LINK_SLOP), -1); /* 9 px out */
    CHECK_EQ_INT(rd_link_hit(&l, 32, 120, RD_LINK_SLOP), 0);
    CHECK_EQ_INT(rd_link_hit(&l, 31, 120, RD_LINK_SLOP), -1);
    CHECK_EQ_INT(rd_link_hit(&l, 100, 143, RD_LINK_SLOP), 0);  /* between: the nearer */
    CHECK_EQ_INT(rd_link_hit(&l, 100, 147, RD_LINK_SLOP), 1);
    CHECK_EQ_INT(rd_link_hit(&l, 205, 95, RD_LINK_SLOP), 0);   /* diagonal 6,5 */
    CHECK_EQ_INT(rd_link_hit(&l, 206, 94, RD_LINK_SLOP), -1);  /* diagonal 7,6 > 8 */
    CHECK_EQ_INT(rd_link_hit(&l, 600, 600, RD_LINK_SLOP), -1);
    rd_links_t none = {NULL, 0};
    CHECK_EQ_INT(rd_link_hit(&none, 100, 120, RD_LINK_SLOP), -1);
    CHECK_EQ_INT(rd_link_hit(NULL, 100, 120, RD_LINK_SLOP), -1);
}

static void test_mark_len(void)
{
    CHECK_EQ_INT(rd_progress_mark_len(0.5, 758), 379);
    CHECK_EQ_INT(rd_progress_mark_len(-1, 758), 0);
    CHECK_EQ_INT(rd_progress_mark_len(2, 758), 758);
}

/* ---- menu + contents (Task 9) ---- */

#define MW 758
#define MH 1024

static int rects_overlap(kindle_rect_t a, kindle_rect_t b)
{
    kindle_rect_t i = kindle_rect_intersect(a, b);
    return i.w > 0 && i.h > 0;
}

static void test_menu_layout_reflowable(void)
{
    rd_menu_layout_t m;
    rd_menu_layout(MW, MH, 1, 1, &m);
    CHECK_EQ_INT(m.library.h, 72);
    CHECK_EQ_INT(m.smaller.y, 824);
    CHECK_EQ_INT(m.inter.x + m.inter.w, 702);
    CHECK_EQ_INT(m.text_controls, 1);
    CHECK_EQ_INT(m.has_contents, 1);
    kindle_rect_t c[] = {m.library, m.contents, m.smaller, m.larger, m.literata, m.inter};
    int n = (int)(sizeof c / sizeof c[0]);
    for (int i = 0; i < n; i++) {
        CHECK(c[i].h >= 60);
        for (int j = i + 1; j < n; j++)
            CHECK(!rects_overlap(c[i], c[j]));
    }
    CHECK(m.position.h >= 60);
    CHECK(!rects_overlap(m.title, m.library) && !rects_overlap(m.title, m.contents));
}

static void test_menu_hit(void)
{
    rd_menu_layout_t m;
    rd_menu_layout(MW, MH, 1, 1, &m);
    CHECK_EQ_INT(rd_menu_hit(&m, 100, 36), RD_MENU_LIBRARY);
    CHECK_EQ_INT(rd_menu_hit(&m, 650, 36), RD_MENU_CONTENTS);
    CHECK_EQ_INT(rd_menu_hit(&m, 379, 36), RD_MENU_STAY);
    CHECK_EQ_INT(rd_menu_hit(&m, 130, 856), RD_MENU_SMALLER);
    CHECK_EQ_INT(rd_menu_hit(&m, 300, 856), RD_MENU_LARGER);
    CHECK_EQ_INT(rd_menu_hit(&m, 470, 856), RD_MENU_LITERATA);
    CHECK_EQ_INT(rd_menu_hit(&m, 620, 856), RD_MENU_INTER);
    CHECK_EQ_INT(rd_menu_hit(&m, 379, 950), RD_MENU_STAY);
    CHECK_EQ_INT(rd_menu_hit(&m, 379, 500), RD_MENU_CLOSE);
}

static void test_menu_layout_fixed(void)
{
    rd_menu_layout_t m;
    rd_menu_layout(MW, MH, 0, 1, &m);
    CHECK_EQ_INT(m.text_controls, 0);
    CHECK_EQ_INT(m.smaller.w, 0);
    CHECK_EQ_INT(m.inter.w, 0);
    CHECK(m.position.h >= 60);
    CHECK_EQ_INT(rd_menu_hit(&m, 130, 856), RD_MENU_CLOSE);
    CHECK_EQ_INT(rd_menu_hit(&m, 379, 980), RD_MENU_STAY);
    CHECK_EQ_INT(rd_menu_hit(&m, 650, 36), RD_MENU_CONTENTS);
}

static void test_menu_layout_no_contents(void)
{
    rd_menu_layout_t m;
    rd_menu_layout(MW, MH, 1, 0, &m);
    CHECK_EQ_INT(m.has_contents, 0);
    CHECK_EQ_INT(m.contents.w, 0);
    CHECK_EQ_INT(rd_menu_hit(&m, 650, 36), RD_MENU_STAY);
    CHECK_EQ_INT(rd_menu_hit(&m, 100, 36), RD_MENU_LIBRARY);
}

static void test_toc_paging(void)
{
    CHECK_EQ_INT(rd_toc_page_count(0), 1);
    CHECK_EQ_INT(rd_toc_page_count(10), 1);
    CHECK_EQ_INT(rd_toc_page_count(11), 2);
    CHECK_EQ_INT(rd_toc_page_count(40), 4);
}

static void test_toc_hit(void)
{
    rd_toc_hit_t r = rd_toc_hit(MW, MH, 0, 13, 100, 36);
    CHECK_EQ_INT(r.kind, RD_TOC_BACK);
    r = rd_toc_hit(MW, MH, 0, 13, 379, 72 + 5 * 80 + 40);
    CHECK_EQ_INT(r.kind, RD_TOC_ENTRY);
    CHECK_EQ_INT(r.entry, 5);
    r = rd_toc_hit(MW, MH, 1, 13, 379, 72 + 2 * 80 + 40);
    CHECK_EQ_INT(r.kind, RD_TOC_ENTRY);
    CHECK_EQ_INT(r.entry, 12);
    r = rd_toc_hit(MW, MH, 1, 13, 379, 72 + 3 * 80 + 40);
    CHECK_EQ_INT(r.kind, RD_TOC_NONE);
    r = rd_toc_hit(MW, MH, 0, 13, 100, 950);
    CHECK_EQ_INT(r.kind, RD_TOC_PREV_PAGE);
    r = rd_toc_hit(MW, MH, 0, 13, 700, 950);
    CHECK_EQ_INT(r.kind, RD_TOC_NEXT_PAGE);
}

static void test_toc_current(void)
{
    rd_toc_entry_t e[3] = {
        {.title = "a", .depth = 0, .loc = {0, 0}},
        {.title = "b", .depth = 0, .loc = {2, 0}},
        {.title = "c", .depth = 0, .loc = {5, 3}},
    };
    rd_toc_t t = {e, 3}, none = {NULL, 0};
    CHECK_EQ_INT(rd_toc_current(&t, (rd_loc_t){3, 1}), 1);
    CHECK_EQ_INT(rd_toc_current(&t, (rd_loc_t){5, 2}), 1);
    CHECK_EQ_INT(rd_toc_current(&t, (rd_loc_t){5, 3}), 2);
    CHECK_EQ_INT(rd_toc_current(&t, (rd_loc_t){0, 0}), 0);
    CHECK_EQ_INT(rd_toc_current(&none, (rd_loc_t){0, 0}), -1);
    e[1].depth = 1;
    CHECK_EQ_INT(rd_toc_chapter_no(&t, (rd_loc_t){5, 4}), 2);
    CHECK_EQ_INT(rd_toc_chapter_no(&t, (rd_loc_t){3, 0}), 1);
    CHECK_EQ_INT(rd_toc_chapter_no(&none, (rd_loc_t){4, 0}), 5);

    /* listed locs are file starts: ties go to the first entry */
    rd_toc_entry_t one[3] = {
        {.title = "a", .depth = 0, .loc = {0, 0}},
        {.title = "b", .depth = 0, .loc = {0, 0}},
        {.title = "c", .depth = 1, .loc = {0, 0}},
    };
    rd_toc_t o = {one, 3};
    CHECK_EQ_INT(rd_toc_current(&o, (rd_loc_t){0, 7}), 0);
    CHECK_EQ_INT(rd_toc_chapter_no(&o, (rd_loc_t){0, 7}), 1);
    /* resolved locs decide: b at page 3, c at page 5 */
    rd_loc_t res[3] = {{0, 0}, {0, 3}, {0, 5}};
    CHECK_EQ_INT(rd_toc_current_at(&o, res, (rd_loc_t){0, 2}), 0);
    CHECK_EQ_INT(rd_toc_current_at(&o, res, (rd_loc_t){0, 3}), 1);
    CHECK_EQ_INT(rd_toc_current_at(&o, res, (rd_loc_t){0, 9}), 2);
    CHECK_EQ_INT(rd_toc_chapter_no_at(&o, res, (rd_loc_t){0, 2}), 1);
    CHECK_EQ_INT(rd_toc_chapter_no_at(&o, res, (rd_loc_t){0, 9}), 2); /* c is depth 1 */
    res[2] = (rd_loc_t){0, 3}; /* b and c on one page: b */
    CHECK_EQ_INT(rd_toc_current_at(&o, res, (rd_loc_t){0, 4}), 1);
}

static void test_events_feed(void)
{
    rd_linebuf_t b;
    memset(&b, 0, sizeof b);
    CHECK_EQ_INT(rd_events_feed(&b, "suspend\n", 8), RD_EV_SUSPEND);
    CHECK_EQ_INT(rd_events_feed(&b, "wake\n", 5), RD_EV_WAKE);
    CHECK_EQ_INT(rd_events_feed(&b, "suspend\nwake\n", 13), RD_EV_WAKE);
    CHECK_EQ_INT(rd_events_feed(&b, "wake\nsuspend\n", 13), RD_EV_SUSPEND);
    CHECK_EQ_INT(rd_events_feed(&b, "sus", 3), RD_EV_NONE);
    CHECK_EQ_INT(rd_events_feed(&b, "pend\n", 5), RD_EV_SUSPEND);
    CHECK_EQ_INT(rd_events_feed(&b, "hello\n", 6), RD_EV_NONE);
    CHECK_EQ_INT(rd_events_feed(&b, "wake", 4), RD_EV_NONE); /* no newline yet */
    CHECK_EQ_INT(rd_events_feed(&b, "\n", 1), RD_EV_WAKE);
    CHECK_EQ_INT(rd_events_feed(&b, "", 0), RD_EV_NONE);
    char big[300];
    memset(big, 'x', sizeof big);
    CHECK_EQ_INT(rd_events_feed(&b, big, sizeof big), RD_EV_NONE);
    CHECK(b.len < sizeof b.buf);
    CHECK_EQ_INT(rd_events_feed(&b, "wake\n", 5), RD_EV_WAKE);
    /* overlong line followed by a newline and an event in the same chunk */
    char mix[320];
    memset(mix, 'y', 300);
    memcpy(mix + 300, "\nsuspend\n", 9);
    CHECK_EQ_INT(rd_events_feed(&b, mix, 309), RD_EV_SUSPEND);
    /* an embedded NUL does not make "wake\0junk" a wake line */
    CHECK_EQ_INT(rd_events_feed(&b, "wake\0junk\n", 10), RD_EV_NONE);
    CHECK_EQ_INT(b.len, 0);
}

static void test_container_opf(void)
{
    char out[128];
    const char *x =
        "<?xml version=\"1.0\"?>\n<container version=\"1.0\" xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\">\n"
        "<rootfiles><rootfile full-path=\"OEBPS/content.opf\" media-type=\"application/oebps-package+xml\"/></rootfiles></container>";
    CHECK_EQ_INT(rd_container_opf(x, out, sizeof out), 0);
    CHECK(strcmp(out, "OEBPS/content.opf") == 0);
    const char *y =
        "<container><rootfiles><rootfile media-type='x' id='a' full-path='OEBPS/content.opf'></rootfile></rootfiles></container>";
    CHECK_EQ_INT(rd_container_opf(y, out, sizeof out), 0);
    CHECK(strcmp(out, "OEBPS/content.opf") == 0);
    CHECK_EQ_INT(rd_container_opf("<container><rootfiles/></container>", out, sizeof out), -1);
    CHECK_EQ_INT(rd_container_opf(x, out, 5), -1);
}

static void test_opf_cover_epub3(void)
{
    char out[128];
    const char *o =
        "<package><manifest><item id=\"t\" href=\"t.xhtml\" media-type=\"application/xhtml+xml\"/>"
        "<item id=\"c\" href=\"images/cover.png\" media-type=\"image/png\" properties=\"cover-image\"/>"
        "</manifest></package>";
    CHECK_EQ_INT(rd_opf_cover_href(o, out, sizeof out), 0);
    CHECK(strcmp(out, "images/cover.png") == 0);
}

static void test_opf_cover_epub2(void)
{
    char out[128];
    const char *o =
        "<package><metadata><meta content=\"cimg\" name=\"cover\"/></metadata><manifest>"
        "<item href=\"cover.jpg\" id=\"cimg\" media-type=\"image/jpeg\"/></manifest></package>";
    CHECK_EQ_INT(rd_opf_cover_href(o, out, sizeof out), 0);
    CHECK(strcmp(out, "cover.jpg") == 0);
    const char *bad =
        "<package><metadata><meta name=\"cover\" content=\"cimg\"/></metadata><manifest>"
        "<item href=\"cover.xhtml\" id=\"cimg\" media-type=\"application/xhtml+xml\"/></manifest></package>";
    CHECK_EQ_INT(rd_opf_cover_href(bad, out, sizeof out), -1);
    CHECK_EQ_INT(rd_opf_cover_href("<package><manifest><item id=\"a\" href=\"a.png\" media-type=\"image/png\"/></manifest></package>",
                                   out, sizeof out), -1);
}

static void test_opf_meta(void)
{
    char t[64], a[64];
    const char *o =
        "<metadata><dc:title>Tom &amp; Jerry</dc:title>"
        "<dc:creator opf:role=\"aut\">Ann\n  Author</dc:creator></metadata>";
    CHECK_EQ_INT(rd_opf_meta(o, t, sizeof t, a, sizeof a), 0);
    CHECK(strcmp(t, "Tom & Jerry") == 0);
    CHECK(strcmp(a, "Ann Author") == 0);
    CHECK_EQ_INT(rd_opf_meta("<metadata><dc:title>X &#65;&lt;</dc:title></metadata>", t, sizeof t, a, sizeof a), 0);
    CHECK(strcmp(t, "X A<") == 0);
    CHECK(a[0] == '\0');
    CHECK_EQ_INT(rd_opf_meta("<metadata><dc:title>Long title here</dc:title></metadata>", t, 5, a, sizeof a), 0);
    CHECK(strcmp(t, "Long") == 0);
}

static void test_zip_join(void)
{
    char out[64];
    CHECK_EQ_INT(rd_zip_join("OEBPS/content.opf", "images/c%20v.png", out, sizeof out), 0);
    CHECK(strcmp(out, "OEBPS/images/c v.png") == 0);
    CHECK_EQ_INT(rd_zip_join("OEBPS/content.opf", "../cover.jpg#x", out, sizeof out), 0);
    CHECK(strcmp(out, "cover.jpg") == 0);
    CHECK_EQ_INT(rd_zip_join("content.opf", "../../x", out, sizeof out), -1);
    CHECK_EQ_INT(rd_zip_join("content.opf", "a/./b.png", out, sizeof out), 0);
    CHECK(strcmp(out, "a/b.png") == 0);
    CHECK_EQ_INT(rd_zip_join("OEBPS/content.opf", "images/cover.png", out, 8), -1);
}

static void test_gray_fit(void)
{
    static uint8_t src[300 * 300], dst[150 * 200];
    memset(src, 0, sizeof src);
    rd_gray_fit(src, 300, 300, dst, 150, 200);
    CHECK_EQ_INT(dst[0], 255);
    CHECK_EQ_INT(dst[24 * 150 + 75], 255);
    CHECK_EQ_INT(dst[175 * 150 + 75], 255);
    CHECK_EQ_INT(dst[199 * 150 + 149], 255);
    CHECK_EQ_INT(dst[100 * 150 + 75], 0);
    CHECK_EQ_INT(dst[100 * 150 + 0], 0);
    static uint8_t big[600 * 800];
    for (int y = 0; y < 800; y++)
        for (int x = 0; x < 600; x++)
            big[y * 600 + x] = (x & 1) ? 200 : 100;
    rd_gray_fit(big, 600, 800, dst, 150, 200);
    CHECK_EQ_INT(dst[0], 150);
    CHECK_EQ_INT(dst[100 * 150 + 70], 150);
    CHECK_EQ_INT(dst[199 * 150 + 149], 150);
}

static void test_gray_blank_and_pgm(void)
{
    static uint8_t px[150 * 200];
    memset(px, 0xF8, sizeof px);
    CHECK_EQ_INT(rd_gray_blank(px, sizeof px), 1);
    px[777] = 0x10;
    CHECK_EQ_INT(rd_gray_blank(px, sizeof px), 0);
    char path[] = "/tmp/rd-pgm-XXXXXX";
    int fd = mkstemp(path);
    CHECK(fd >= 0);
    close(fd);
    CHECK_EQ_INT(rd_pgm_save(path, px, 150, 200), 0);
    FILE *f = fopen(path, "rb");
    CHECK(f != NULL);
    static char buf[15 + 30000 + 8];
    size_t n = f ? fread(buf, 1, sizeof buf, f) : 0;
    if (f)
        fclose(f);
    CHECK_EQ_INT((int)n, 15 + 30000);
    CHECK(memcmp(buf, "P5\n150 200\n255\n", 15) == 0);
    CHECK_EQ_INT((uint8_t)buf[15 + 777], 0x10);
    unlink(path);
    CHECK_EQ_INT(rd_pgm_save("/nonexistent-dir/x.pgm", px, 150, 200), -1);
}

int main(void)
{
    RUN(test_size_ladder);
    RUN(test_faces);
    RUN(test_user_css);
    RUN(test_font_dir);
    RUN(test_fnv1a64);
    RUN(test_book_key);
    RUN(test_pos_roundtrip);
    RUN(test_pos_parse_garbage);
    RUN(test_pos_save_load);
    RUN(test_pos_save_unwritable_dir);
    RUN(test_pos_resolve);
    RUN(test_chfrac);
    RUN(test_settings_defaults);
    RUN(test_settings_garbage_defaults);
    RUN(test_pages_put_find);
    RUN(test_pages_other_layout_ignored);
    RUN(test_pages_save_load);
    RUN(test_pages_many_chapters);
    RUN(test_pages_header_and_trailing);
    RUN(test_tap_zones);
    RUN(test_swipes);
    RUN(test_refresh_every_6);
    RUN(test_refresh_resets);
    RUN(test_refresh_env);
    RUN(test_progress);
    RUN(test_progress_labels);
    RUN(test_mark_len);
    RUN(test_link_hit);
    RUN(test_menu_layout_reflowable);
    RUN(test_menu_hit);
    RUN(test_menu_layout_fixed);
    RUN(test_menu_layout_no_contents);
    RUN(test_toc_paging);
    RUN(test_toc_hit);
    RUN(test_toc_current);
    RUN(test_events_feed);
    RUN(test_container_opf);
    RUN(test_opf_cover_epub3);
    RUN(test_opf_cover_epub2);
    RUN(test_opf_meta);
    RUN(test_zip_join);
    RUN(test_gray_fit);
    RUN(test_gray_blank_and_pgm);
    if (TEST_SUMMARY("test_reader"))
        return 1;
    puts("ALL READER TESTS PASSED");
    return 0;
}
