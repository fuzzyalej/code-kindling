/* Host tests: kindling-fetch's core (stream C): the HTTP file backend
 * (net_file.c), the libcurl error map (when the curl headers are there), the
 * file type check, book names, search/browse through fixture adapters. Never touches the network. Test books are
 * made at run time by fixtures/books/mkbooks.py (python3). */
#define _GNU_SOURCE
#include "fetch.h"
#include "name.h"
#include "net.h"
#include "search.h"
#include "sniff.h"
#include "srctab.h"
#include "url.h"
#include "test-harness.h"

#include <errno.h>
#include <libgen.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef FK_TEST_CURL
#include <curl/curl.h>
#endif

static char tmpd[] = "/tmp/fk-test-get-XXXXXX";

static void write_file(const char *path, const void *data, size_t len)
{
    FILE *f = fopen(path, "wb");
    if (!f) {
        perror(path);
        exit(1);
    }
    if (len)
        fwrite(data, 1, len, f);
    fclose(f);
}

static char *tpath(const char *name)
{
    static char buf[8][512];
    static int i;
    char *p = buf[i++ % 8];
    snprintf(p, 512, "%s/%s", tmpd, name);
    return p;
}

/* Writes the urlmap file and points $KINDLING_FETCH_URLMAP at it. */
static void urlmap(const char *text)
{
    write_file(tpath("urlmap.txt"), text, strlen(text));
    setenv("KINDLING_FETCH_URLMAP", tpath("urlmap.txt"), 1);
}

static void test_urlmap_many(void)
{
    char map[1024];
    write_file(tpath("a.txt"), "hello body", 10);
    snprintf(map, sizeof map,
             "https://a.example/one\t%s\t\t\n"
             "https://a.example/two\t%s\t404\t\n"
             "https://a.example/three\t%s\ttls\n"
             "https://a.example/four\t%s\tcert\n",
             tpath("a.txt"), tpath("a.txt"), tpath("a.txt"), tpath("a.txt"));
    urlmap(map);
    fk_req_t r[5] = {{.url = "https://a.example/one", .max = 100},
                     {.url = "https://a.example/two", .max = 100},
                     {.url = "https://a.example/three", .max = 100},
                     {.url = "https://a.example/unknown", .max = 100},
                     {.url = "https://a.example/four", .max = 100}};
    fk_http_many(r, 5, 1000);
    CHECK_EQ_INT(r[0].err, FK_OK);
    CHECK(r[0].body && r[0].len == 10 && !strcmp(r[0].body, "hello body"));
    CHECK_EQ_INT(r[0].http, 200);
    CHECK_EQ_INT(r[1].err, FK_E_SERVER);
    CHECK_EQ_INT(r[1].http, 404);
    CHECK(r[1].body == NULL);
    CHECK_EQ_INT(r[2].err, FK_E_TLS);
    CHECK_EQ_INT(r[3].err, FK_E_NET);
    CHECK_EQ_INT(r[4].err, FK_E_CERT);
    fk_req_free(r, 5);
    CHECK(r[0].body == NULL);
}

static void test_urlmap_delay_total(void)
{
    char map[512];
    snprintf(map, sizeof map, "https://slow.example/x\t%s\t200\t3000\n"
                              "https://fast.example/x\t%s\t200\t500\n",
             tpath("a.txt"), tpath("a.txt"));
    urlmap(map);
    fk_req_t r[2] = {{.url = "https://slow.example/x", .max = 100},
                     {.url = "https://fast.example/x", .max = 100}};
    fk_http_many(r, 2, 1000);
    CHECK_EQ_INT(r[0].err, FK_E_TIMEOUT);
    CHECK(r[0].body == NULL);
    CHECK_EQ_INT(r[1].err, FK_OK); /* in parallel: the slow one doesn't eat its time */
    fk_req_free(r, 2);
}

static void test_urlmap_toobig(void)
{
    char map[512];
    snprintf(map, sizeof map, "https://big.example/x\t%s\n", tpath("a.txt"));
    urlmap(map);
    fk_req_t r = {.url = "https://big.example/x", .max = 9};
    fk_http_many(&r, 1, 1000);
    CHECK_EQ_INT(r.err, FK_E_TOOBIG);
    CHECK(r.body == NULL);
    fk_req_free(&r, 1);
    r = (fk_req_t){.url = "https://big.example/x", .max = 10};
    fk_http_many(&r, 1, 1000);
    CHECK_EQ_INT(r.err, FK_OK);
    fk_req_free(&r, 1);
}

