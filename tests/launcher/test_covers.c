/* Host tests: covers.c (background cover scheduler) with a fake helper. */
#define _GNU_SOURCE
#include "covers.h"
#include "library.h"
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
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static char T[PATH_MAX];      /* temp dir: helper script, mode, log, key files */
static char ROOT[PATH_MAX];   /* storage root of the current test */
static char HELPER[PATH_MAX];
static long long now = 1000;  /* fake clock */

static void put(const char *path, const char *text)
{
    FILE *f = fopen(path, "w");
    if (!f) {
        perror(path);
        exit(1);
    }
    fputs(text, f);
    fclose(f);
}

static void pathf(char *out, const char *fmt, const char *a)
{
    snprintf(out, PATH_MAX, fmt, ROOT, a);
}

static int exists(const char *path)
{
    struct stat st;
    return lstat(path, &st) == 0;
}

static void mode(const char *m)
{
    char p[PATH_MAX];
    snprintf(p, sizeof p, "%s/mode", T);
    put(p, m);
}

static int helper_runs(void)
{
    char p[PATH_MAX];
    snprintf(p, sizeof p, "%s/log", T);
    FILE *f = fopen(p, "r");
    if (!f)
        return 0;
    int n = 0, ch;
    while ((ch = fgetc(f)) != EOF)
        n += ch == '\n';
    fclose(f);
    return n;
}

/* Book file at <root>/<rel> with text; prepares $T/key.<basename> for the
 * fake helper, optional title override in $T/title.<basename>. */
static void book(const char *rel, const char *text)
{
    char p[PATH_MAX], d[PATH_MAX];
    pathf(p, "%s/%s", rel);
    kl_strlcpy(d, p, sizeof d);
    for (char *s = d + strlen(ROOT) + 1; (s = strchr(s, '/')) != NULL; s++) {
        *s = '\0';
        mkdir(d, 0755);
        *s = '/';
    }
    put(p, text);
    char key[17], kf[PATH_MAX];
    if (kl_book_key(p, key) == 0) {
        snprintf(kf, sizeof kf, "%s/key.%s", T, strrchr(p, '/') + 1);
        put(kf, key);
    }
}

static void title_for(const char *base, const char *title)
{
    char p[PATH_MAX];
    snprintf(p, sizeof p, "%s/title.%s", T, base);
    put(p, title);
}

static int rmf(const char *p, const struct stat *s, int t, struct FTW *f)
{
    (void)s;
    (void)t;
    (void)f;
    return remove(p);
}

/* Fresh storage root (with kindling/ when with_kindling), empty log. */
static void storage(int with_kindling)
{
    static int seq;
    if (ROOT[0])
        nftw(ROOT, rmf, 16, FTW_DEPTH | FTW_PHYS);
    snprintf(ROOT, sizeof ROOT, "%s/root%d", T, ++seq);
    mkdir(ROOT, 0755);
    char p[PATH_MAX];
    pathf(p, "%s/%s", "documents");
    mkdir(p, 0755);
    if (with_kindling) {
        pathf(p, "%s/%s", "kindling");
        mkdir(p, 0755);
    }
    snprintf(p, sizeof p, "%s/log", T);
    unlink(p);
    mode("ok");
}

static kl_book_t *bk(kl_booklist_t *l, const char *rel)
{
    char p[PATH_MAX];
    pathf(p, "%s/%s", rel);
    int i = kl_library_find(l, p);
    return i < 0 ? NULL : &l->v[i];
}

/* Tick (fake clock +10 ms, real 5 ms sleeps) until idle, plus one idle tick.
 * Returns the OR of all results. */
static int run_idle(kl_covers_t *c)
{
    int r = 0;
    for (int i = 0; i < 2000 && covers_busy(c); i++) {
        now += 10;
        r |= covers_tick(c, now);
        if (covers_busy(c))
            usleep(5000);
    }
    CHECK(!covers_busy(c));
    now += 10;
    r |= covers_tick(c, now);
    return r;
}

static void open_lib(kl_covers_t *c, kl_booklist_t *l)
{
    kl_library_scan(ROOT, l);
    covers_init(c, ROOT, HELPER, 1);
    covers_attach(c, l);
}

/* ---- tests -------------------------------------------------------------- */

