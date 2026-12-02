/* Host unit tests: kindling-launcher pure helpers, library scan, layout. */
#define _GNU_SOURCE
#include "layout.h"
#include "library.h"
#include "paths.h"
#include "util.h"
#include "test-harness.h"

#include <fcntl.h>
#include <ftw.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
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

/* ---- temp tree helpers ---- */

static char tmproot[256];

static void mkfile(const char *rel, size_t size)
{
    char p[PATH_MAX];
    snprintf(p, sizeof p, "%s/%s", tmproot, rel);
    int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        perror(p);
        return;
    }
    if (size && ftruncate(fd, (off_t)size) < 0)
        perror("ftruncate");
    close(fd);
}

static void mkd(const char *rel)
{
    char p[PATH_MAX];
    snprintf(p, sizeof p, "%s/%s", tmproot, rel);
    mkdir(p, 0755);
}

static int rm_cb(const char *p, const struct stat *s, int f, struct FTW *w)
{
    (void)s;
    (void)f;
    (void)w;
    return remove(p);
}

static void make_tmproot(void)
{
    snprintf(tmproot, sizeof tmproot, "%s/kl-test-XXXXXX", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
    if (!mkdtemp(tmproot)) {
        perror("mkdtemp");
        exit(1);
    }
}

static void remove_tmproot(void)
{
    nftw(tmproot, rm_cb, 16, FTW_DEPTH | FTW_PHYS);
}

/* ---- util ---- */

static void test_strlcpy(void)
{
    char b[5];
    CHECK_EQ_INT(kl_strlcpy(b, "abc", sizeof b), 0);
    CHECK_EQ_STR(b, "abc");
    CHECK_EQ_INT(kl_strlcpy(b, "abcdef", sizeof b), 1);
    CHECK_EQ_STR(b, "abcd");
    CHECK_EQ_INT(kl_strlcpy(b, NULL, sizeof b), 0);
    CHECK_EQ_STR(b, "");
    CHECK_EQ_INT(kl_snprintf(b, sizeof b, "%d", 1234), 0);
    CHECK_EQ_INT(kl_snprintf(b, sizeof b, "%d", 12345), -1);
}

static void test_strcasecmp(void)
{
    CHECK(kl_strcasecmp("abc", "ABC") == 0);
    CHECK(kl_strcasecmp("apple", "Banana") < 0);
    CHECK(kl_strcasecmp("Zebra", "apple") > 0);
    CHECK(kl_strcasecmp("a", "ab") < 0);
    CHECK(kl_strcasecmp("\xc3\xa9", "\xc3\xa9") == 0);
}

static void test_human_size(void)
{
    char b[32];
    kl_human_size(0, b, sizeof b);
    CHECK_EQ_STR(b, "0 B");
    kl_human_size(1023, b, sizeof b);
    CHECK_EQ_STR(b, "1023 B");
    kl_human_size(1024, b, sizeof b);
    CHECK_EQ_STR(b, "1.0 KB");
    kl_human_size(1536, b, sizeof b);
    CHECK_EQ_STR(b, "1.5 KB");
    kl_human_size(150 * 1024 + 300, b, sizeof b);
    CHECK_EQ_STR(b, "150 KB");
    kl_human_size(1048575, b, sizeof b);
    CHECK_EQ_STR(b, "1.0 MB");
    kl_human_size(5000000, b, sizeof b);
    CHECK_EQ_STR(b, "4.8 MB");
    kl_human_size(3ULL * 1024 * 1024 * 1024, b, sizeof b);
    CHECK_EQ_STR(b, "3.0 GB");
    kl_human_size(UINT64_MAX, b, sizeof b); /* must not crash */
    CHECK(strstr(b, "TB") != NULL);
    char tiny[4];
    kl_human_size(123456789, tiny, sizeof tiny); /* truncated, terminated */
    CHECK(strlen(tiny) == 3);
}

static void test_uptime(void)
{
    char b[32];
    kl_format_uptime(59, b, sizeof b);
    CHECK_EQ_STR(b, "0m");
    kl_format_uptime(3 * 3600 + 5 * 60, b, sizeof b);
    CHECK_EQ_STR(b, "3h 5m");
    kl_format_uptime(2 * 86400 + 3600 + 60, b, sizeof b);
    CHECK_EQ_STR(b, "2d 1h 1m");
    kl_format_uptime(-5, b, sizeof b);
    CHECK_EQ_STR(b, "0m");
}

static void test_pagination(void)
{
    CHECK_EQ_INT(kl_page_count(0, 12), 1);
    CHECK_EQ_INT(kl_page_count(12, 12), 1);
    CHECK_EQ_INT(kl_page_count(13, 12), 2);
    CHECK_EQ_INT(kl_page_count(5, 0), 1);
    CHECK_EQ_INT(kl_page_clamp(-1, 30, 12), 0);
    CHECK_EQ_INT(kl_page_clamp(2, 30, 12), 2);
    CHECK_EQ_INT(kl_page_clamp(3, 30, 12), 2);
    CHECK_EQ_INT(kl_page_clamp(5, 0, 12), 0);
}

static void test_formats(void)
{
    CHECK_EQ_INT(kl_format_of("book.epub"), KL_FMT_EPUB);
    CHECK_EQ_INT(kl_format_of("BOOK.EPUB"), KL_FMT_EPUB);
    CHECK_EQ_INT(kl_format_of("a.b.Pdf"), KL_FMT_PDF);
    CHECK_EQ_INT(kl_format_of("x.cbz"), KL_FMT_CBZ);
    CHECK_EQ_INT(kl_format_of("x.cbr"), KL_FMT_CBR);
    CHECK_EQ_INT(kl_format_of("x.djvu"), KL_FMT_DJVU);
    CHECK_EQ_INT(kl_format_of("x.txt"), KL_FMT_TXT);
    CHECK_EQ_INT(kl_format_of("x.mobi"), KL_FMT_MOBI);
    CHECK_EQ_INT(kl_format_of("x.fb2"), KL_FMT_FB2);
    CHECK_EQ_INT(kl_format_of("x.azw"), KL_FMT_AZW);
    CHECK_EQ_INT(kl_format_of("x.azw3"), KL_FMT_AZW3);
    CHECK_EQ_INT(kl_format_of("a.XPS"), KL_FMT_XPS);
    CHECK_EQ_INT(kl_format_of("a.oxps"), KL_FMT_XPS);
    CHECK_EQ_STR(kl_format_label(KL_FMT_XPS), "XPS");
    CHECK_EQ_INT(kl_format_of("x.kfx"), KL_FMT_NONE);
    CHECK_EQ_INT(kl_format_of("epub"), KL_FMT_NONE);
    CHECK_EQ_INT(kl_format_of(".epub"), KL_FMT_NONE);
    CHECK_EQ_INT(kl_format_of("x."), KL_FMT_NONE);
    CHECK_EQ_INT(kl_format_of(NULL), KL_FMT_NONE);
    CHECK_EQ_STR(kl_format_label(KL_FMT_AZW3), "AZW3");
    CHECK_EQ_STR(kl_format_label(KL_FMT_NONE), "");
    CHECK_EQ_STR(kl_format_label((kl_format_t)99), "");
}

static void test_status_parse(void)
{
    kl_status_t st;
    int n = kl_parse_status("battery=87\ncharging=1\ncharger_online=1\nfrontlight=40\n"
                            "state=awake\nupdated=1795958246\nfuture_key=zzz\n",
                            &st);
    CHECK_EQ_INT(n, 6);
    CHECK_EQ_INT(st.battery, 87);
    CHECK_EQ_INT(st.charging, 1);
    CHECK_EQ_INT(st.charger_online, 1);
    CHECK_EQ_INT(st.frontlight, 40);
    CHECK_EQ_STR(st.state, "awake");
    CHECK_EQ_INT(st.updated, 1795958246L);

    n = kl_parse_status("battery=-1\ncharging=2\nfrontlight=abc\nstate=\n", &st);
    CHECK_EQ_INT(n, 0);
    CHECK_EQ_INT(st.battery, -1);
    CHECK_EQ_INT(st.charging, -1);
    CHECK_EQ_INT(st.frontlight, -1);
    CHECK_EQ_STR(st.state, "");

    n = kl_parse_status("battery=101\r\nbattery=55\r\nstate=suspending\r\n", &st);
    CHECK_EQ_INT(st.battery, 55);
    CHECK_EQ_STR(st.state, "suspending");
    CHECK_EQ_INT(kl_parse_status("", &st), 0);
    CHECK_EQ_INT(kl_parse_status(NULL, &st), 0);
    /* very long line is skipped, following lines still parsed */
    char big[600];
    memset(big, 'x', sizeof big);
    memcpy(big, "state=", 6);
    strcpy(big + 400, "\nbattery=12");
    CHECK_EQ_INT(kl_parse_status(big, &st), 1);
    CHECK_EQ_INT(st.battery, 12);
}

static void test_wireless(void)
{
    const char *t =
        "Inter-| sta-|   Quality        |   Discarded packets               | Missed | WE\n"
        " face | tus | link level noise |  nwid  crypt   frag  retry   misc | beacon | 22\n"
        "  wlan0: 0000   54.  -56.  -256        0      0      0      0      0        0\n";
    int dbm = 0;
    CHECK_EQ_INT(kl_parse_wireless_level(t, "wlan0", &dbm), 0);
    CHECK_EQ_INT(dbm, -56);
    CHECK_EQ_INT(kl_parse_wireless_level(t, "wlan1", &dbm), -1);
    CHECK_EQ_INT(kl_parse_wireless_level(t, "", &dbm), -1);
    CHECK_EQ_INT(kl_parse_wireless_level("  wlan0: 0000   54.  200.  0\n", "wlan0", &dbm), 0);
    CHECK_EQ_INT(dbm, -56);
    CHECK_EQ_INT(kl_parse_wireless_level("  wlan0: zz\n", "wlan0", &dbm), -1);
    CHECK_EQ_INT(kl_signal_bars(-40), 4);
    CHECK_EQ_INT(kl_signal_bars(-60), 3);
    CHECK_EQ_INT(kl_signal_bars(-70), 2);
    CHECK_EQ_INT(kl_signal_bars(-85), 1);
    CHECK_EQ_INT(kl_signal_bars(-95), 0);
}

static void test_conf(void)
{
    char v[64], out[256];
    const char *t = "# comment\nexport KINDLING_IDLE_TIMEOUT=\"600\"\nOTHER=1\n";
    CHECK_EQ_INT(kl_conf_get(t, "KINDLING_IDLE_TIMEOUT", v, sizeof v), 0);
    CHECK_EQ_STR(v, "600");
    CHECK_EQ_INT(kl_conf_get(t, "OTHER", v, sizeof v), 0);
    CHECK_EQ_STR(v, "1");
    CHECK_EQ_INT(kl_conf_get(t, "MISSING", v, sizeof v), -1);
    CHECK_EQ_INT(kl_conf_get(t, "OTH", v, sizeof v), -1);
    CHECK_EQ_INT(kl_conf_get(t, "bad key", v, sizeof v), -1);

    CHECK_EQ_INT(kl_conf_set(t, "KINDLING_IDLE_TIMEOUT", "1800", out, sizeof out), 0);
    CHECK_EQ_STR(out, "# comment\nKINDLING_IDLE_TIMEOUT=1800\nOTHER=1\n");
    CHECK_EQ_INT(kl_conf_set("", "A", "x", out, sizeof out), 0);
    CHECK_EQ_STR(out, "A=x\n");
    CHECK_EQ_INT(kl_conf_set("B=1", "A", "2", out, sizeof out), 0);
    CHECK_EQ_STR(out, "B=1\nA=2\n");
    CHECK_EQ_INT(kl_conf_set("A=1\nA=3\n", "A", "2", out, sizeof out), 0);
    CHECK_EQ_STR(out, "A=2\n");
    /* shell injection attempts are refused */
    CHECK_EQ_INT(kl_conf_set("", "A", "1; rm -rf /", out, sizeof out), -1);
    CHECK_EQ_INT(kl_conf_set("", "A", "$(x)", out, sizeof out), -1);
    CHECK_EQ_INT(kl_conf_set("", "A=B", "1", out, sizeof out), -1);
    CHECK_EQ_INT(kl_conf_set("", "1A", "1", out, sizeof out), -1);
    char small[4];
    CHECK_EQ_INT(kl_conf_set("", "AB", "12", small, sizeof small), -1);
}

static void test_sleep_cycle(void)
{
    CHECK_EQ_INT(kl_sleep_next(300), 600);
    CHECK_EQ_INT(kl_sleep_next(600), 1800);
    CHECK_EQ_INT(kl_sleep_next(1800), 0);
    CHECK_EQ_INT(kl_sleep_next(0), 300);
    CHECK_EQ_INT(kl_sleep_next(42), 600);
    char b[16];
    kl_sleep_label(0, b, sizeof b);
    CHECK_EQ_STR(b, "Never");
    kl_sleep_label(600, b, sizeof b);
    CHECK_EQ_STR(b, "10 min");
    kl_sleep_label(45, b, sizeof b);
    CHECK_EQ_STR(b, "45 s");
}

static void test_files(void)
{
    make_tmproot();
    char p[PATH_MAX], buf[64];
    snprintf(p, sizeof p, "%s/f", tmproot);
    CHECK_EQ_INT(kl_write_file_atomic(p, "42\n", 3), 0);
    long v = 0;
    CHECK_EQ_INT(kl_read_int(p, &v), 0);
    CHECK_EQ_INT(v, 42);
    CHECK_EQ_INT(kl_read_file(p, buf, 2), 1); /* truncated read */
    CHECK_EQ_STR(buf, "4");
    snprintf(p, sizeof p, "%s/missing", tmproot);
    CHECK_EQ_INT(kl_read_int(p, &v), -1);
    CHECK_EQ_INT(kl_read_file(p, buf, sizeof buf), -1);
    CHECK_EQ_STR(buf, "");
    snprintf(p, sizeof p, "%s/nodir/f", tmproot);
    CHECK_EQ_INT(kl_write_file_atomic(p, "x", 1), -1);
    remove_tmproot();
}

/* ---- library ---- */

static int find_book(const kl_booklist_t *l, const char *name)
{
    for (int i = 0; i < l->n; i++)
        if (!strcmp(l->v[i].name, name))
            return i;
    return -1;
}

static void test_library_scan(void)
{
    make_tmproot();
    mkfile("zebra.epub", 10);
    mkfile("Apple.PDF", 2048);
    mkfile("banana.cbz", 1);
    mkfile("notes.doc", 1);     /* not a book */
    mkfile(".hidden.epub", 1);  /* hidden */
    mkd("kindling");
    mkfile("kindling/rootfs.txt", 1); /* system dir skipped */
    mkd("system");
    mkfile("system/x.pdf", 1);
    mkd("documents");
    mkfile("documents/Middle.mobi", 5);
    mkd("documents/Book.sdr");
    mkfile("documents/Book.sdr/meta.lua", 1); /* *.sdr: a plain folder, no book in it */
    mkd("documents/a");
    mkd("documents/a/b");
    mkd("documents/a/b/c");
    mkd("documents/a/b/c/d");
    mkfile("documents/a/b/c/deep3.txt", 1);   /* depth 3: included */
    mkfile("documents/a/b/c/d/deep4.txt", 1); /* depth 4: excluded */
    mkd("comics");
    mkfile("comics/kindling.cbr", 1); /* name "kindling" only skipped as top dir */
    mkd("comics/kindling");
    mkfile("comics/kindling/inner.fb2", 1);
    mkd(".git");
    mkfile(".git/x.txt", 1);
    /* symlinks are not followed */
    char lp[PATH_MAX];
    snprintf(lp, sizeof lp, "%s/link.epub", tmproot);
    if (symlink("zebra.epub", lp) < 0)
        perror("symlink");
    snprintf(lp, sizeof lp, "%s/loop", tmproot);
    if (symlink(".", lp) < 0)
        perror("symlink");
    /* non-UTF-8 and very long names are fine */
    mkfile("caf\xe9.txt", 1);
    char longname[260];
    memset(longname, 'L', 250);
    strcpy(longname + 250, ".epub");
    mkfile(longname, 1);

    kl_booklist_t l = {0};
    int n = kl_library_scan(tmproot, &l);
    CHECK_EQ_INT(n, l.n);
    CHECK(find_book(&l, "zebra.epub") >= 0);
    CHECK(find_book(&l, "Apple.PDF") >= 0);
    CHECK(find_book(&l, "banana.cbz") >= 0);
    CHECK(find_book(&l, "Middle.mobi") >= 0);
    CHECK(find_book(&l, "deep3.txt") >= 0);
    CHECK(find_book(&l, "kindling.cbr") >= 0);
    CHECK(find_book(&l, "inner.fb2") >= 0);
    CHECK(find_book(&l, "caf\xe9.txt") >= 0);
    CHECK(find_book(&l, longname) >= 0);
    CHECK(find_book(&l, "notes.doc") < 0);
    CHECK(find_book(&l, ".hidden.epub") < 0);
    CHECK(find_book(&l, "rootfs.txt") < 0);
    CHECK(find_book(&l, "x.pdf") < 0);
    CHECK(find_book(&l, "meta.lua") < 0);
    CHECK(find_book(&l, "deep4.txt") < 0);
    CHECK(find_book(&l, "link.epub") < 0);
    CHECK(find_book(&l, "x.txt") < 0);
    CHECK_EQ_INT(n, 9);
    /* each book listed once (documents/ is not scanned twice) */
    int mid = find_book(&l, "Middle.mobi");
    CHECK_EQ_STR(l.v[mid].dir, "documents");
    CHECK_EQ_INT(l.v[mid].size, 5);
    CHECK_EQ_INT(l.v[mid].fmt, KL_FMT_MOBI);
    int deep = find_book(&l, "deep3.txt");
    CHECK_EQ_STR(l.v[deep].dir, "documents/a/b/c");
    int z = find_book(&l, "zebra.epub");
    CHECK_EQ_STR(l.v[z].dir, "");
    char want[PATH_MAX];
    snprintf(want, sizeof want, "%s/zebra.epub", tmproot);
    CHECK_EQ_STR(l.v[z].path, want);
    /* sorted case-insensitively */
    for (int i = 1; i < l.n; i++)
        CHECK(kl_strcasecmp(l.v[i - 1].name, l.v[i].name) <= 0);
    CHECK_EQ_STR(l.v[0].name, "Apple.PDF");
    CHECK_EQ_STR(l.v[1].name, "banana.cbz");

    /* rescanning replaces the contents */
    n = kl_library_scan(tmproot, &l);
    CHECK_EQ_INT(n, 9);
    kl_library_free(&l);
    CHECK_EQ_INT(l.n, 0);

    /* missing / empty roots */
    char missing[PATH_MAX];
    snprintf(missing, sizeof missing, "%s/nope", tmproot);
    CHECK_EQ_INT(kl_library_scan(missing, &l), 0);
    mkd("empty");
    snprintf(missing, sizeof missing, "%s/empty", tmproot);
    CHECK_EQ_INT(kl_library_scan(missing, &l), 0);
    kl_library_free(&l);
    remove_tmproot();
}

static void test_library_limit(void)
{
    kl_booklist_t l = {0};
    int ok = 0;
    for (int i = 0; i < KL_LIB_MAX_BOOKS + 10; i++) {
        char p[64];
        snprintf(p, sizeof p, "/x/b%05d.epub", KL_LIB_MAX_BOOKS + 10 - i);
        if (kl_library_add(&l, p, "", 1, 0, KL_FMT_EPUB) == 0)
            ok++;
    }
    CHECK_EQ_INT(ok, KL_LIB_MAX_BOOKS);
    CHECK_EQ_INT(l.truncated, 1);
    kl_library_sort(&l);
    CHECK_EQ_STR(l.v[0].name, "b00011.epub");
    kl_library_free(&l);
}

static void test_shelf_of(void)
{
    char s[64];
    CHECK_EQ_INT(kl_shelf_of("documents/Strategy", s, sizeof s), 1);
    CHECK_EQ_STR(s, "Strategy");
    CHECK_EQ_INT(kl_shelf_of("documents/One Piece/Vol 1-10", s, sizeof s), 1);
    CHECK_EQ_STR(s, "One Piece");
    CHECK_EQ_INT(kl_shelf_of("documents", s, sizeof s), 0);
    CHECK_EQ_INT(kl_shelf_of("", s, sizeof s), 0);
    CHECK_EQ_INT(kl_shelf_of("Downloads", s, sizeof s), 0);
}

static void test_book_display(void)
{
    kl_booklist_t l = {0};
    char buf[128];
    CHECK_EQ_INT(kl_library_add(&l, "/x/Dune.epub", "", 1, 0, KL_FMT_EPUB), 0);
    CHECK_EQ_INT(kl_library_add(&l, "/x/x", "", 1, 0, KL_FMT_EPUB), 0);
    CHECK_EQ_STR(kl_book_display(&l.v[0], buf, sizeof buf), "Dune");
    CHECK_EQ_INT(kl_book_set_meta(&l.v[0], "Dune Messiah", "Frank Herbert"), 0);
    CHECK_EQ_STR(kl_book_display(&l.v[0], buf, sizeof buf), "Dune Messiah");
    CHECK_EQ_INT(kl_book_set_meta(&l.v[0], "", ""), 0);
    CHECK(l.v[0].title == NULL && l.v[0].author == NULL);
    CHECK_EQ_STR(kl_book_display(&l.v[1], buf, sizeof buf), "x");
    kl_library_free(&l);
}

/* Equal (unopened, same mtime) books: natural order of the displayed title. */
static void test_library_natural_sort(void)
{
    kl_booklist_t l = {0};
    CHECK_EQ_INT(kl_library_add(&l, "/x/One Piece 10.epub", "", 1, 0, KL_FMT_EPUB), 0);
    CHECK_EQ_INT(kl_library_add(&l, "/x/one piece 2.epub", "", 1, 0, KL_FMT_EPUB), 0);
    CHECK_EQ_INT(kl_library_add(&l, "/x/Zed.pdf", "", 1, 0, KL_FMT_PDF), 0);
    CHECK_EQ_INT(kl_library_add(&l, "/x/b.epub", "", 1, 0, KL_FMT_EPUB), 0);
    CHECK_EQ_INT(kl_book_set_meta(&l.v[2], "Alpha", NULL), 0);
    kl_library_sort(&l);
    CHECK_EQ_STR(l.v[0].name, "Zed.pdf");
    CHECK_EQ_STR(l.v[1].name, "b.epub");
    CHECK_EQ_STR(l.v[2].name, "one piece 2.epub");
    CHECK_EQ_STR(l.v[3].name, "One Piece 10.epub");
    kl_library_free(&l);
}

/* Owner's order (2026-12-02): opened books first, most recently read first;
 * then the rest, newest file first; ties in natural name order. */
static void test_book_cmp_order(void)
{
    kl_booklist_t l = {0};
    CHECK_EQ_INT(kl_library_add(&l, "/x/Old unread.epub", "", 1, 100, KL_FMT_EPUB), 0);
    CHECK_EQ_INT(kl_library_add(&l, "/x/New unread.epub", "", 1, 900, KL_FMT_EPUB), 0);
    CHECK_EQ_INT(kl_library_add(&l, "/x/Read long ago.epub", "", 1, 50, KL_FMT_EPUB), 0);
    CHECK_EQ_INT(kl_library_add(&l, "/x/Read today.pdf", "", 1, 10, KL_FMT_PDF), 0);
    CHECK_EQ_INT(kl_library_add(&l, "/x/Vol 10.cbz", "", 1, 500, KL_FMT_CBZ), 0);
    CHECK_EQ_INT(kl_library_add(&l, "/x/Vol 2.cbz", "", 1, 500, KL_FMT_CBZ), 0);
    CHECK_EQ_INT(kl_library_add(&l, "/x/z same.epub", "", 1, 1, KL_FMT_EPUB), 0);
    CHECK_EQ_INT(kl_library_add(&l, "/x/a same.epub", "", 1, 1, KL_FMT_EPUB), 0);
    l.v[2].read_at = 1000;
    l.v[3].read_at = 5000;
    l.v[6].read_at = l.v[7].read_at = 3000; /* same read time: by name */
    kl_library_sort(&l);
    const char *want[] = {"Read today.pdf", "a same.epub", "z same.epub", "Read long ago.epub",
                          "New unread.epub", "Vol 2.cbz", "Vol 10.cbz", "Old unread.epub"};
    for (int i = 0; i < 8; i++)
        CHECK_EQ_STR(l.v[i].name, want[i]);
    /* opened beats unopened even when the file is much newer */
    CHECK(kl_book_cmp(&l.v[3], &l.v[4]) < 0);
    CHECK(kl_book_cmp(&l.v[4], &l.v[3]) > 0);
    CHECK(kl_book_cmp(&l.v[0], &l.v[0]) == 0);
    /* a title replaces the file name in the tie break */
    CHECK_EQ_INT(kl_book_set_meta(&l.v[6], "Aardvark", NULL), 0); /* "Vol 10" */
    kl_library_sort(&l);
    CHECK_EQ_STR(l.v[5].name, "Vol 10.cbz");
    CHECK_EQ_STR(l.v[6].name, "Vol 2.cbz");
    kl_library_free(&l);
}

static void set_mtime(const char *rel, long t)
{
    char p[PATH_MAX];
    snprintf(p, sizeof p, "%s/%s", tmproot, rel);
    struct timeval tv[2] = {{t, 0}, {t, 0}};
    CHECK_EQ_INT(utimes(p, tv), 0);
}

/* read_at: the reader's .pos (by key); a "<stem>.sdr" folder counts for nothing. */
static void test_book_read_at(void)
{
    make_tmproot();
    mkd("kindling");
    mkd("kindling/reader");
    mkd("documents");
    mkfile("documents/pos.epub", 10);
    mkfile("documents/ko.mobi", 11);
    mkfile("documents/both.epub", 12);
    mkfile("documents/none.epub", 13);
    mkfile("documents/nokey.epub", 14);
    mkfile("kindling/reader/00000000000000aa.pos", 5);
    set_mtime("kindling/reader/00000000000000aa.pos", 2000);
    mkd("documents/ko.sdr");
    mkfile("documents/ko.sdr/metadata.mobi.lua", 5);
    set_mtime("documents/ko.sdr/metadata.mobi.lua", 3000);
    set_mtime("documents/ko.sdr", 1500);
    set_mtime("documents/ko.mobi", 300); /* unread: newest file first */
    set_mtime("documents/nokey.epub", 200);
    set_mtime("documents/none.epub", 100);
    mkfile("kindling/reader/00000000000000bb.pos", 5);
    set_mtime("kindling/reader/00000000000000bb.pos", 4000);
    mkd("documents/both.sdr");
    set_mtime("documents/both.sdr", 3500);
    mkd("documents/nokey.sdr");
    set_mtime("documents/nokey.sdr", 1200);
    mkfile("kindling/reader/00000000000000cc.pos", 5); /* nobody's */

    kl_booklist_t l = {0};
    CHECK_EQ_INT(kl_library_scan(tmproot, &l), 5);
    for (int i = 0; i < l.n; i++) {
        CHECK(l.v[i].read_at == 0); /* the scan knows no keys */
        if (strcmp(l.v[i].name, "pos.epub") == 0)
            kl_strlcpy(l.v[i].key, "00000000000000aa", sizeof l.v[i].key);
        else if (strcmp(l.v[i].name, "both.epub") == 0)
            kl_strlcpy(l.v[i].key, "00000000000000bb", sizeof l.v[i].key);
        else if (strcmp(l.v[i].name, "none.epub") == 0)
            kl_strlcpy(l.v[i].key, "00000000000000dd", sizeof l.v[i].key);
    }
    kl_library_recency(&l, tmproot);
    kl_library_sort(&l);
    CHECK_EQ_INT(l.n, 5);
    if (l.n == 5) {
        CHECK_EQ_STR(l.v[0].name, "both.epub"); /* its .pos (4000), not the .sdr */
        CHECK(l.v[0].read_at == 4000);
        CHECK_EQ_STR(l.v[1].name, "pos.epub");
        CHECK(l.v[1].read_at == 2000);
        CHECK_EQ_STR(l.v[2].name, "ko.mobi"); /* .sdr ignored: unread */
        CHECK(l.v[2].read_at == 0);
        CHECK_EQ_STR(l.v[3].name, "nokey.epub");
        CHECK(l.v[3].read_at == 0);
        CHECK_EQ_STR(l.v[4].name, "none.epub");
        CHECK(l.v[4].read_at == 0);
    }
    kl_library_free(&l);
    remove_tmproot();
}

static void make_shelf_tree(void)
{
    make_tmproot();
    mkd("documents");
    mkd("documents/Strategy");
    mkd("documents/Strategy/sub");
    mkd("documents/Empty");
    mkd("documents/x.sdr");
    mkfile("documents/Strategy/a.epub", 1);
    mkfile("documents/Strategy/sub/b.epub", 1);
    mkfile("documents/c.epub", 1);
    mkd("Downloads");
    mkfile("Downloads/d.pdf", 1);
}

static void test_library_shelves_scan(void)
{
    make_shelf_tree();
    kl_booklist_t l = {0};
    CHECK_EQ_INT(kl_library_scan(tmproot, &l), 4);
    kl_shelves_t s;
    CHECK_EQ_INT(kl_shelves_load(tmproot, &l, &s), 3); /* x.sdr is a shelf like any folder */
    CHECK_EQ_STR(s.name[0], "Empty");
    CHECK_EQ_INT(s.count[0], 0);
    CHECK_EQ_STR(s.name[1], "Strategy");
    CHECK_EQ_INT(s.count[1], 2);
    CHECK_EQ_STR(s.name[2], "x.sdr");
    CHECK_EQ_INT(s.count[2], 0);
    CHECK_EQ_INT(s.unshelved, 2);
    int b = find_book(&l, "b.epub");
    CHECK(b >= 0 && l.v[b].shelf);
    if (b >= 0 && l.v[b].shelf)
        CHECK_EQ_STR(l.v[b].shelf, "Strategy");
    CHECK(l.v[b].mtime > 0);
    kl_shelves_free(&s);
    kl_library_free(&l);
    remove_tmproot();
    /* missing documents/ */
    make_tmproot();
    CHECK_EQ_INT(kl_shelves_load(tmproot, &l, &s), 0);
    kl_shelves_free(&s);
    remove_tmproot();
}

static void test_library_filter(void)
{
    make_shelf_tree();
    kl_booklist_t l = {0};
    kl_library_scan(tmproot, &l);
    kl_view_t v;
    CHECK_EQ_INT(kl_library_filter(&l, NULL, 0, "", &v), 4);
    kl_view_free(&v);
    CHECK_EQ_INT(kl_library_filter(&l, "Strategy", 0, "", &v), 2);
    kl_view_free(&v);
    CHECK_EQ_INT(kl_library_filter(&l, NULL, 1, "", &v), 2);
    kl_view_free(&v);
    CHECK_EQ_INT(kl_library_filter(&l, NULL, 0, "  B.EPUB ", &v), 1);
    CHECK_EQ_STR(l.v[v.v[0]].name, "b.epub");
    kl_view_free(&v);
    int c = find_book(&l, "c.epub");
    CHECK_EQ_INT(kl_book_set_meta(&l.v[c], "Ancillary", "Ann Leckie"), 0);
    CHECK_EQ_INT(kl_library_filter(&l, NULL, 0, "leck", &v), 1);
    kl_view_free(&v);
    CHECK_EQ_INT(kl_library_filter(&l, NULL, 0, "ancil", &v), 1);
    kl_view_free(&v);
    CHECK_EQ_INT(kl_library_find(&l, l.v[c].path), c);
    CHECK_EQ_INT(kl_library_find(&l, "/nope"), -1);
    kl_library_free(&l);
    remove_tmproot();
}

/* ---- layout / hit testing ---- */

static void test_nav_hit(void)
{
    int w = 758, h = 1024;
    CHECK_EQ_INT(SCREEN_COUNT, 4);
    CHECK_EQ_INT(kl_nav_hit(758, 1024, 94, 992), SCREEN_HOME);
    CHECK_EQ_INT(kl_nav_hit(758, 1024, 284, 992), SCREEN_GETBOOKS);
    CHECK_EQ_INT(kl_nav_hit(758, 1024, 473, 992), SCREEN_ORGANIZE);
    CHECK_EQ_INT(kl_nav_hit(758, 1024, 663, 992), SCREEN_SETTINGS);
    CHECK_EQ_INT(kl_nav_hit(758, 1024, 757, 1023), SCREEN_SETTINGS);
    /* the old test coordinates still land on Home and Settings */
    CHECK_EQ_INT(kl_nav_hit(758, 1024, 126, 990), SCREEN_HOME);
    CHECK_EQ_INT(kl_nav_hit(758, 1024, 631, 992), SCREEN_SETTINGS);
    CHECK_EQ_INT(kl_nav_hit(758, 1024, 672, 992), SCREEN_SETTINGS);
    CHECK_EQ_INT(kl_nav_hit(w, h, 10, h - 10), SCREEN_HOME);
    CHECK_EQ_INT(kl_nav_hit(w, h, w - 1, h - 1), SCREEN_SETTINGS);
    CHECK_EQ_INT(kl_nav_hit(w, h, w / 2, h - KL_NAV_H - 1), -1);
    CHECK_EQ_INT(kl_nav_hit(w, h, w / 2 + 10, h - KL_NAV_H), SCREEN_ORGANIZE);
    CHECK_EQ_INT(kl_nav_hit(w, h, w, h - 10), -1);
    CHECK_EQ_INT(kl_nav_hit(w, h, -1, h - 10), -1);
    /* buttons tile the bar exactly */
    int total = 0;
    for (int i = 0; i < SCREEN_COUNT; i++) {
        kindle_rect_t b = kl_nav_button(w, h, i);
        CHECK(b.h >= 60);
        total += b.w;
    }
    CHECK_EQ_INT(total, w);
    kindle_rect_t c = kl_content_rect(w, h);
    CHECK_EQ_INT(c.y, KL_STATUS_H);
    CHECK_EQ_INT(c.y + c.h, h - KL_NAV_H);
}

static void test_list_layout(void)
{
    int w = 758, h = 1024;
    kl_list_layout_t l = kl_list_layout(kl_content_rect(w, h), KL_HEADER_H, KL_PAGER_H, KL_ROW_H);
    int rows = kl_list_rows(&l);
    CHECK_EQ_INT(rows, (h - KL_STATUS_H - KL_NAV_H - KL_HEADER_H - KL_PAGER_H) / KL_ROW_H);
    CHECK(rows >= 10);
    kindle_rect_t r0 = kl_list_row(&l, 0);
    CHECK_EQ_INT(r0.y, KL_STATUS_H + KL_HEADER_H);
    CHECK_EQ_INT(kl_list_row_hit(&l, 100, r0.y), 0);
    CHECK_EQ_INT(kl_list_row_hit(&l, 100, r0.y + KL_ROW_H - 1), 0);
    CHECK_EQ_INT(kl_list_row_hit(&l, 100, r0.y + KL_ROW_H), 1);
    CHECK_EQ_INT(kl_list_row_hit(&l, 100, r0.y - 1), -1); /* header */
    kindle_rect_t last = kl_list_row(&l, rows - 1);
    CHECK_EQ_INT(kl_list_row_hit(&l, 100, last.y + last.h), -1);
    CHECK(last.y + last.h <= kl_list_pager(&l).y);
    CHECK_EQ_INT(kl_list_row(&l, rows).w, 0);
    CHECK_EQ_INT(kl_list_row(&l, -1).w, 0);

    kindle_rect_t p = kl_list_pager(&l);
    CHECK_EQ_INT(p.y + p.h, h - KL_NAV_H);
    CHECK_EQ_INT(kl_pager_hit(p, 5, p.y + 5), KL_PAGER_PREV);
    CHECK_EQ_INT(kl_pager_hit(p, w - 5, p.y + 5), KL_PAGER_NEXT);
    CHECK_EQ_INT(kl_pager_hit(p, w / 2, p.y + 5), KL_PAGER_NONE);
    CHECK_EQ_INT(kl_pager_hit(p, 5, p.y - 1), KL_PAGER_NONE);
    CHECK(kl_pager_prev(p).h >= 60);

    /* degenerate: tiny area still yields one row, no division by zero */
    kindle_rect_t tiny = {0, 0, 10, 10};
    kl_list_layout_t t = kl_list_layout(tiny, 64, 64, 0);
    CHECK_EQ_INT(kl_list_rows(&t), 1);
}

static void test_split_dialog(void)
{
    kindle_rect_t r = {10, 0, 101, 60};
    kindle_rect_t a = kl_hsplit(r, 3, 4, 0), b = kl_hsplit(r, 3, 4, 1), c = kl_hsplit(r, 3, 4, 2);
    CHECK_EQ_INT(a.x, 10);
    CHECK_EQ_INT(b.x, a.x + a.w + 4);
    CHECK_EQ_INT(c.x + c.w, 111);
    CHECK_EQ_INT(kl_hsplit(r, 3, 4, 3).w, 0);
    int w = 758, h = 1024;
    kindle_rect_t d = kl_dialog_rect(w, h);
    kindle_rect_t b0 = kl_dialog_button(w, h, 0), b1 = kl_dialog_button(w, h, 1);
    CHECK(b0.h >= 60 && b1.h >= 60);
    CHECK(b0.x + b0.w <= b1.x);
    CHECK(b0.y >= d.y && b0.y + b0.h <= d.y + d.h);
    CHECK_EQ_INT(kl_dialog_hit(w, h, b0.x + 1, b0.y + 1), 0);
    CHECK_EQ_INT(kl_dialog_hit(w, h, b1.x + b1.w - 1, b1.y + b1.h - 1), 1);
    CHECK_EQ_INT(kl_dialog_hit(w, h, d.x + 1, d.y + 1), -1);
}

static void test_paths_env(void)
{
    make_tmproot();
    setenv("KL_TEST_VAR", "", 1);
    CHECK_EQ_STR(kl_env("KL_TEST_VAR", "def"), "def");
    setenv("KL_TEST_VAR", "val", 1);
    CHECK_EQ_STR(kl_env("KL_TEST_VAR", "def"), "val");
    char with_slash[PATH_MAX + 2];
    snprintf(with_slash, sizeof with_slash, "%s/", tmproot);
    setenv("KINDLING_STORAGE", with_slash, 1);
    CHECK_EQ_STR(kl_storage_root(), tmproot); /* realpath'd, no trailing slash */
    char kd[PATH_MAX];
    snprintf(kd, sizeof kd, "%s/kindling", tmproot);
    CHECK_EQ_STR(kl_kindling_dir(), kd);
    setenv("KINDLING_SYSROOT", "/fake", 1);
    char b[64];
    CHECK_EQ_STR(kl_sys_path(b, sizeof b, "/sys/x"), "/fake/sys/x");
    unsetenv("KINDLING_SYSROOT");
    remove_tmproot();
}

static void test_natcmp(void)
{
    CHECK(kl_natcmp("One Piece 2", "One Piece 10") < 0);
    CHECK(kl_natcmp("one piece 10", "One Piece 9") > 0);
    CHECK(kl_natcmp("a", "B") < 0);
    CHECK(kl_natcmp("Vol 01", "Vol 1") != 0);
    /* fewer leading zeros sorts first (brief's rule) */
    CHECK(kl_natcmp("Vol 1", "Vol 01") < 0);
    CHECK(kl_natcmp("Vol 01", "Vol 1") > 0);
    CHECK(kl_natcmp("abc", "abc") == 0);
    CHECK(kl_natcmp("x2y", "x2z") < 0);
    CHECK(kl_natcmp("2", "10") < 0);
    CHECK(kl_natcmp("Abc", "abc") != 0);
    CHECK((kl_natcmp("Abc", "abc") < 0) != (kl_natcmp("abc", "Abc") < 0));
}

static void test_icontains(void)
{
    CHECK_EQ_INT(kl_icontains("War and Peace", "peace"), 1);
    CHECK_EQ_INT(kl_icontains("War", ""), 1);
    CHECK_EQ_INT(kl_icontains("War", "wart"), 0);
    CHECK_EQ_INT(kl_icontains("Caf\xc3\xa9", "\xc3\xa9"), 1);
}

static void test_book_key_shared(void)
{
    make_tmproot();
    unsigned char data[100 * 1024];
    for (size_t i = 0; i < sizeof data; i++)
        data[i] = (unsigned char)(i * 7 + 3);
    char p1[512], p2[512], k1[17], k2[17];
    snprintf(p1, sizeof p1, "%s/k1.bin", tmproot);
    snprintf(p2, sizeof p2, "%s/k2.bin", tmproot);
    FILE *f = fopen(p1, "wb");
    fwrite(data, 1, sizeof data, f);
    fclose(f);
    f = fopen(p2, "wb");
    fwrite(data, 1, sizeof data, f);
    fclose(f);
    CHECK_EQ_INT(kl_book_key(p1, k1), 0);
    CHECK_EQ_INT((int)strlen(k1), 16);
    CHECK_EQ_INT(kl_book_key(p2, k2), 0);
    CHECK_EQ_STR(k1, k2);
    data[100] ^= 0xff;
    f = fopen(p2, "wb");
    fwrite(data, 1, sizeof data, f);
    fclose(f);
    CHECK_EQ_INT(kl_book_key(p2, k2), 0);
    CHECK(strcmp(k1, k2) != 0);
    data[100] ^= 0xff;
    data[80000] ^= 0xff;
    f = fopen(p2, "wb");
    fwrite(data, 1, sizeof data, f);
    fclose(f);
    CHECK_EQ_INT(kl_book_key(p2, k2), 0);
    CHECK_EQ_STR(k1, k2);
    snprintf(p2, sizeof p2, "%s/missing.bin", tmproot);
    CHECK_EQ_INT(kl_book_key(p2, k2), -1);
    CHECK(kl_fnv1a64(0xcbf29ce484222325ULL, "a", 1) == 0xaf63dc4c8601ec8cULL);
    remove_tmproot();
}

static void test_meta_roundtrip(void)
{
    kl_meta_t m = {0}, o = {0};
    kl_strlcpy(m.title, "A\tB\nC", sizeof m.title);
    kl_strlcpy(m.author, "Ann", sizeof m.author);
    m.cover = 1;
    kl_field_clean(m.title);
    kl_field_clean(m.author);
    char buf[1024];
    CHECK_EQ_INT(kl_meta_format(&m, buf, sizeof buf), 0);
    CHECK_EQ_STR(buf, "v=1\ntitle=A B C\nauthor=Ann\ncover=1\n");
    CHECK_EQ_INT(kl_meta_parse(buf, &o), 0);
    CHECK_EQ_STR(o.title, "A B C");
    CHECK_EQ_STR(o.author, "Ann");
    CHECK_EQ_INT(o.cover, 1);
    CHECK_EQ_INT(kl_meta_parse("title=x\n", &o), -1);
    CHECK_EQ_INT(kl_meta_parse("v=1\nzzz=9\ntitle=T\n", &o), 0);
    CHECK_EQ_STR(o.title, "T");
    CHECK_EQ_INT(kl_meta_format(&m, buf, 8), -1);
}

static int rects_overlap(kindle_rect_t a, kindle_rect_t b)
{
    return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}

static void test_home_layout(void)
{
    kl_home_layout_t l = kl_home_layout(758, 1024);
    CHECK(l.tabs.x == 0 && l.tabs.y == 40 && l.tabs.w == 758 && l.tabs.h == 64);
    CHECK(l.search.x == 0 && l.search.y == 104 && l.search.w == 758 && l.search.h == 64);
    CHECK(l.grid.x == 0 && l.grid.y == 168 && l.grid.w == 758 && l.grid.h == 728);
    CHECK(l.pager.x == 0 && l.pager.y == 896 && l.pager.w == 758 && l.pager.h == 64);
}

static void test_grid(void)
{
    kl_home_layout_t l = kl_home_layout(758, 1024);
    int area = 0;
    for (int i = 0; i < 9; i++) {
        kindle_rect_t a = kl_grid_cell(l.grid, 3, 3, i);
        area += a.w * a.h;
        for (int j = i + 1; j < 9; j++)
            CHECK(!rects_overlap(a, kl_grid_cell(l.grid, 3, 3, j)));
        CHECK_EQ_INT(kl_grid_hit(l.grid, 3, 3, a.x + a.w / 2, a.y + a.h / 2), i);
    }
    CHECK_EQ_INT(area, l.grid.w * l.grid.h);
    CHECK_EQ_INT(kl_grid_hit(l.grid, 3, 3, 10, l.grid.y - 1), -1);
    CHECK_EQ_INT(kl_grid_hit(l.grid, 3, 3, 10, l.grid.y + l.grid.h), -1);
    kindle_rect_t c0 = kl_grid_cell(l.grid, 3, 3, 0);
    kindle_rect_t cv = kl_tile_cover(c0);
    CHECK_EQ_INT(cv.w, 150);
    CHECK_EQ_INT(cv.h, 200);
    CHECK(cv.x - c0.x >= (c0.w - 150) / 2 - 1 && cv.x - c0.x <= (c0.w - 150) / 2 + 1);
    CHECK_EQ_INT(cv.y, 176);
    kindle_rect_t tt = kl_tile_title(c0);
    CHECK(tt.y >= cv.y + cv.h);
    CHECK(tt.h >= 22);
    CHECK(tt.x >= c0.x && tt.x + tt.w <= c0.x + c0.w && tt.y + tt.h <= c0.y + c0.h);
}

static void test_tabs_paginate(void)
{
    int starts[16];
    int a[3] = {100, 100, 100};
    CHECK_EQ_INT(kl_tabs_paginate(a, 3, 758, 64, starts, 16), 1);
    CHECK_EQ_INT(starts[0], 0);
    int b[6] = {200, 200, 200, 200, 200, 200};
    int np = kl_tabs_paginate(b, 6, 758, 64, starts, 16);
    CHECK(np >= 2);
    CHECK_EQ_INT(starts[0], 0);
    CHECK_EQ_INT(starts[1], 3);
    for (int p = 0; p < np; p++) {
        int e = p + 1 < np ? starts[p + 1] : 6, used = 0;
        for (int i = starts[p]; i < e; i++)
            used += b[i];
        if (p > 0)
            used += 64;
        if (p + 1 < np)
            used += 64;
        CHECK(used <= 758);
    }
    int c[3] = {100, 900, 100};
    np = kl_tabs_paginate(c, 3, 758, 64, starts, 16);
    CHECK_EQ_INT(np, 3);
    CHECK_EQ_INT(starts[1], 1);
    CHECK_EQ_INT(starts[2], 2);
    CHECK_EQ_INT(kl_tabs_paginate(c, 0, 758, 64, starts, 16), 1);
}

static void test_typing_layout(void)
{
    kl_typing_layout_t t = kl_typing_layout(758, 1024);
    CHECK(t.kbd.x == 0 && t.kbd.y == 640 && t.kbd.w == 758 && t.kbd.h == 384);
    CHECK_EQ_INT(t.search.y, 40);
    CHECK_EQ_INT(t.strip.y, 104);
    CHECK_EQ_INT(kl_strip_rows(&t), 5);
    CHECK_EQ_INT(t.strip_pager.y + 64, 640);
    CHECK_EQ_INT(t.strip.y + t.strip.h, t.strip_pager.y);
    CHECK(t.search.h >= 60 && t.strip.h >= 60 && t.strip_pager.h >= 60 && t.kbd.h >= 60);
}

static void test_choice_dialog(void)
{
    int w = 758, h = 1024, n = 4;
    kindle_rect_t d = kl_choice_rect(w, h, n);
    for (int i = 0; i < n; i++) {
        kindle_rect_t b = kl_choice_button(w, h, n, i);
        CHECK(b.h >= 60);
        CHECK(b.x >= d.x && b.y >= d.y && b.x + b.w <= d.x + d.w && b.y + b.h <= d.y + d.h);
        CHECK_EQ_INT(kl_choice_hit(w, h, n, b.x + b.w / 2, b.y + b.h / 2), i);
    }
    CHECK_EQ_INT(kl_choice_hit(w, h, n, 2, 2), -1);
    CHECK_EQ_INT(kl_choice_hit(w, h, n, d.x + d.w / 2, d.y + 10), -2);
}

static void test_nav_labels_count(void)
{
    CHECK_EQ_INT(SCREEN_COUNT, 4);
    CHECK_EQ_INT(SCREEN_HOME, 0);
    CHECK_EQ_INT(SCREEN_GETBOOKS, 1);
    CHECK_EQ_INT(SCREEN_ORGANIZE, 2);
    CHECK_EQ_INT(SCREEN_SETTINGS, 3);
}

static int rect_eq(kindle_rect_t a, kindle_rect_t b)
{
    return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h;
}

static void test_gb_layout(void)
{
    kl_gb_layout_t g = kl_gb_layout(758, 1024);
    CHECK(rect_eq(g.search, (kindle_rect_t){0, 40, 758, 64}));
    CHECK(rect_eq(g.pager, (kindle_rect_t){0, 896, 758, 64}));
    CHECK(rect_eq(g.list, (kindle_rect_t){0, 104, 758, 792}));
    CHECK_EQ_INT(kl_gb_rows(&g), 7);
    CHECK(rect_eq(kl_gb_row(&g, 0), (kindle_rect_t){0, 104, 758, 104}));
    CHECK(rect_eq(kl_gb_row(&g, 6), (kindle_rect_t){0, 728, 758, 104}));
    CHECK(rect_eq(kl_gb_button(kl_gb_row(&g, 0)), (kindle_rect_t){542, 130, 200, 52}));
    kindle_rect_t sb = kl_gb_search_button(g.search);
    CHECK(sb.x + sb.w == 758 - 16 && sb.w == 160 && sb.h >= 60);
    CHECK(sb.y >= g.search.y && sb.y + sb.h <= g.search.y + g.search.h);
    /* the button's centre (the loop test's gb_btn) */
    for (int i = 0; i < 7; i++) {
        kindle_rect_t b = kl_gb_button(kl_gb_row(&g, i));
        CHECK_EQ_INT(b.x + b.w / 2, 642);
        CHECK_EQ_INT(b.y + b.h / 2, 156 + 104 * i);
    }
}

static void test_set_main_layout(void)
{
    CHECK(rect_eq(kl_set_main_row(758, 1024, 0), (kindle_rect_t){0, 104, 758, 80}));
    CHECK(rect_eq(kl_set_main_row(758, 1024, 5), (kindle_rect_t){0, 504, 758, 80}));
    kindle_rect_t b0 = kl_set_main_button(758, 1024, 0), b1 = kl_set_main_button(758, 1024, 1);
    CHECK(b0.y == 888 && b0.h == 64 && b0.x == 16 && b1.x + b1.w == 742 && b0.x + b0.w < b1.x);
    CHECK_EQ_INT(kl_set_main_hit(758, 1024, 379, 144), 0);
    CHECK_EQ_INT(kl_set_main_hit(758, 1024, 379, 544), 5);
    CHECK_EQ_INT(kl_set_main_hit(758, 1024, 100, 920), 6);
    CHECK_EQ_INT(kl_set_main_hit(758, 1024, 600, 920), 7);
    CHECK_EQ_INT(kl_set_main_hit(758, 1024, 379, 700), -1);
    CHECK_EQ_INT(kl_set_main_hit(758, 1024, 379, 80), -1); /* header */
    CHECK_EQ_INT(kl_set_main_hit(758, 1024, 379, 990), -1); /* nav bar */
}

static void test_steppers(void)
{
    kindle_rect_t r = {0, 104, 758, 80};
    CHECK(rect_eq(kl_step_plus(r), (kindle_rect_t){670, 112, 72, 64}));
    CHECK(rect_eq(kl_step_minus(r), (kindle_rect_t){586, 112, 72, 64}));
}

static void test_swipe_dir(void)
{
    kindle_event_t ev;
    memset(&ev, 0, sizeof ev);
    ev.type = KINDLE_EVENT_SWIPE;
    ev.swipe.dir = KINDLE_SWIPE_LEFT;
    CHECK_EQ_INT(kl_swipe_dir(&ev), 1);
    ev.swipe.dir = KINDLE_SWIPE_RIGHT;
    CHECK_EQ_INT(kl_swipe_dir(&ev), -1);
    ev.swipe.dir = KINDLE_SWIPE_UP;
    CHECK_EQ_INT(kl_swipe_dir(&ev), 0);
    ev.swipe.dir = KINDLE_SWIPE_DOWN;
    CHECK_EQ_INT(kl_swipe_dir(&ev), 0);
    ev.type = KINDLE_EVENT_TAP;
    ev.tap.x = ev.tap.y = 10;
    CHECK_EQ_INT(kl_swipe_dir(&ev), 0);
}

int main(void)
{
    printf("test_launcher\n");
    RUN(test_strlcpy);
    RUN(test_strcasecmp);
    RUN(test_human_size);
    RUN(test_uptime);
    RUN(test_pagination);
    RUN(test_formats);
    RUN(test_status_parse);
    RUN(test_wireless);
    RUN(test_conf);
    RUN(test_sleep_cycle);
    RUN(test_files);
    RUN(test_library_scan);
    RUN(test_library_limit);
    RUN(test_shelf_of);
    RUN(test_book_display);
    RUN(test_library_natural_sort);
    RUN(test_book_cmp_order);
    RUN(test_book_read_at);
    RUN(test_library_shelves_scan);
    RUN(test_library_filter);
    RUN(test_nav_hit);
    RUN(test_home_layout);
    RUN(test_grid);
    RUN(test_tabs_paginate);
    RUN(test_typing_layout);
    RUN(test_choice_dialog);
    RUN(test_nav_labels_count);
    RUN(test_list_layout);
    RUN(test_split_dialog);
    RUN(test_paths_env);
    RUN(test_natcmp);
    RUN(test_icontains);
    RUN(test_book_key_shared);
    RUN(test_meta_roundtrip);
    RUN(test_gb_layout);
    RUN(test_set_main_layout);
    RUN(test_steppers);
    RUN(test_swipe_dir);
    return TEST_SUMMARY("test_launcher");
}