static void test_urlmap_log(void)
{
    char map[512];
    snprintf(map, sizeof map, "# comment\n\nhttps://a.example/one\t%s\n", tpath("a.txt"));
    urlmap(map);
    unlink(tpath("log"));
    setenv("KINDLING_FETCH_LOG", tpath("log"), 1);
    fk_req_t r[2] = {{.url = "https://a.example/one", .max = 100},
                     {.url = "https://b.example/?q=x", .max = 100}};
    fk_http_many(r, 2, 1000);
    fk_req_free(r, 2);
    unsetenv("KINDLING_FETCH_LOG");
    char want[512], got[512] = "";
    snprintf(want, sizeof want, "https://a.example/one\t%s\nhttps://b.example/?q=x\t%s\n",
             fk_user_agent(), fk_user_agent());
    FILE *f = fopen(tpath("log"), "r");
    CHECK(f != NULL);
    if (f) {
        size_t n = fread(got, 1, sizeof got - 1, f);
        got[n] = 0;
        fclose(f);
    }
    CHECK(!strcmp(got, want));
}

static void test_download_ok(void)
{
    char map[512];
    snprintf(map, sizeof map, "https://d.example/book\t%s\n", tpath("a.txt"));
    urlmap(map);
    int fd = open(tpath("dl"), O_RDWR | O_CREAT | O_TRUNC, 0600);
    CHECK_EQ_INT(fk_http_download("https://d.example/book", fd), FK_OK);
    struct stat st;
    CHECK(fstat(fd, &st) == 0 && st.st_size == 10);
    close(fd);
}

static void test_download_drop(void)
{
    char map[512], big[1000];
    memset(big, 'x', sizeof big);
    write_file(tpath("big.bin"), big, sizeof big);
    snprintf(map, sizeof map, "https://d.example/book\t%s\tdrop\n"
                              "https://d.example/gone\t%s\t503\n",
             tpath("big.bin"), tpath("big.bin"));
    urlmap(map);
    int fd = open(tpath("dl"), O_RDWR | O_CREAT | O_TRUNC, 0600);
    CHECK_EQ_INT(fk_http_download("https://d.example/book", fd), FK_E_NET);
    struct stat st;
    CHECK(fstat(fd, &st) == 0 && st.st_size == 500);
    close(fd);
    fd = open(tpath("dl"), O_RDWR | O_CREAT | O_TRUNC, 0600);
    CHECK_EQ_INT(fk_http_download("https://d.example/gone", fd), FK_E_SERVER);
    CHECK(fstat(fd, &st) == 0 && st.st_size == 0); /* an error page is never written */
    CHECK_EQ_INT(fk_http_download("https://d.example/unknown", fd), FK_E_NET);
    close(fd);
    /* a write failure is a disk error */
    fd = open(tpath("dl"), O_RDONLY);
    CHECK_EQ_INT(fk_http_download("https://d.example/book", fd), FK_E_DISK);
    close(fd);
}

/* ---- file type check ---- */

static fk_type_t sniff_path(const char *path)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        perror(path);
        return (fk_type_t)-1;
    }
    fk_type_t t = fk_sniff_fd(fd);
    close(fd);
    return t;
}

static char *book(const char *name)
{
    static char buf[4][512];
    static int i;
    char *p = buf[i++ % 4];
    snprintf(p, 512, "%s/books/%s", tmpd, name);
    return p;
}

static void test_sniff_types(void)
{
    CHECK_EQ_INT(sniff_path(book("epub.epub")), FK_T_EPUB);
    CHECK_EQ_INT(sniff_path(book("epub-late.epub")), FK_T_EPUB);
    CHECK_EQ_INT(sniff_path(book("book.pdf")), FK_T_PDF);
    CHECK_EQ_INT(sniff_path(book("book.fb2")), FK_T_FB2);
    CHECK_EQ_INT(sniff_path(book("comic.cbz")), FK_T_CBZ);
    CHECK_EQ_INT(sniff_path(book("doc.xps")), FK_T_XPS);
    CHECK(!strcmp(fk_type_ext(FK_T_EPUB), "epub") && !strcmp(fk_type_ext(FK_T_PDF), "pdf") &&
          !strcmp(fk_type_ext(FK_T_CBZ), "cbz") && !strcmp(fk_type_ext(FK_T_FB2), "fb2") &&
          !strcmp(fk_type_ext(FK_T_XPS), "xps") && fk_type_ext(FK_T_NONE) == NULL);
    /* pread only: the offset is left alone */
    int fd = open(book("epub.epub"), O_RDONLY);
    CHECK(lseek(fd, 7, SEEK_SET) == 7);
    CHECK_EQ_INT(fk_sniff_fd(fd), FK_T_EPUB);
    CHECK(lseek(fd, 0, SEEK_CUR) == 7);
    close(fd);
}

static void test_sniff_html_is_not_book(void)
{
    CHECK_EQ_INT(sniff_path(book("html.epub")), FK_T_NONE);
    CHECK_EQ_INT(sniff_path(book("index.zip")), FK_T_NONE);
    CHECK_EQ_INT(sniff_path(book("html.pdf")), FK_T_NONE);
    CHECK_EQ_INT(sniff_path(book("epub-deflated.epub")), FK_T_NONE);
    CHECK_EQ_INT(sniff_path(book("zipdir.cbz")), FK_T_NONE);
    CHECK_EQ_INT(sniff_path(book("empty.bin")), FK_T_NONE);
    CHECK_EQ_INT(fk_sniff_fd(-1), FK_T_NONE);
}