static void test_attach_queues_new_books(void)
{
    storage(1);
    book("documents/a.epub", "alpha book contents");
    book("documents/b.mobi", "bravo book contents");
    kl_booklist_t l = {0};
    kl_covers_t c;
    open_lib(&c, &l);
    char d[PATH_MAX];
    pathf(d, "%s/%s", "kindling/covers");
    CHECK(strcmp(c.dir, d) == 0);
    CHECK_EQ_INT(c.nq, 2);
    CHECK_EQ_INT(l.n, 2);
    for (int i = 0; i < l.n; i++)
        CHECK_EQ_INT(l.v[i].cover, KL_COVER_UNKNOWN);
    CHECK(covers_busy(&c));
    int r = run_idle(&c);
    CHECK(r & KL_COVERS_TILES);
    kl_book_t *a = bk(&l, "documents/a.epub"), *b = bk(&l, "documents/b.mobi");
    CHECK(a && b);
    if (a && b) {
        CHECK_EQ_INT(a->cover, KL_COVER_READY);
        CHECK(a->title && strcmp(a->title, "T-a.epub") == 0);
        CHECK(a->cover_dirty);
        CHECK_EQ_INT(strlen(b->key), 16);
        CHECK_EQ_INT(b->cover, KL_COVER_NONE);
        char pgm[PATH_MAX];
        CHECK_EQ_INT(covers_pgm_path(&c, a->key, pgm, sizeof pgm), 0);
        CHECK(exists(pgm));
        CHECK_EQ_INT(covers_pgm_path(&c, "not-a-key", pgm, sizeof pgm), -1);
    }
    CHECK_EQ_INT(helper_runs(), 1);
    covers_free(&c);
    char idx[PATH_MAX];
    pathf(idx, "%s/%s", "kindling/covers/index");
    CHECK(exists(idx));
    kl_library_free(&l);
}

/* Continues on test_attach_queues_new_books' storage. */
static void test_index_skips_work(void)
{
    kl_booklist_t l = {0};
    kl_covers_t c;
    open_lib(&c, &l);
    CHECK_EQ_INT(c.nq, 0);
    CHECK(!covers_busy(&c));
    kl_book_t *a = bk(&l, "documents/a.epub"), *b = bk(&l, "documents/b.mobi");
    CHECK(a && b);
    if (a && b) {
        CHECK_EQ_INT(a->cover, KL_COVER_READY);
        CHECK(a->title && strcmp(a->title, "T-a.epub") == 0);
        CHECK_EQ_INT(strlen(a->key), 16);
        CHECK_EQ_INT(b->cover, KL_COVER_NONE);
        CHECK_EQ_INT(strlen(b->key), 16);
    }
    run_idle(&c);
    CHECK_EQ_INT(helper_runs(), 1);
    covers_free(&c);
    kl_library_free(&l);
}

static void test_existing_meta_no_helper(void)
{
    book("documents/S/a2.epub", "alpha book contents");
    kl_booklist_t l = {0};
    kl_covers_t c;
    open_lib(&c, &l);
    CHECK_EQ_INT(c.nq, 1);
    run_idle(&c);
    kl_book_t *a2 = bk(&l, "documents/S/a2.epub"), *a = bk(&l, "documents/a.epub");
    CHECK(a2 && a);
    if (a2 && a) {
        CHECK_EQ_INT(a2->cover, KL_COVER_READY);
        CHECK(strcmp(a2->key, a->key) == 0);
        CHECK(a2->title && strcmp(a2->title, "T-a.epub") == 0);
    }
    CHECK_EQ_INT(helper_runs(), 1);
    CHECK(kl_cindex_find(&c.idx, "documents/S/a2.epub") != NULL);
    covers_free(&c);
    kl_library_free(&l);
}

static void test_changed_file_rekeyed(void)
{
    kl_booklist_t l = {0};
    kl_covers_t c;
    kl_library_scan(ROOT, &l);
    char old[17] = "";
    covers_init(&c, ROOT, HELPER, 1);
    covers_attach(&c, &l);
    kl_book_t *a = bk(&l, "documents/a.epub");
    CHECK(a != NULL);
    if (a)
        kl_strlcpy(old, a->key, sizeof old);
    covers_free(&c);

    book("documents/a.epub", "alpha book contents, second edition");
    kl_library_scan(ROOT, &l);
    covers_init(&c, ROOT, HELPER, 1);
    covers_attach(&c, &l);
    CHECK_EQ_INT(c.nq, 1);
    run_idle(&c);
    a = bk(&l, "documents/a.epub");
    CHECK(a != NULL);
    if (a) {
        CHECK_EQ_INT(strlen(a->key), 16);
        CHECK(strcmp(a->key, old) != 0);
        CHECK_EQ_INT(a->cover, KL_COVER_READY);
        const kl_cidx_entry_t *e = kl_cindex_find(&c.idx, "documents/a.epub");
        CHECK(e && strcmp(e->key, a->key) == 0);
    }
    CHECK_EQ_INT(helper_runs(), 2);
    covers_free(&c);
    kl_library_free(&l);
}

static void test_helper_timeout_killed(void)
{
    storage(1);
    book("documents/h.epub", "hanging book");
    mode("hang");
    kl_booklist_t l = {0};
    kl_covers_t c;
    open_lib(&c, &l);
    now += 10;
    covers_tick(&c, now);
    pid_t pid = c.pid;
    CHECK(pid > 0);
    CHECK_EQ_INT(c.started_ms, now);
    usleep(50000);
    covers_tick(&c, now + KL_COVER_TIMEOUT_MS - 1);
    CHECK_EQ_INT(c.pid, pid); /* not yet */
    now = c.started_ms + KL_COVER_TIMEOUT_MS + 1;
    int r = covers_tick(&c, now);
    CHECK(r & KL_COVERS_TILES);
    CHECK_EQ_INT(c.pid, 0);
    CHECK(pid > 0 && kill(pid, 0) == -1);
    kl_book_t *h = bk(&l, "documents/h.epub");
    CHECK(h && h->cover == KL_COVER_NONE);
    const kl_cidx_entry_t *e = kl_cindex_find(&c.idx, "documents/h.epub");
    CHECK(e && e->state == 'n');
    covers_free(&c);
    kl_library_free(&l);
}

static void test_helper_crash_marks_none(void)
{
    storage(1);
    book("documents/c.epub", "crashing book");
    mode("crash");
    kl_booklist_t l = {0};
    kl_covers_t c;
    open_lib(&c, &l);
    run_idle(&c);
    kl_book_t *b = bk(&l, "documents/c.epub");
    CHECK(b && b->cover == KL_COVER_NONE);
    const kl_cidx_entry_t *e = kl_cindex_find(&c.idx, "documents/c.epub");
    CHECK(e && e->state == 'n');
    CHECK_EQ_INT(helper_runs(), 1);
    covers_free(&c);

    book("documents/n.epub", "book without meta");
    mode("nometa");
    open_lib(&c, &l);
    CHECK_EQ_INT(c.nq, 1); /* c.epub is not retried */
    run_idle(&c);
    b = bk(&l, "documents/n.epub");
    CHECK(b && b->cover == KL_COVER_NONE);
    e = kl_cindex_find(&c.idx, "documents/n.epub");
    CHECK(e && e->state == 'n');
    CHECK_EQ_INT(helper_runs(), 2);
    covers_free(&c);
    kl_library_free(&l);
}

static long long mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void test_pause_requeues(void)
{
    storage(1);
    book("documents/p.epub", "paused book");
    mode("hang");
    kl_booklist_t l = {0};
    kl_covers_t c;
    open_lib(&c, &l);
    now += 10;
    covers_tick(&c, now);
    pid_t pid = c.pid;
    CHECK(pid > 0);
    CHECK_EQ_INT(c.nq, 0);
    usleep(50000);
    long long t0 = mono_ms();
    covers_pause(&c);
    CHECK(mono_ms() - t0 < 1500);
    CHECK_EQ_INT(c.pid, 0);
    CHECK(pid > 0 && kill(pid, 0) == -1);
    char p[PATH_MAX];
    pathf(p, "%s/%s", "documents/p.epub");
    CHECK_EQ_INT(c.nq, 1);
    CHECK(c.nq > 0 && strcmp(c.queue[0], p) == 0);
    CHECK(!covers_busy(&c));
    now += 10;
    covers_tick(&c, now); /* paused: no helper started */
    CHECK_EQ_INT(c.pid, 0);
    kl_book_t *b = bk(&l, "documents/p.epub");
    CHECK(b && b->cover != KL_COVER_NONE && b->cover != KL_COVER_READY);
    CHECK(kl_cindex_find(&c.idx, "documents/p.epub") == NULL);
    covers_resume(&c);
    CHECK(covers_busy(&c));
    covers_free(&c);
    kl_library_free(&l);
}

static void test_forget_keeps_shared_key(void)
{
    storage(1);
    book("documents/A/x.epub", "shared content");
    book("documents/B/x.epub", "shared content");
    kl_booklist_t l = {0};
    kl_covers_t c;
    open_lib(&c, &l);
    run_idle(&c);
    kl_book_t *x1 = bk(&l, "documents/A/x.epub"), *x2 = bk(&l, "documents/B/x.epub");
    CHECK(x1 && x2);
    if (!x1 || !x2)
        return;
    CHECK_EQ_INT(x1->cover, KL_COVER_READY);
    CHECK_EQ_INT(x2->cover, KL_COVER_READY);
    CHECK(strcmp(x1->key, x2->key) == 0);
    char key[17], pgm[PATH_MAX], meta[PATH_MAX], pos[PATH_MAX], pages[PATH_MAX], d[PATH_MAX];
    kl_strlcpy(key, x1->key, sizeof key);
    snprintf(pgm, sizeof pgm, "%s/kindling/covers/%s.pgm", ROOT, key);
    snprintf(meta, sizeof meta, "%s/kindling/covers/%s.meta", ROOT, key);
    snprintf(d, sizeof d, "%s/kindling/reader", ROOT);
    mkdir(d, 0755);
    snprintf(pos, sizeof pos, "%s/%s.pos", d, key);
    snprintf(pages, sizeof pages, "%s/%s.pages", d, key);
    put(pos, "12\n");
    put(pages, "300\n");
    char p1[PATH_MAX];
    pathf(p1, "%s/%s", "documents/A/x.epub");
    CHECK_EQ_INT(covers_forget(&c, p1), 0);
    CHECK(exists(pgm) && exists(meta) && exists(pos) && exists(pages));
    CHECK(kl_cindex_find(&c.idx, "documents/A/x.epub") == NULL);
    CHECK(kl_cindex_find(&c.idx, "documents/B/x.epub") != NULL);

    unlink(p1);
    kl_library_scan(ROOT, &l);
    covers_attach(&c, &l);
    CHECK_EQ_INT(l.n, 1);
    char p2[PATH_MAX];
    pathf(p2, "%s/%s", "documents/B/x.epub");
    CHECK_EQ_INT(covers_forget(&c, p2), 0);
    CHECK(!exists(pgm) && !exists(meta) && !exists(pos) && !exists(pages));
    CHECK(kl_cindex_find(&c.idx, "documents/B/x.epub") == NULL);
    CHECK(exists(d)); /* only the files go */
    unlink(p2);

    /* A book whose key is not computed yet. */
    book("documents/new.epub", "brand new book");
    kl_library_scan(ROOT, &l);
    covers_attach(&c, &l);
    kl_book_t *nb = bk(&l, "documents/new.epub");
    CHECK(nb && nb->key[0] == '\0');
    char nkey[17] = "", np[PATH_MAX];
    pathf(np, "%s/%s", "documents/new.epub");
    CHECK_EQ_INT(kl_book_key(np, nkey), 0);
    snprintf(pos, sizeof pos, "%s/%s.pos", d, nkey);
    put(pos, "3\n");
    CHECK_EQ_INT(covers_forget(&c, np), 0);
    CHECK(!exists(pos));
    CHECK_EQ_INT(c.nq, 0);
    CHECK_EQ_INT(covers_forget(&c, "/nonexistent/book.epub"), -1);
    covers_free(&c);
    kl_library_free(&l);
}