static size_t read_all(const char *path, unsigned char *buf, size_t cap)
{
    FILE *f = fopen(path, "rb");
    size_t n = f ? fread(buf, 1, cap, f) : 0;
    if (f)
        fclose(f);
    return n;
}

static void put16(unsigned char *p, unsigned v) { p[0] = v & 255; p[1] = (v >> 8) & 255; }
static void put32(unsigned char *p, unsigned long v)
{
    put16(p, v & 0xffff);
    put16(p + 2, (v >> 16) & 0xffff);
}
static unsigned long get32(const unsigned char *p)
{
    return p[0] | p[1] << 8 | (unsigned long)p[2] << 16 | (unsigned long)p[3] << 24;
}

/* A copy of epub.epub with patch() applied to the bytes, sniffed. */
static fk_type_t sniff_patched(void (*patch)(unsigned char *b, size_t *n))
{
    unsigned char b[8192];
    size_t n = read_all(book("epub.epub"), b, sizeof b);
    patch(b, &n);
    write_file(tpath("patched.epub"), b, n);
    return sniff_path(tpath("patched.epub"));
}

static void p_cut60(unsigned char *b, size_t *n) { (void)b; *n = *n * 60 / 100; }
static void p_entries_ffff(unsigned char *b, size_t *n) { put16(b + *n - 22 + 8, 0xffff); put16(b + *n - 22 + 10, 0xffff); }
static void p_entries_more(unsigned char *b, size_t *n) { put16(b + *n - 22 + 8, 9); put16(b + *n - 22 + 10, 9); }
static void p_cdoff_past(unsigned char *b, size_t *n) { put32(b + *n - 22 + 16, 70000); }
static void p_cdsize_past(unsigned char *b, size_t *n) { put32(b + *n - 22 + 12, 0xfffffff0ul); }
static void p_local_past(unsigned char *b, size_t *n)
{
    unsigned long cd = get32(b + *n - 22 + 16);
    put32(b + cd + 42, 0x7ffffff0ul); /* first entry (mimetype): local header offset */
}
static void p_name_long(unsigned char *b, size_t *n)
{
    unsigned long cd = get32(b + *n - 22 + 16);
    put16(b + cd + 28, 60000); /* first entry: name length */
}
static void p_none(unsigned char *b, size_t *n) { (void)b; (void)n; }

static void test_sniff_truncated_zip(void)
{
    CHECK_EQ_INT(sniff_patched(p_none), FK_T_EPUB);
    CHECK_EQ_INT(sniff_patched(p_cut60), FK_T_NONE);
    CHECK_EQ_INT(sniff_patched(p_entries_ffff), FK_T_NONE); /* ZIP64 / 65535+ entries */
    CHECK_EQ_INT(sniff_patched(p_entries_more), FK_T_NONE);
    CHECK_EQ_INT(sniff_patched(p_cdoff_past), FK_T_NONE);
    CHECK_EQ_INT(sniff_patched(p_cdsize_past), FK_T_NONE);
    CHECK_EQ_INT(sniff_patched(p_local_past), FK_T_NONE);
    CHECK_EQ_INT(sniff_patched(p_name_long), FK_T_NONE);
    /* every length from 0 to the whole file: never a crash, only the whole one passes */
    unsigned char b[8192];
    size_t n = read_all(book("epub.epub"), b, sizeof b);
    int wrong = 0;
    for (size_t k = 0; k < n; k++) {
        write_file(tpath("cut.epub"), b, k);
        if (sniff_path(tpath("cut.epub")) != FK_T_NONE)
            wrong++;
    }
    CHECK_EQ_INT(wrong, 0);
}

/* ---- book names ---- */

static int valid_utf8(const char *s)
{
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        int k = *p < 0x80 ? 0 : (*p & 0xe0) == 0xc0 ? 1 : (*p & 0xf0) == 0xe0 ? 2 : (*p & 0xf8) == 0xf0 ? 3 : -1;
        if (k < 0)
            return 0;
        p++;
        for (int i = 0; i < k; i++, p++)
            if ((*p & 0xc0) != 0x80)
                return 0;
    }
    return 1;
}

static void test_name_basic(void)
{
    char o[256];
    fk_book_filename("Jane Austen", "Pride and Prejudice", "epub", o, sizeof o);
    CHECK(!strcmp(o, "Jane Austen - Pride and Prejudice.epub"));
    fk_book_filename("", "Pride and Prejudice", "epub", o, sizeof o);
    CHECK(!strcmp(o, "Pride and Prejudice.epub"));
    fk_book_filename("", "", "epub", o, sizeof o);
    CHECK(!strcmp(o, "Book.epub"));
    fk_book_filename("Jane Austen", "", "pdf", o, sizeof o);
    CHECK(!strcmp(o, "Jane Austen - Book.pdf"));
    fk_book_filename("  Jane   Austen ", " Emma  ", "fb2", o, sizeof o);
    CHECK(!strcmp(o, "Jane Austen - Emma.fb2"));
    fk_book_filename("A", "B", "epub", o, 4); /* tiny buffer: cut, terminated */
    CHECK(strlen(o) == 3);
}