static void test_prune_skipped_when_truncated(void)
{
    storage(1);
    book("documents/k.epub", "kept book");
    kl_booklist_t l = {0};
    kl_covers_t c;
    kl_library_scan(ROOT, &l);
    covers_init(&c, ROOT, HELPER, 1);
    char stray[PATH_MAX], other[PATH_MAX], idx[PATH_MAX];
    snprintf(stray, sizeof stray, "%s/deadbeefdeadbeef.pgm", c.dir);
    snprintf(other, sizeof other, "%s/README", c.dir);
    snprintf(idx, sizeof idx, "%s/index", c.dir);
    put(stray, "x");
    put(other, "not a cache file");
    CHECK_EQ_INT(kl_cindex_put(&c.idx, "documents/gone.epub", 5, 6, "deadbeefdeadbeef", 'c', "Gone", NULL), 0);
    l.truncated = 1;
    covers_attach(&c, &l);
    run_idle(&c);
    CHECK(exists(stray));
    CHECK(kl_cindex_find(&c.idx, "documents/gone.epub") != NULL);
    kl_book_t *k = bk(&l, "documents/k.epub");
    CHECK(k && k->cover == KL_COVER_READY);

    l.truncated = 0;
    covers_attach(&c, &l);
    run_idle(&c);
    CHECK(!exists(stray));
    CHECK(kl_cindex_find(&c.idx, "documents/gone.epub") == NULL);
    CHECK(kl_cindex_find(&c.idx, "documents/k.epub") != NULL);
    k = bk(&l, "documents/k.epub");
    char pgm[PATH_MAX];
    CHECK(k && covers_pgm_path(&c, k->key, pgm, sizeof pgm) == 0 && exists(pgm));
    CHECK(exists(other));
    CHECK(exists(idx));
    covers_free(&c);
    kl_library_free(&l);
}

static void test_no_kindling_dir_no_cache(void)
{
    storage(0);
    book("documents/a.epub", "a book");
    book("b.pdf", "another book");
    kl_booklist_t l = {0};
    kl_covers_t c;
    open_lib(&c, &l);
    CHECK(c.dir[0] == '\0');
    CHECK_EQ_INT(l.n, 2);
    for (int i = 0; i < l.n; i++)
        CHECK_EQ_INT(l.v[i].cover, KL_COVER_NONE);
    CHECK_EQ_INT(c.nq, 0);
    CHECK(!covers_busy(&c));
    for (int i = 0; i < 5; i++) {
        now += 20000;
        covers_tick(&c, now);
    }
    char pgm[PATH_MAX];
    CHECK_EQ_INT(covers_pgm_path(&c, "0123456789abcdef", pgm, sizeof pgm), -1);
    covers_free(&c);
    char k[PATH_MAX];
    pathf(k, "%s/%s", "kindling");
    CHECK(!exists(k));
    CHECK_EQ_INT(helper_runs(), 0);
    kl_library_free(&l);
}