static void test_name_hostile(void)
{
    char o[256];
    fk_book_filename("a/b:c*d?\"e<f>g|h\tI\n", "../../etc/passwd", "epub", o, sizeof o);
    CHECK(strchr(o, '/') == NULL && strncmp(o, "..", 2) != 0 && o[0] != '.' && o[0] != ' ');
    for (const char *p = o; *p; p++)
        CHECK((unsigned char)*p >= 0x20 && !strchr("\\/:*?\"<>|", *p));
    CHECK(!strcmp(o, "a b c d e f g h I - etc passwd.epub"));
    fk_book_filename("", "..", "epub", o, sizeof o);
    CHECK(!strcmp(o, "Book.epub"));
    fk_book_filename("bad \xff byte", "x", "epub", o, sizeof o);
    CHECK(valid_utf8(o) && !strcmp(o, "bad _ byte - x.epub"));

    char dir[600], tmp[600], out[1024];
    snprintf(dir, sizeof dir, "%s/hostile", tmpd);
    mkdir(dir, 0700);
    snprintf(tmp, sizeof tmp, "%s/.part-1-abc", dir);
    write_file(tmp, "x", 1);
    CHECK(fk_place(tmp, dir, "a/b", "../../etc/passwd", "epub", out, sizeof out) == 0);
    char copy[1024];
    snprintf(copy, sizeof copy, "%s", out);
    CHECK(!strcmp(dirname(copy), dir));
    CHECK(access(out, F_OK) == 0 && access(tmp, F_OK) != 0);
}

static void test_name_clash_case(void)
{
    char dir[600], tmp[600], out[1024], want[1024], orig[700];
    snprintf(dir, sizeof dir, "%s/clash", tmpd);
    mkdir(dir, 0700);
    snprintf(orig, sizeof orig, "%s/jane austen - emma.epub", dir);
    write_file(orig, "original", 8);
    snprintf(tmp, sizeof tmp, "%s/.part-1-x", dir);
    write_file(tmp, "new one", 7);
    CHECK(fk_place(tmp, dir, "Jane Austen", "Emma", "epub", out, sizeof out) == 0);
    snprintf(want, sizeof want, "%s/Jane Austen - Emma (2).epub", dir);
    CHECK(!strcmp(out, want));
    write_file(tmp, "third", 5);
    CHECK(fk_place(tmp, dir, "Jane Austen", "Emma", "epub", out, sizeof out) == 0);
    snprintf(want, sizeof want, "%s/Jane Austen - Emma (3).epub", dir);
    CHECK(!strcmp(out, want));
    unsigned char b[64];
    size_t n = read_all(orig, b, sizeof b);
    CHECK(n == 8 && !memcmp(b, "original", 8));
    /* missing dir or tmp: -1, nothing made */
    CHECK(fk_place(tmp, "/nonexistent-fk-dir", "a", "b", "epub", out, sizeof out) == -1);
    CHECK(fk_place(tpath("no-such-part"), dir, "a", "b", "epub", out, sizeof out) == -1);
}

static void test_name_utf8_cut(void)
{
    char t[301], o[256];
    for (int i = 0; i < 150; i++)
        memcpy(t + 2 * i, "\xc3\xb1", 2);
    t[300] = 0;
    fk_book_filename("", t, "epub", o, sizeof o);
    size_t L = strlen(o);
    CHECK(L <= FK_NAME_STEM_MAX + 5 && L > 100 && valid_utf8(o) && !strcmp(o + L - 5, ".epub"));
    /* a 3-byte character straddling the cut */
    char u[400];
    u[0] = 'a';
    for (int i = 0; i < 130; i++)
        memcpy(u + 1 + 3 * i, "\xe2\x82\xac", 3);
    u[391] = 0;
    fk_book_filename("", u, "pdf", o, sizeof o);
    L = strlen(o);
    CHECK(L <= FK_NAME_STEM_MAX + 4 && valid_utf8(o) && !strcmp(o + L - 4, ".pdf"));
    fk_book_filename(" . ", ". . ...  ..", "epub", o, sizeof o);
    CHECK(!strcmp(o, "Book.epub"));
    /* cut leaves a trailing space: dropped */
    char w[200];
    memset(w, 'x', sizeof w);
    w[FK_NAME_STEM_MAX - 1] = ' ';
    w[sizeof w - 1] = 0;
    fk_book_filename("", w, "epub", o, sizeof o);
    CHECK(strlen(o) == FK_NAME_STEM_MAX - 1 + 5 && o[FK_NAME_STEM_MAX - 2] == 'x');
}

/* ---- search and browse, through fixture adapters ----
 * One adapter for every id: search asks https://<id>.test/s?q=<query>,
 * browse https://<id>.test/list/<list>/<page>. Its parse emits 2 rows per
 * answer; -1 on a body starting GARBAGE; 30 rows on MANY; on LANGS one row
 * in German and one of unknown language. */