static void test_prefer_and_resort(void)
{
    storage(1);
    book("documents/x1.epub", "first");
    book("documents/x2.epub", "second");
    book("documents/x3.epub", "third");
    title_for("x1.epub", "Zeta");
    title_for("x2.epub", "Alpha");
    title_for("x3.epub", "Mid");
    kl_booklist_t l = {0};
    kl_covers_t c;
    open_lib(&c, &l);
    CHECK_EQ_INT(c.nq, 3);
    char p2[PATH_MAX], p3[PATH_MAX];
    pathf(p2, "%s/%s", "documents/x2.epub");
    pathf(p3, "%s/%s", "documents/x3.epub");
    CHECK(strcmp(c.queue[0], p2) != 0);
    covers_prefer(&c, p2);
    CHECK(strcmp(c.queue[0], p2) == 0);
    covers_prefer(&c, p3);
    CHECK(strcmp(c.queue[0], p3) == 0 && strcmp(c.queue[1], p2) == 0);
    CHECK_EQ_INT(c.nq, 3);

    int resorted = 0, early = 0;
    for (int i = 0; i < 2000 && covers_busy(&c); i++) {
        now += 10;
        int r = covers_tick(&c, now);
        if (r & KL_COVERS_RESORTED) {
            resorted++;
            if (c.nq != 0 || c.pid != 0)
                early++;
        }
        usleep(5000);
    }
    CHECK_EQ_INT(resorted, 1);
    CHECK_EQ_INT(early, 0);
    CHECK_EQ_INT(l.n, 3);
    if (l.n == 3) {
        CHECK(l.v[0].title && strcmp(l.v[0].title, "Alpha") == 0);
        CHECK(l.v[1].title && strcmp(l.v[1].title, "Mid") == 0);
        CHECK(l.v[2].title && strcmp(l.v[2].title, "Zeta") == 0);
    }
    /* x3 ran first, then x2, then x1. */
    char lp[PATH_MAX], buf[4096];
    snprintf(lp, sizeof lp, "%s/log", T);
    kl_read_file(lp, buf, sizeof buf);
    char *s3 = strstr(buf, "x3.epub"), *s2 = strstr(buf, "x2.epub"), *s1 = strstr(buf, "x1.epub");
    CHECK(s1 && s2 && s3 && s3 < s2 && s2 < s1);
    covers_free(&c);
    kl_library_free(&l);
}

/* Review fix: forget keys other unkeyed copies; those must still resolve. */
static void test_forget_unkeyed_copies_resolve(void)
{
    storage(1);
    book("documents/m1.mobi", "same mobi");
    book("documents/m2.mobi", "same mobi");
    kl_booklist_t l = {0};
    kl_covers_t c;
    open_lib(&c, &l);
    CHECK_EQ_INT(c.nq, 2);
    char p1[PATH_MAX];
    pathf(p1, "%s/%s", "documents/m1.mobi");
    CHECK_EQ_INT(covers_forget(&c, p1), 0);
    kl_book_t *m2 = bk(&l, "documents/m2.mobi");
    CHECK(m2 && m2->key[0]); /* keyed by forget */
    run_idle(&c);
    CHECK(m2 && m2->cover == KL_COVER_NONE);
    CHECK(kl_cindex_find(&c.idx, "documents/m2.mobi") != NULL);
    covers_free(&c);

    /* Reader format whose <key>.meta exists: no helper for the other copy. */
    storage(1);
    book("documents/e1.epub", "same epub");
    open_lib(&c, &l);
    run_idle(&c);
    CHECK_EQ_INT(helper_runs(), 1);
    book("documents/e2.epub", "same epub");
    book("documents/e3.epub", "same epub");
    kl_library_scan(ROOT, &l);
    covers_attach(&c, &l);
    CHECK_EQ_INT(c.nq, 2);
    char p2[PATH_MAX];
    pathf(p2, "%s/%s", "documents/e2.epub");
    CHECK_EQ_INT(covers_forget(&c, p2), 0);
    run_idle(&c);
    kl_book_t *e3 = bk(&l, "documents/e3.epub");
    CHECK(e3 && e3->cover == KL_COVER_READY);
    CHECK_EQ_INT(helper_runs(), 1);
    covers_free(&c);
    kl_library_free(&l);
}

/* Review fix: with a truncated list, forget keeps reading positions. */
static void test_forget_truncated_keeps_positions(void)
{
    storage(1);
    book("documents/t.epub", "truncated list book");
    kl_booklist_t l = {0};
    kl_covers_t c;
    open_lib(&c, &l);
    run_idle(&c);
    kl_book_t *t = bk(&l, "documents/t.epub");
    CHECK(t && t->cover == KL_COVER_READY);
    if (!t)
        return;
    char key[17], d[PATH_MAX], pos[PATH_MAX], pages[PATH_MAX], pgm[PATH_MAX];
    kl_strlcpy(key, t->key, sizeof key);
    snprintf(d, sizeof d, "%s/kindling/reader", ROOT);
    mkdir(d, 0755);
    snprintf(pos, sizeof pos, "%s/%s.pos", d, key);
    snprintf(pages, sizeof pages, "%s/%s.pages", d, key);
    put(pos, "1\n");
    put(pages, "2\n");
    covers_pgm_path(&c, key, pgm, sizeof pgm);
    l.truncated = 1;
    char p[PATH_MAX];
    pathf(p, "%s/%s", "documents/t.epub");
    CHECK_EQ_INT(covers_forget(&c, p), 0);
    CHECK(exists(pos) && exists(pages));
    CHECK(!exists(pgm));
    covers_free(&c);
    kl_library_free(&l);
}

/* Review fix: with hold_sort set (a dialog waits, an Organize shelf view is
 * shown) the list is never re-sorted; the re-sort stays pending (but is no
 * reason to tick: not busy) and happens on the first tick without it. */
static void test_resort_held(void)
{
    storage(1);
    book("documents/h1.epub", "held one");
    book("documents/h2.epub", "held two");
    title_for("h1.epub", "Zulu");
    title_for("h2.epub", "Alpha");
    kl_booklist_t l = {0};
    kl_covers_t c;
    open_lib(&c, &l);
    c.hold_sort = 1;
    int r = 0;
    for (int i = 0; i < 2000 && (c.nq > 0 || c.pid > 0 || c.reap > 0); i++) {
        now += 10;
        r |= covers_tick(&c, now);
        usleep(5000);
    }
    now += 10;
    r |= covers_tick(&c, now);
    CHECK(!(r & KL_COVERS_RESORTED));
    CHECK(c.titles_changed);
    CHECK(!covers_busy(&c));
    CHECK(l.n == 2 && strstr(l.v[0].path, "h1.epub")); /* still in file-name order */
    c.hold_sort = 0;
    CHECK(covers_busy(&c));
    now += 10;
    CHECK(covers_tick(&c, now) & KL_COVERS_RESORTED);
    CHECK(!covers_busy(&c));
    CHECK(l.n == 2 && l.v[0].title && strcmp(l.v[0].title, "Alpha") == 0);
    covers_free(&c);
    kl_library_free(&l);
}

static void age(const char *rel, long t)
{
    char p[PATH_MAX];
    pathf(p, "%s/%s", rel);
    struct timeval tv[2] = {{t, 0}, {t, 0}};
    CHECK_EQ_INT(utimes(p, tv), 0);
}

/* <root>/kindling/reader/<key of rel>.pos with mtime t. */
static void read_pos(const char *rel, long t)
{
    char p[PATH_MAX], key[17], f[PATH_MAX];
    pathf(p, "%s/%s", rel);
    CHECK_EQ_INT(kl_book_key(p, key), 0);
    pathf(f, "%s/%s", "kindling/reader");
    mkdir(f, 0755);
    snprintf(f, sizeof f, "%s/kindling/reader/%s.pos", ROOT, key);
    put(f, "CHAPTER=0\n");
    struct timeval tv[2] = {{t, 0}, {t, 0}};
    CHECK_EQ_INT(utimes(f, tv), 0);
}

/* Read books first (by .pos time), then newest files: a book keyed only by
 * the scheduler finds its .pos then (re-sort pending, held like a title
 * change); an indexed one at attach; covers_opened's key at the next attach. */
static void test_recency_sort(void)
{
    storage(1);
    book("documents/old.epub", "old book");
    book("documents/new.epub", "new book");
    book("documents/read.epub", "read book");
    age("documents/old.epub", 1000);
    age("documents/new.epub", 3000);
    age("documents/read.epub", 2000);
    read_pos("documents/read.epub", 5000);
    kl_booklist_t l = {0};
    kl_covers_t c;
    open_lib(&c, &l); /* nothing indexed yet: no keys, file order */
    CHECK(l.n == 3 && strstr(l.v[0].path, "new.epub") && strstr(l.v[2].path, "old.epub"));
    CHECK(run_idle(&c) & KL_COVERS_RESORTED);
    CHECK(l.n == 3 && strstr(l.v[0].path, "read.epub") && l.v[0].read_at == 5000);
    CHECK(l.n == 3 && strstr(l.v[1].path, "new.epub") && strstr(l.v[2].path, "old.epub"));

    /* indexed now: the attach after a rescan sorts at once */
    read_pos("documents/old.epub", 6000);
    kl_library_scan(ROOT, &l);
    covers_attach(&c, &l);
    CHECK(l.n == 3 && strstr(l.v[0].path, "old.epub") && strstr(l.v[1].path, "read.epub"));

    /* a new book read before the scheduler keyed it */
    book("documents/fresh.epub", "fresh book");
    age("documents/fresh.epub", 2500);
    char fp[PATH_MAX], key[17];
    pathf(fp, "%s/%s", "documents/fresh.epub");
    CHECK_EQ_INT(kl_book_key(fp, key), 0);
    covers_opened(&c, fp, key);
    read_pos("documents/fresh.epub", 7000);
    kl_library_scan(ROOT, &l);
    covers_attach(&c, &l);
    CHECK(l.n == 4 && strstr(l.v[0].path, "fresh.epub") && l.v[0].read_at == 7000);
    run_idle(&c);
    CHECK(l.n == 4 && strstr(l.v[0].path, "fresh.epub"));

    /* a "<stem>.sdr" folder (a leftover sidecar) is no reading record */
    char d[PATH_MAX], f[PATH_MAX];
    pathf(d, "%s/%s", "documents/new.sdr");
    mkdir(d, 0755);
    snprintf(f, sizeof f, "%s/metadata.epub.lua", d);
    put(f, "return {}\n");
    age("documents/new.sdr/metadata.epub.lua", 8000);
    age("documents/new.sdr", 100); /* older than the file inside */
    kl_library_scan(ROOT, &l);
    covers_attach(&c, &l);
    CHECK(l.n == 4 && strstr(l.v[0].path, "fresh.epub"));
    for (int i = 0; i < l.n; i++)
        if (strstr(l.v[i].path, "new.epub"))
            CHECK(l.v[i].read_at == 0);
    covers_free(&c);
    kl_library_free(&l);
}