static int t_search_urls(const char *id, const char *query, char (*urls)[FK_URL_MAX], int max)
{
    char q[256];
    if (max < 1 || fk_url_encode(query, q, sizeof q) < 0)
        return 0;
    snprintf(urls[0], FK_URL_MAX, "https://%s.test/s?q=%s", id, q);
    return 1;
}

#define T_ADAPTER(name)                                                                       \
    static int t_su_##name(const char *query, const fk_langs_t *l, char (*urls)[FK_URL_MAX], \
                           int max)                                                           \
    {                                                                                         \
        (void)l;                                                                              \
        return t_search_urls(#name, query, urls, max);                                        \
    }                                                                                         \
    static int t_bu_##name(const char *list, int page, const fk_langs_t *l,                   \
                           char (*urls)[FK_URL_MAX], int max)                                 \
    {                                                                                         \
        (void)l;                                                                              \
        if (max < 1)                                                                          \
            return 0;                                                                         \
        snprintf(urls[0], FK_URL_MAX, "https://%s.test/list/%s/%d", #name, list, page);      \
        return 1;                                                                             \
    }

static int t_parse(const char *url, const char *body, size_t len, const fk_langs_t *l,
                   fk_emit_fn emit, void *ctx)
{
    (void)l;
    char id[16] = "";
    sscanf(url, "https://%15[a-z].test", id);
    if (len >= 7 && !strncmp(body, "GARBAGE", 7))
        return -1;
    int many = len >= 4 && !strncmp(body, "MANY", 4);
    int langs = len >= 5 && !strncmp(body, "LANGS", 5);
    int n = many ? 30 : 2, sent = 0;
    for (int i = 0; i < n; i++) {
        fk_result_t r;
        memset(&r, 0, sizeof r);
        char t[64], u[128], k[16];
        snprintf(t, sizeof t, "%s book %d", id, i + 1);
        snprintf(u, sizeof u, "https://files.test/%s/%d.epub", id, i + 1);
        snprintf(k, sizeof k, "%d", i + 1);
        fk_field_set(r.source, sizeof r.source, id, strlen(id));
        fk_field_set(r.title, sizeof r.title, t, strlen(t));
        fk_field_set(r.author, sizeof r.author, "Test Author", 11);
        fk_field_set(r.lang, sizeof r.lang, langs && i == 0 ? "de" : langs ? "" : "en", langs ? 2 * (i == 0) : 2);
        fk_field_set(r.format, sizeof r.format, "epub", 4);
        fk_field_set(r.url, sizeof r.url, u, strlen(u));
        fk_field_set(r.id, sizeof r.id, k, strlen(k));
        sent++;
        if (emit(ctx, &r) < 0)
            break;
    }
    return sent;
}

T_ADAPTER(gutenberg)
T_ADAPTER(wikisource)
T_ADAPTER(elejandria)
T_ADAPTER(wikipedia)
T_ADAPTER(archive)
T_ADAPTER(arxiv)
T_ADAPTER(standardebooks)
T_ADAPTER(unglueit)

#define T_AD(name) {.id = #name, .search_urls = t_su_##name, .browse_urls = t_bu_##name, .parse = t_parse}
static const fk_adapter_t t_ads[] = {T_AD(gutenberg), T_AD(wikisource), T_AD(elejandria), T_AD(wikipedia),
                                     T_AD(archive), T_AD(arxiv), T_AD(standardebooks), T_AD(unglueit)};

static const fk_adapter_t *t_find(const char *id)
{
    for (size_t i = 0; i < sizeof t_ads / sizeof t_ads[0]; i++)
        if (!strcmp(t_ads[i].id, id))
            return &t_ads[i];
    return NULL;
}

static const char t_codes[2][3] = {"en", "es"};

static fk_run_cfg_t t_cfg(const char *sources_text)
{
    fk_run_cfg_t c = {.codes = t_codes, .ncodes = 2};
    unlink(tpath("sources.txt"));
    if (sources_text)
        write_file(tpath("sources.txt"), sources_text, strlen(sources_text));
    fk_sources_load(tpath("sources.txt"), c.on);
    return c;
}

/* Runs fk_search or fk_browse into a string (static buffer); *rc gets the exit code. */
static char *t_run(const fk_run_cfg_t *c, const char *query, const char *src, const char *list, int *rc)
{
    static char *buf;
    size_t len;
    free(buf);
    buf = NULL;
    FILE *f = open_memstream(&buf, &len);
    *rc = src ? fk_browse(c, src, list, 1, f) : fk_search(c, query, f);
    fclose(f);
    return buf;
}

/* Answers per id ("" = not in the map): the urlmap for query q. */
static void t_map(const char *const ids[], const char *const bodies[], const char *const status[], int n)
{
    char map[4096] = "";
    for (int i = 0; i < n; i++) {
        char bf[64], line[512];
        snprintf(bf, sizeof bf, "body-%s.txt", ids[i]);
        write_file(tpath(bf), bodies[i], strlen(bodies[i]));
        snprintf(line, sizeof line, "https://%s.test/s?q=austen\t%s\t%s\n", ids[i], tpath(bf),
                 status ? status[i] : "");
        strcat(map, line);
        snprintf(line, sizeof line, "https://%s.test/list/%s/1\t%s\t%s\n", ids[i],
                 !strcmp(ids[i], "gutenberg") ? "popular" : !strcmp(ids[i], "unglueit") ? "free" : "new",
                 tpath(bf), status ? status[i] : "");
        strcat(map, line);
    }
    urlmap(map);
}

static int count_lines(const char *s, const char *prefix)
{
    int n = 0;
    for (const char *p = s; p && *p;) {
        if (!strncmp(p, prefix, strlen(prefix)))
            n++;
        p = strchr(p, '\n');
        if (p)
            p++;
    }
    return n;
}

static void test_search_merge_order(void)
{
    fk_test_adapters = t_find;
    static const char *const ids[] = {"archive", "gutenberg"};
    static const char *const bodies[] = {"ok", "ok"};
    t_map(ids, bodies, NULL, 2);
    fk_run_cfg_t c = t_cfg(NULL);
    int rc;
    char *o = t_run(&c, "austen", NULL, NULL, &rc);
    CHECK_EQ_INT(rc, 0);
    const char *want =
        "gutenberg\tgutenberg book 1\tTest Author\ten\tepub\thttps://files.test/gutenberg/1.epub\t\t1\n"
        "gutenberg\tgutenberg book 2\tTest Author\ten\tepub\thttps://files.test/gutenberg/2.epub\t\t2\n"
        "archive\tarchive book 1\tTest Author\ten\tepub\thttps://files.test/archive/1.epub\t\t1\n"
        "archive\tarchive book 2\tTest Author\ten\tepub\thttps://files.test/archive/2.epub\t\t2\n"
        "#done\tgutenberg\t2\n"
        "#fail\twikisource\t10\n"
        "#fail\telejandria\t10\n"
        "#fail\twikipedia\t10\n"
        "#done\tarchive\t2\n";
    CHECK(o && !strcmp(o, want));
    if (o && strcmp(o, want))
        fprintf(stderr, "got:\n%s", o);
    fk_test_adapters = NULL;
}

static void test_search_one_source_garbage(void)
{
    fk_test_adapters = t_find;
    static const char *const ids[] = {"gutenberg", "wikisource", "elejandria", "wikipedia", "archive"};
    static const char *const bodies[] = {"GARBAGE{{{", "ok", "MANY", "LANGS", "ok"};
    t_map(ids, bodies, NULL, 5);
    fk_run_cfg_t c = t_cfg(NULL);
    int rc;
    char *o = t_run(&c, "austen", NULL, NULL, &rc);
    CHECK_EQ_INT(rc, 0);
    CHECK(o && strstr(o, "#fail\tgutenberg\t16\n") && !strstr(o, "gutenberg book"));
    CHECK(o && strstr(o, "#done\twikisource\t2\n") && strstr(o, "#done\tarchive\t2\n"));
    CHECK(o && strstr(o, "#done\telejandria\t20\n"));   /* at most 20 per source */
    CHECK_EQ_INT(count_lines(o, "elejandria\t"), 20);
    CHECK(o && strstr(o, "#done\twikipedia\t1\n"));     /* German dropped, unknown kept */
    CHECK_EQ_INT(count_lines(o, "wikipedia\t"), 1);
    fk_test_adapters = NULL;
}

static void test_search_all_tls(void)
{
    fk_test_adapters = t_find;
    static const char *const ids[] = {"gutenberg", "wikisource", "elejandria", "wikipedia", "archive"};
    static const char *const bodies[] = {"ok", "ok", "ok", "ok", "ok"};
    static const char *const tls[] = {"tls", "tls", "tls", "tls", "tls"};
    static const char *const net[] = {"net", "net", "net", "net", "net"};
    static const char *const mixed[] = {"404", "net", "net", "net", "net"};
    static const char *const onetls[] = {"404", "tls", "net", "timeout", "net"};
    static const char *const cert[] = {"cert", "cert", "net", "net", "net"};
    static const char *const certtls[] = {"cert", "tls", "net", "cert", "net"};
    fk_run_cfg_t c = t_cfg(NULL);
    int rc;
    t_map(ids, bodies, tls, 5);
    char *o = t_run(&c, "austen", NULL, NULL, &rc);
    CHECK_EQ_INT(rc, FK_E_TLS);
    CHECK_EQ_INT(count_lines(o, "#fail\t"), 5);
    t_map(ids, bodies, net, 5);
    t_run(&c, "austen", NULL, NULL, &rc);
    CHECK_EQ_INT(rc, FK_E_NET);
    t_map(ids, bodies, mixed, 5);
    o = t_run(&c, "austen", NULL, NULL, &rc);
    CHECK_EQ_INT(rc, FK_E_SERVER);
    CHECK(o && strstr(o, "#fail\tgutenberg\t12\n"));
    t_map(ids, bodies, onetls, 5);
    t_run(&c, "austen", NULL, NULL, &rc);
    CHECK_EQ_INT(rc, FK_E_TLS);
    /* an untrusted certificate: 18; the clock (11) wins over it */
    t_map(ids, bodies, cert, 5);
    o = t_run(&c, "austen", NULL, NULL, &rc);
    CHECK_EQ_INT(rc, FK_E_CERT);
    CHECK(o && strstr(o, "#fail\tgutenberg\t18\n"));
    t_map(ids, bodies, certtls, 5);
    t_run(&c, "austen", NULL, NULL, &rc);
    CHECK_EQ_INT(rc, FK_E_TLS);
    /* every source off: nothing asked, nothing printed, 0 */
    c = t_cfg("gutenberg off\nwikisource off\nelejandria off\nwikipedia off\narchive off\n");
    o = t_run(&c, "austen", NULL, NULL, &rc);
    CHECK_EQ_INT(rc, 0);
    CHECK(o && !*o);
    fk_test_adapters = NULL;
}

static char *read_text(const char *path)
{
    static char buf[16384];
    size_t n = read_all(path, (unsigned char *)buf, sizeof buf - 1);
    buf[n] = 0;
    return buf;
}

static void test_search_disabled_sources(void)
{
    fk_test_adapters = t_find;
    static const char *const ids[] = {"gutenberg"};
    static const char *const bodies[] = {"ok"};
    t_map(ids, bodies, NULL, 1);
    fk_run_cfg_t c = t_cfg("elejandria off\nstandardebooks on\nunglueit on\n");
    unlink(tpath("log"));
    setenv("KINDLING_FETCH_LOG", tpath("log"), 1);
    int rc;
    char *o = t_run(&c, "austen", NULL, NULL, &rc);
    unsetenv("KINDLING_FETCH_LOG");
    CHECK_EQ_INT(rc, 0);
    char *log = read_text(tpath("log"));
    CHECK(strstr(log, "https://gutenberg.test/s?q=austen\t") != NULL);
    CHECK(strstr(log, "https://wikisource.test/") && strstr(log, "https://archive.test/"));
    CHECK(!strstr(log, "elejandria.test") && !strstr(log, "standardebooks.test") &&
          !strstr(log, "unglueit.test") && !strstr(log, "arxiv.test")); /* arxiv off by default */
    CHECK(o && !strstr(o, "elejandria") && !strstr(o, "standardebooks"));
    fk_test_adapters = NULL;
}

static void test_browse(void)
{
    fk_test_adapters = t_find;
    static const char *const ids[] = {"standardebooks", "gutenberg"};
    static const char *const bodies[] = {"ok", "GARBAGE"};
    t_map(ids, bodies, NULL, 2);
    fk_run_cfg_t c = t_cfg(NULL);
    int rc;
    char *o = t_run(&c, NULL, "standardebooks", "new", &rc);
    CHECK_EQ_INT(rc, 0);
    CHECK(o && count_lines(o, "standardebooks\t") == 2 && strstr(o, "#done\tstandardebooks\t2\n"));
    o = t_run(&c, NULL, "gutenberg", "popular", &rc);
    CHECK_EQ_INT(rc, FK_E_SERVER);
    CHECK(o && !strcmp(o, "#fail\tgutenberg\t16\n"));
    t_run(&c, NULL, "standardebooks", "popular", &rc);  /* not its list */
    CHECK_EQ_INT(rc, FK_E_USAGE);
    t_run(&c, NULL, "nosuch", "new", &rc);
    CHECK_EQ_INT(rc, FK_E_USAGE);
    c = t_cfg("standardebooks off\n");
    t_run(&c, NULL, "standardebooks", "new", &rc);
    CHECK_EQ_INT(rc, FK_E_USAGE);
    fk_test_adapters = NULL;
    /* the real registry: the lookup falls through */
    CHECK(fk_find_adapter("gutenberg") == &fk_ad_gutenberg && fk_find_adapter("nosuch") == NULL);
}

#ifdef FK_TEST_CURL
static void test_curl_code_map(void)
{
    CHECK_EQ_INT(fk_curl_code(CURLE_OK, 200, 0), FK_OK);
    CHECK_EQ_INT(fk_curl_code(CURLE_OK, 206, 0), FK_OK);
    CHECK_EQ_INT(fk_curl_code(CURLE_OK, 404, 0), FK_E_SERVER);
    CHECK_EQ_INT(fk_curl_code(CURLE_OK, 503, 0), FK_E_SERVER);
    CHECK_EQ_INT(fk_curl_code(CURLE_COULDNT_RESOLVE_HOST, 0, 0), FK_E_NET);
    CHECK_EQ_INT(fk_curl_code(CURLE_COULDNT_CONNECT, 0, 0), FK_E_NET);
    CHECK_EQ_INT(fk_curl_code(CURLE_SEND_ERROR, 0, 0), FK_E_NET);
    CHECK_EQ_INT(fk_curl_code(CURLE_RECV_ERROR, 200, 0), FK_E_NET);
    CHECK_EQ_INT(fk_curl_code(CURLE_PARTIAL_FILE, 200, 0), FK_E_NET);
    /* TLS: the clock (expired / not yet valid) -> 11, anything else -> 18 */
    CHECK_EQ_INT(FK_X509_EXPIRED, 0x01);
    CHECK_EQ_INT(FK_X509_FUTURE, 0x0200);
    CHECK_EQ_INT(fk_curl_code(CURLE_PEER_FAILED_VERIFICATION, 0, FK_X509_EXPIRED), FK_E_TLS);
    CHECK_EQ_INT(fk_curl_code(CURLE_PEER_FAILED_VERIFICATION, 0, FK_X509_FUTURE), FK_E_TLS);
    CHECK_EQ_INT(fk_curl_code(CURLE_PEER_FAILED_VERIFICATION, 0, 0x08 | FK_X509_FUTURE), FK_E_TLS);
    CHECK_EQ_INT(fk_curl_code(CURLE_SSL_CONNECT_ERROR, 0, FK_X509_EXPIRED), FK_E_TLS);
    CHECK_EQ_INT(fk_curl_code(CURLE_PEER_FAILED_VERIFICATION, 0, 0x08), FK_E_CERT); /* not trusted */
    CHECK_EQ_INT(fk_curl_code(CURLE_PEER_FAILED_VERIFICATION, 0, 0x04), FK_E_CERT); /* name */
    CHECK_EQ_INT(fk_curl_code(CURLE_PEER_FAILED_VERIFICATION, 0, 0), FK_E_CERT);
    CHECK_EQ_INT(fk_curl_code(CURLE_SSL_CONNECT_ERROR, 0, 0), FK_E_CERT);
    CHECK_EQ_INT(fk_curl_code(CURLE_SSL_CACERT_BADFILE, 0, 0), FK_E_CERT);
    CHECK_EQ_INT(fk_curl_code(CURLE_SSL_CERTPROBLEM, 0, 0), FK_E_CERT);
    /* the flags only matter for TLS failures */
    CHECK_EQ_INT(fk_curl_code(CURLE_OK, 200, FK_X509_EXPIRED), FK_OK);
    CHECK_EQ_INT(fk_curl_code(CURLE_COULDNT_CONNECT, 0, FK_X509_EXPIRED), FK_E_NET);
    CHECK_EQ_INT(fk_curl_code(CURLE_OPERATION_TIMEDOUT, 0, 0), FK_E_TIMEOUT);
    CHECK_EQ_INT(fk_curl_code(CURLE_WRITE_ERROR, 200, 0), FK_E_TOOBIG);
    CHECK_EQ_INT(fk_curl_code(CURLE_FILESIZE_EXCEEDED, 200, 0), FK_E_TOOBIG);
    CHECK_EQ_INT(fk_curl_code(CURLE_UNSUPPORTED_PROTOCOL, 301, 0), FK_E_SERVER); /* redirect to http */
    CHECK_EQ_INT(fk_curl_code(CURLE_TOO_MANY_REDIRECTS, 301, 0), FK_E_SERVER);
}
#endif

int main(void)
{
    if (!mkdtemp(tmpd)) {
        perror("mkdtemp");
        return 1;
    }
    unsetenv("KINDLING_FETCH_LOG");
    char cmd[600];
    snprintf(cmd, sizeof cmd, "python3 -I fixtures/books/mkbooks.py '%s/books'", tmpd);
    if (system(cmd) != 0) {
        fprintf(stderr, "test_get: %s failed\n", cmd);
        return 1;
    }
    printf("test_get:\n");
    RUN(test_urlmap_many);
    RUN(test_urlmap_delay_total);
    RUN(test_urlmap_toobig);
    RUN(test_urlmap_log);
    RUN(test_download_ok);
    RUN(test_download_drop);
    RUN(test_sniff_types);
    RUN(test_sniff_html_is_not_book);
    RUN(test_sniff_truncated_zip);
    RUN(test_name_basic);
    RUN(test_name_hostile);
    RUN(test_name_clash_case);
    RUN(test_name_utf8_cut);
    RUN(test_search_merge_order);
    RUN(test_search_one_source_garbage);
    RUN(test_search_all_tls);
    RUN(test_search_disabled_sources);
    RUN(test_browse);
#ifdef FK_TEST_CURL
    RUN(test_curl_code_map);
#else
    printf("  %-48s skip (no <curl/curl.h>; set CURL_CFLAGS)\n", "test_curl_code_map");
#endif
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", tmpd);
    if (system(cmd) != 0)
        fprintf(stderr, "test_get: could not remove %s\n", tmpd);
    return TEST_SUMMARY("test_get");
}