/* Review fix: key first, delete, then forget by key (Organize's order). A copy
 * deleted earlier in the same batch (still listed) doesn't keep the files. */
static void test_forget_key_after_delete(void)
{
    storage(1);
    book("documents/A/d.epub", "batch content");
    book("documents/B/d.epub", "batch content");
    kl_booklist_t l = {0};
    kl_covers_t c;
    open_lib(&c, &l);
    run_idle(&c);
    char pa[PATH_MAX], pb[PATH_MAX], ka[17], kb[17], pgm[PATH_MAX], d[PATH_MAX], pos[PATH_MAX];
    pathf(pa, "%s/%s", "documents/A/d.epub");
    pathf(pb, "%s/%s", "documents/B/d.epub");
    CHECK_EQ_INT(covers_key_of(&c, pa, ka), 0);
    CHECK_EQ_INT(covers_key_of(&c, pb, kb), 0);
    CHECK(strcmp(ka, kb) == 0);
    covers_pgm_path(&c, ka, pgm, sizeof pgm);
    snprintf(d, sizeof d, "%s/kindling/reader", ROOT);
    mkdir(d, 0755);
    snprintf(pos, sizeof pos, "%s/%s.pos", d, ka);
    put(pos, "7\n");
    CHECK(exists(pgm));
    unlink(pa);
    CHECK_EQ_INT(covers_forget_key(&c, pa, ka), 0);
    CHECK(exists(pgm) && exists(pos)); /* B still exists */
    unlink(pb);
    CHECK_EQ_INT(covers_forget_key(&c, pb, kb), 0); /* A still listed, but gone */
    CHECK(!exists(pgm) && !exists(pos));
    CHECK_EQ_INT(covers_forget_key(&c, pb, "not-a-key"), -1);
    covers_free(&c);
    kl_library_free(&l);
}

/* Review fix: an index 'c' entry whose .pgm is gone is made again. */
static void test_missing_pgm_requeued(void)
{
    storage(1);
    book("documents/g.epub", "gone cover");
    kl_booklist_t l = {0};
    kl_covers_t c;
    open_lib(&c, &l);
    run_idle(&c);
    kl_book_t *g = bk(&l, "documents/g.epub");
    char pgm[PATH_MAX];
    CHECK(g && covers_pgm_path(&c, g->key, pgm, sizeof pgm) == 0 && exists(pgm));
    covers_free(&c);
    unlink(pgm);
    open_lib(&c, &l);
    CHECK_EQ_INT(c.nq, 1);
    g = bk(&l, "documents/g.epub");
    CHECK(g && g->cover != KL_COVER_READY);
    run_idle(&c);
    CHECK(g && g->cover == KL_COVER_READY);
    CHECK(exists(pgm));
    CHECK_EQ_INT(helper_runs(), 2);
    covers_free(&c);
    kl_library_free(&l);
}

/* Final review: covers_attach sorts the list, so a re-sort pending from before
 * the rescan is done (no extra RESORTED + full redraw after it). */
static void test_attach_clears_resort(void)
{
    storage(1);
    book("documents/r1.epub", "resort one");
    kl_booklist_t l = {0};
    kl_covers_t c;
    open_lib(&c, &l);
    run_idle(&c);
    c.titles_changed = 1;
    kl_library_scan(ROOT, &l);
    covers_attach(&c, &l);
    CHECK(!c.titles_changed);
    CHECK(!(run_idle(&c) & KL_COVERS_RESORTED));
    covers_free(&c);
    kl_library_free(&l);
}

static ino_t ino_of(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 ? st.st_ino : 0;
}

/* Final review: forgetting books (a batch delete) doesn't rewrite + fsync the
 * index once per book: it is marked dirty and saved by the next idle tick. */
static void test_forget_defers_save(void)
{
    storage(1);
    book("documents/f1.epub", "forget one");
    book("documents/f2.epub", "forget two");
    kl_booklist_t l = {0};
    kl_covers_t c;
    open_lib(&c, &l);
    run_idle(&c);
    char idx[PATH_MAX], p1[PATH_MAX], p2[PATH_MAX], k1[17], k2[17];
    snprintf(idx, sizeof idx, "%s/kindling/covers/index", ROOT);
    pathf(p1, "%s/%s", "documents/f1.epub");
    pathf(p2, "%s/%s", "documents/f2.epub");
    ino_t before = ino_of(idx);
    CHECK(before != 0);
    CHECK_EQ_INT(covers_key_of(&c, p1, k1), 0);
    CHECK_EQ_INT(covers_key_of(&c, p2, k2), 0);
    unlink(p1);
    unlink(p2);
    CHECK_EQ_INT(covers_forget_key(&c, p1, k1), 0);
    CHECK_EQ_INT(covers_forget_key(&c, p2, k2), 0);
    CHECK(ino_of(idx) == before); /* not rewritten (the save is an atomic rename) */
    CHECK(c.idx.dirty);
    CHECK(kl_cindex_find(&c.idx, "documents/f1.epub") == NULL);
    now += 10;
    covers_tick(&c, now); /* idle: saved now */
    CHECK(!c.idx.dirty);
    CHECK(ino_of(idx) != before);
    kl_cindex_t back = {0};
    CHECK_EQ_INT(kl_cindex_load(idx, &back), 0);
    CHECK(back.n == 0);
    kl_cindex_free(&back);
    covers_free(&c);
    kl_library_free(&l);
}

/* Settings stream R: the reader's full-screen sleep cover <key>-sleep.pgm
 * goes with the book (forget) and with unknown keys (prune). */
static void test_forget_removes_sleep_cover(void)
{
    storage(1);
    book("documents/s.epub", "sleepy book");
    book("documents/k.epub", "kept sleepy book");
    kl_booklist_t l = {0};
    kl_covers_t c;
    open_lib(&c, &l);
    run_idle(&c);
    kl_book_t *s = bk(&l, "documents/s.epub"), *k = bk(&l, "documents/k.epub");
    CHECK(s && k && s->key[0] && k->key[0]);
    if (!s || !k)
        return;
    char ss[PATH_MAX], ks[PATH_MAX], stray[PATH_MAX], p[PATH_MAX];
    snprintf(ss, sizeof ss, "%s/%s-sleep.pgm", c.dir, s->key);
    snprintf(ks, sizeof ks, "%s/%s-sleep.pgm", c.dir, k->key);
    snprintf(stray, sizeof stray, "%s/deadbeefdeadbeef-sleep.pgm", c.dir);
    put(ss, "x");
    put(ks, "x");
    put(stray, "x");
    pathf(p, "%s/%s", "documents/s.epub");
    CHECK_EQ_INT(covers_forget(&c, p), 0);
    CHECK(!exists(ss));
    CHECK(exists(ks));
    unlink(p);
    /* prune: a fresh scheduler on the same storage prunes once */
    covers_free(&c);
    kl_library_scan(ROOT, &l);
    covers_init(&c, ROOT, HELPER, 1);
    covers_attach(&c, &l);
    run_idle(&c);
    CHECK(exists(ks));
    CHECK(!exists(stray));
    covers_free(&c);
    kl_library_free(&l);
}

int main(void)
{
    snprintf(T, sizeof T, "/tmp/test_covers.XXXXXX");
    if (!mkdtemp(T)) {
        perror("mkdtemp");
        return 1;
    }
    snprintf(HELPER, sizeof HELPER, "%s/fake-helper", T);
    char script[4096];
    snprintf(script, sizeof script,
             "#!/bin/sh\n"
             "T='%s'\n"
             "echo \"$2\" >> \"$T/log\"\n"
             "b=$(basename \"$2\")\n"
             "case \"$(cat \"$T/mode\")\" in\n"
             "ok)\n"
             "  key=$(cat \"$T/key.$b\")\n"
             "  title=\"T-$b\"\n"
             "  [ -f \"$T/title.$b\" ] && title=$(cat \"$T/title.$b\")\n"
             "  { printf 'P5\\n150 200\\n255\\n'; head -c 30000 /dev/zero; } > \"$3/$key.pgm\"\n"
             "  printf 'v=1\\ntitle=%%s\\ncover=1\\n' \"$title\" > \"$3/$key.meta\"\n"
             "  ;;\n"
             "hang) sleep 30 ;;\n"
             "crash) kill -SEGV $$ ;;\n"
             "nometa) exit 0 ;;\n"
             "esac\n"
             "exit 0\n",
             T);
    put(HELPER, script);
    chmod(HELPER, 0755);

    printf("test_covers:\n");
    RUN(test_attach_queues_new_books);
    RUN(test_index_skips_work);
    RUN(test_existing_meta_no_helper);
    RUN(test_changed_file_rekeyed);
    RUN(test_helper_timeout_killed);
    RUN(test_helper_crash_marks_none);
    RUN(test_pause_requeues);
    RUN(test_forget_keeps_shared_key);
    RUN(test_prune_skipped_when_truncated);
    RUN(test_no_kindling_dir_no_cache);
    RUN(test_prefer_and_resort);
    RUN(test_forget_unkeyed_copies_resolve);
    RUN(test_forget_truncated_keeps_positions);
    RUN(test_missing_pgm_requeued);
    RUN(test_resort_held);
    RUN(test_recency_sort);
    RUN(test_forget_key_after_delete);
    RUN(test_attach_clears_resort);
    RUN(test_forget_defers_save);
    RUN(test_forget_removes_sleep_cover);

    nftw(T, rmf, 16, FTW_DEPTH | FTW_PHYS);
    return TEST_SUMMARY("test_covers");
}
