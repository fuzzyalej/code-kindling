/* Host tests for kindling-reader's MuPDF document layer (doc.c).
 *
 * Environment (set by tests/reader/Makefile):
 *   READER_FIXTURES        directory written by make-fixtures.py
 *   KINDLING_READER_FONTS  stand-in fonts dir (DejaVuSans as each
 *                          Literata-*.ttf / Inter-*.ttf), absolute path */
#define _GNU_SOURCE
#include <dirent.h>
#include <fcntl.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "doc.h"
#include "paginate.h"
#include "store.h"
#include "style.h"
#include "test-harness.h"

#define W 758
#define H 1024

static const char *fixdir;
static uint8_t gray[W * H];

static const char *fix(const char *name)
{
    static char buf[4][1024];
    static int i;
    i = (i + 1) % 4;
    snprintf(buf[i], sizeof buf[i], "%s/%s", fixdir, name);
    return buf[i];
}

static rd_doc_t *open_laid_out(const char *name, int size)
{
    char err[256] = "";
    rd_doc_t *d = rd_doc_open(fix(name), err, sizeof err);
    if (!d) {
        fprintf(stderr, "open %s: %s\n", name, err);
        return NULL;
    }
    if (rd_doc_layout(d, W, H, size, RD_FACE_LITERATA) != 0) {
        rd_doc_close(d);
        return NULL;
    }
    return d;
}

static int dark(const uint8_t *p, int x0, int y0, int x1, int y1)
{
    int n = 0;
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++)
            if (p[y * W + x] < 128)
                n++;
    return n;
}

static void test_open_small_epub(void)
{
    char err[256] = "";
    rd_doc_t *d = rd_doc_open(fix("small.epub"), err, sizeof err);
    CHECK(d != NULL);
    if (!d)
        return;
    CHECK_EQ_INT(rd_doc_reflowable(d), 1);
    CHECK_EQ_INT(rd_doc_layout(d, W, H, 36, RD_FACE_LITERATA), 0);
    CHECK_EQ_INT(rd_doc_chapters(d), 3);
    CHECK(rd_doc_chapter_pages(d, 0) >= 2);
    CHECK_EQ_INT(rd_doc_chapter_pages(d, 3), -1);
    CHECK_EQ_INT(rd_doc_chapter_pages(d, -1), -1);
    rd_doc_close(d);
    rd_doc_close(NULL);
}

static void test_title(void)
{
    char buf[256];
    rd_doc_t *d = open_laid_out("small.epub", 36);
    CHECK(d != NULL);
    if (d) {
        rd_doc_title(d, fix("small.epub"), buf, sizeof buf);
        CHECK(strcmp(buf, "Small Test Book") == 0);
        rd_doc_close(d);
    }

    /* No metadata title (the PDF fixture has no /Info): the file name stem. */
    char tmpl[] = "/tmp/rd-title-XXXXXX";
    char *dir = mkdtemp(tmpl);
    CHECK(dir != NULL);
    if (!dir)
        return;
    char copy[512], cmd[1200];
    snprintf(copy, sizeof copy, "%s/My Report.v2.pdf", dir);
    snprintf(cmd, sizeof cmd, "cp '%s' '%s'", fix("doc.pdf"), copy);
    CHECK_EQ_INT(system(cmd), 0);
    char err[256] = "";
    d = rd_doc_open(copy, err, sizeof err);
    CHECK(d != NULL);
    if (d) {
        rd_doc_title(d, copy, buf, sizeof buf);
        CHECK(strcmp(buf, "My Report.v2") == 0);
        rd_doc_title(d, "noext", buf, sizeof buf);
        CHECK(strcmp(buf, "noext") == 0);
        char tiny[4];
        rd_doc_title(d, copy, tiny, sizeof tiny);
        CHECK(strcmp(tiny, "My ") == 0);
        rd_doc_close(d);
    }
    unlink(copy);
    rmdir(dir);
}

static void test_toc_small(void)
{
    rd_doc_t *d = open_laid_out("small.epub", 36);
    CHECK(d != NULL);
    if (!d)
        return;
    rd_toc_t t = {0};
    CHECK_EQ_INT(rd_doc_toc(d, &t), 0);
    CHECK_EQ_INT(t.n, 2);
    if (t.n == 2) {
        CHECK(strcmp(t.v[0].title, "Chapter One") == 0);
        CHECK_EQ_INT(t.v[0].depth, 0);
        CHECK_EQ_INT(t.v[0].loc.chapter, 0);
        CHECK_EQ_INT(t.v[0].loc.page, 0);
        CHECK(strcmp(t.v[1].title, "Chapter Three") == 0);
        CHECK_EQ_INT(t.v[1].loc.chapter, 2);
    }
    rd_toc_free(&t);
    CHECK(t.v == NULL && t.n == 0);
    rd_doc_close(d);
}

static void test_toc_none(void)
{
    rd_doc_t *d = open_laid_out("notoc.epub", 36);
    CHECK(d != NULL);
    if (!d)
        return;
    rd_toc_t t = {0};
    CHECK_EQ_INT(rd_doc_toc(d, &t), 0);
    CHECK_EQ_INT(t.n, 0);
    rd_toc_free(&t);
    rd_doc_close(d);
}

static void test_toc_pdf(void)
{
    rd_doc_t *d = open_laid_out("doc.pdf", 36);
    CHECK(d != NULL);
    if (!d)
        return;
    rd_toc_t t = {0};
    CHECK_EQ_INT(rd_doc_toc(d, &t), 0);
    CHECK_EQ_INT(t.n, 2);
    if (t.n == 2) {
        CHECK(strcmp(t.v[0].title, "First") == 0);
        CHECK_EQ_INT(t.v[0].loc.chapter, 0);
        CHECK_EQ_INT(t.v[0].loc.page, 0);
        CHECK(strcmp(t.v[1].title, "Third") == 0);
        CHECK_EQ_INT(t.v[1].loc.page, 2);
        rd_loc_t r;
        CHECK_EQ_INT(rd_doc_toc_resolve(d, &t.v[1], &r), 0);
        CHECK(r.chapter == 0 && r.page == 2);
    }
    rd_toc_free(&t);
    rd_doc_close(d);
}

static void test_count_all(void)
{
    rd_doc_t *d = open_laid_out("small.epub", 36);
    CHECK(d != NULL);
    if (!d)
        return;
    int pages[8] = {0};
    CHECK_EQ_INT(rd_doc_count_all(d, pages, 8), 3);
    for (int c = 0; c < 3; c++)
        CHECK_EQ_INT(pages[c], rd_doc_chapter_pages(d, c));
    int one[1] = {0};
    CHECK_EQ_INT(rd_doc_count_all(d, one, 1), 3); /* fills what fits */
    CHECK_EQ_INT(one[0], pages[0]);
    rd_doc_close(d);
}

static void test_walk_edges(void)
{
    rd_doc_t *d = open_laid_out("small.epub", 36);
    CHECK(d != NULL);
    if (!d)
        return;
    int pages[3], total = 0;
    CHECK_EQ_INT(rd_doc_count_all(d, pages, 3), 3);
    for (int c = 0; c < 3; c++)
        total += pages[c];
    rd_loc_t cur = {0, 0}, out;
    int steps = 0, mono = 1;
    while (rd_doc_next(d, cur, &out) == 0) {
        if (out.chapter < cur.chapter)
            mono = 0;
        cur = out;
        if (++steps > 10000)
            break;
    }
    CHECK_EQ_INT(steps, total - 1);
    CHECK(mono);
    out.chapter = out.page = -7;
    CHECK_EQ_INT(rd_doc_next(d, cur, &out), 1);
    CHECK(out.chapter == cur.chapter && out.page == cur.page);
    CHECK_EQ_INT(cur.chapter, 2);
    CHECK_EQ_INT(cur.page, pages[2] - 1);

    /* And back to the start. */
    steps = 0;
    while (rd_doc_prev(d, cur, &out) == 0) {
        cur = out;
        if (++steps > 10000)
            break;
    }
    CHECK_EQ_INT(steps, total - 1);
    CHECK(cur.chapter == 0 && cur.page == 0);
    rd_loc_t start = {0, 0};
    CHECK_EQ_INT(rd_doc_prev(d, start, &out), 1);
    CHECK(out.chapter == 0 && out.page == 0);
    rd_doc_close(d);
}

static void test_empty_chapter_walk(void)
{
    rd_doc_t *d = open_laid_out("small.epub", 36);
    CHECK(d != NULL);
    if (!d)
        return;
    rd_loc_t cur = {0, 0}, out;
    int reached2 = 0, allvalid = rd_doc_valid(d, cur), steps = 0;
    while (rd_doc_next(d, cur, &out) == 0 && ++steps < 10000) {
        cur = out;
        if (!rd_doc_valid(d, cur))
            allvalid = 0;
        if (cur.chapter == 2)
            reached2 = 1;
    }
    CHECK(reached2);
    CHECK(allvalid);
    /* MuPDF 1.22 gives an empty <body/> one (blank) page. */
    CHECK_EQ_INT(rd_doc_chapter_pages(d, 1), 1);
    CHECK_EQ_INT(rd_doc_valid(d, (rd_loc_t){3, 0}), 0);
    CHECK_EQ_INT(rd_doc_valid(d, (rd_loc_t){0, -1}), 0);
    CHECK_EQ_INT(rd_doc_valid(d, (rd_loc_t){0, rd_doc_chapter_pages(d, 0)}), 0);
    rd_doc_close(d);
}

/* Controller ruling: positions are rd_pos_t (chfrac), not fz_bookmark. */
static void test_position_relayout(void)
{
    const int ch = 2;
    rd_doc_t *d = open_laid_out("small.epub", 36);
    CHECK(d != NULL);
    if (!d)
        return;
    int pages36 = rd_doc_chapter_pages(d, ch);
    CHECK(pages36 >= 3);
    int p = pages36 / 2;
    rd_pos_t pos = {.chapter = ch, .page = p, .chfrac = rd_chfrac(p, pages36),
                    .size_idx = 2, .face = RD_FACE_LITERATA, .layout = RD_LAYOUT_VERSION};
    CHECK(rd_doc_valid(d, (rd_loc_t){ch, p}));
    rd_doc_close(d);

    d = open_laid_out("small.epub", 52);
    CHECK(d != NULL);
    if (!d)
        return;
    int pages52 = rd_doc_chapter_pages(d, ch);
    CHECK(pages52 > pages36);
    int page52 = rd_pos_resolve(&pos, RD_LAYOUT_VERSION, 5, RD_FACE_LITERATA, pages52);
    CHECK(page52 >= 0 && page52 <= pages52 - 1);
    CHECK(rd_doc_valid(d, (rd_loc_t){ch, page52}));
    double diff = (double)page52 / pages52 - (double)p / pages36;
    if (diff < 0)
        diff = -diff;
    CHECK(diff <= 1.0 / pages52 + 0.01);
    CHECK_EQ_INT(rd_doc_render(d, (rd_loc_t){ch, page52}, gray, W, H), 0);
    rd_doc_close(d);
}

/* MuPDF 1.22 caches each parsed chapter with the user CSS in force at parse
 * time: nothing may parse a chapter before the first layout. */
static void test_before_layout(void)
{
    char err[256] = "";
    rd_doc_t *d = rd_doc_open(fix("small.epub"), err, sizeof err);
    CHECK(d != NULL);
    if (!d)
        return;
    CHECK_EQ_INT(rd_doc_chapters(d), 3);
    CHECK_EQ_INT(rd_doc_chapter_pages(d, 0), -1);
    CHECK_EQ_INT(rd_doc_valid(d, (rd_loc_t){0, 0}), 0);
    memset(gray, 0x55, sizeof gray);
    CHECK_EQ_INT(rd_doc_render(d, (rd_loc_t){0, 0}, gray, W, H), -1);
    CHECK(dark(gray, 0, 0, W, H) == 0 && gray[0] == 255);
    rd_toc_t t = {0};
    CHECK_EQ_INT(rd_doc_toc(d, &t), -1);
    CHECK(t.n == 0 && t.v == NULL);
    int pages[3];
    CHECK_EQ_INT(rd_doc_count_all(d, pages, 3), -1);
    rd_loc_t out;
    CHECK_EQ_INT(rd_doc_next(d, (rd_loc_t){0, 0}, &out), 1);
    CHECK_EQ_INT(rd_doc_prev(d, (rd_loc_t){1, 0}, &out), 1);
    CHECK_EQ_INT(rd_doc_cached_pages(d, 0), -1);
    /* After the layout everything works. */
    CHECK_EQ_INT(rd_doc_layout(d, W, H, 36, RD_FACE_LITERATA), 0);
    CHECK(rd_doc_chapter_pages(d, 0) >= 2);
    CHECK_EQ_INT(rd_doc_render(d, (rd_loc_t){0, 0}, gray, W, H), 0);
    rd_doc_close(d);

    /* Fixed layout parses no CSS: usable without a layout. */
    d = rd_doc_open(fix("doc.pdf"), err, sizeof err);
    CHECK(d != NULL);
    if (d) {
        CHECK_EQ_INT(rd_doc_chapter_pages(d, 0), 3);
        CHECK_EQ_INT(rd_doc_render(d, (rd_loc_t){0, 1}, gray, W, H), 0);
        rd_doc_close(d);
    }
}

/* A size or face change is close + open + layout; in place it fails. */
static void test_relayout_rules(void)
{
    rd_doc_t *d = open_laid_out("small.epub", 36);
    CHECK(d != NULL);
    if (!d)
        return;
    int p0 = rd_doc_chapter_pages(d, 0);
    CHECK_EQ_INT(rd_doc_layout(d, W, H, 36, RD_FACE_LITERATA), 0);
    CHECK_EQ_INT(rd_doc_layout(d, W, H, 52, RD_FACE_LITERATA), -1);
    CHECK_EQ_INT(rd_doc_layout(d, W, H, 36, RD_FACE_INTER), -1);
    CHECK_EQ_INT(rd_doc_layout(d, W - 2, H, 36, RD_FACE_LITERATA), -1);
    CHECK_EQ_INT(rd_doc_chapter_pages(d, 0), p0);
    CHECK_EQ_INT(rd_doc_render(d, (rd_loc_t){0, 0}, gray, W, H), 0);
    rd_doc_close(d);
}

/* Resolving the outline must not paginate the chapters it points to. */
static void test_toc_no_pagination(void)
{
    rd_doc_t *d = open_laid_out("long.epub", 36);
    CHECK(d != NULL);
    if (!d)
        return;
    rd_toc_t t = {0};
    CHECK_EQ_INT(rd_doc_toc(d, &t), 0);
    CHECK_EQ_INT(t.n, 40);
    int uncounted = 1;
    for (int c = 0; c < rd_doc_chapters(d); c++)
        if (rd_doc_cached_pages(d, c) != -1)
            uncounted = 0;
    CHECK(uncounted);
    if (t.n == 40) {
        CHECK(strcmp(t.v[39].title, "Chapter 40") == 0);
        CHECK_EQ_INT(t.v[39].loc.chapter, 39);
        CHECK_EQ_INT(t.v[39].loc.page, 0);
    }
    rd_toc_free(&t);
    /* The cache fills once a chapter is counted. */
    int n = rd_doc_chapter_pages(d, 3);
    CHECK(n > 1);
    CHECK_EQ_INT(rd_doc_cached_pages(d, 3), n);
    rd_doc_close(d);
}

/* anchors.epub: every outline link has a #fragment. Listing must not parse
 * or lay out any chapter; only rd_doc_toc_resolve (on pick) does. */
static void test_toc_fragments(void)
{
    rd_doc_t *d = open_laid_out("anchors.epub", 36);
    CHECK(d != NULL);
    if (!d)
        return;
    CHECK_EQ_INT(rd_doc_chapter_loads(d), 0);
    rd_toc_t t = {0};
    CHECK_EQ_INT(rd_doc_toc(d, &t), 0);
    CHECK_EQ_INT(t.n, 3);
    CHECK_EQ_INT(rd_doc_chapter_loads(d), 0);
    for (int c = 0; c < rd_doc_chapters(d); c++)
        CHECK_EQ_INT(rd_doc_cached_pages(d, c), -1);
    if (t.n == 3) {
        CHECK(strcmp(t.v[0].title, "One") == 0);
        CHECK(t.v[0].loc.chapter == 0 && t.v[0].loc.page == 0);
        CHECK(t.v[1].loc.chapter == 1 && t.v[1].loc.page == 0);
        CHECK(strcmp(t.v[2].title, "Deep") == 0);
        CHECK(t.v[2].loc.chapter == 1 && t.v[2].loc.page == 0);
        CHECK(t.v[2].uri != NULL && strstr(t.v[2].uri, "ch2.xhtml#deep") != NULL);

        rd_loc_t r = {-5, -5};
        CHECK_EQ_INT(rd_doc_toc_resolve(d, &t.v[2], &r), 0);
        CHECK_EQ_INT(r.chapter, 1);
        CHECK(r.page > 0);
        CHECK(rd_doc_valid(d, r));
        CHECK(rd_doc_chapter_loads(d) > 0);
        CHECK_EQ_INT(rd_doc_toc_resolve(d, &t.v[0], &r), 0);
        CHECK(r.chapter == 0 && r.page == 0);
        CHECK_EQ_INT(rd_doc_toc_resolve(d, NULL, &r), -1);
    }
    rd_toc_free(&t);
    rd_doc_close(d);

    /* Before the layout: no resolving either. */
    char err[256];
    d = rd_doc_open(fix("anchors.epub"), err, sizeof err);
    CHECK(d != NULL);
    if (d) {
        rd_toc_entry_t e = {.title = "x", .uri = "OEBPS/ch2.xhtml#deep", .loc = {1, 0}};
        rd_loc_t r;
        CHECK_EQ_INT(rd_doc_toc_resolve(d, &e, &r), -1);
        CHECK(r.chapter == 1 && r.page == 0);
        CHECK_EQ_INT(rd_doc_chapter_loads(d), 0);
        rd_doc_close(d);
    }
}

/* badchapter.epub: chapter 1's file is missing from the zip. */
static void test_bad_chapter(void)
{
    rd_doc_t *d = open_laid_out("badchapter.epub", 36);
    CHECK(d != NULL);
    if (!d)
        return;
    int pages[3] = {7, 7, 7};
    CHECK_EQ_INT(rd_doc_count_all(d, pages, 3), 3);
    CHECK(pages[0] > 0);
    CHECK_EQ_INT(pages[1], -1);
    CHECK(pages[2] > 0);
    CHECK_EQ_INT(rd_doc_chapter_pages(d, 1), -1);
    CHECK_EQ_INT(rd_doc_valid(d, (rd_loc_t){1, 0}), 0);
    CHECK_EQ_INT(rd_doc_render(d, (rd_loc_t){1, 0}, gray, W, H), -1);

    /* Listing needs no chapter, so "Two" (ch2#sec) is listed; resolving
     * its fragment fails and falls back to the listed location. */
    rd_toc_t t = {0};
    CHECK_EQ_INT(rd_doc_toc(d, &t), 0);
    CHECK_EQ_INT(t.n, 3);
    if (t.n == 3) {
        CHECK(strcmp(t.v[0].title, "One") == 0);
        CHECK(strcmp(t.v[1].title, "Two") == 0);
        CHECK(strcmp(t.v[2].title, "Three") == 0);
        CHECK_EQ_INT(t.v[2].loc.chapter, 2);
        rd_loc_t r = {-5, -5};
        CHECK_EQ_INT(rd_doc_toc_resolve(d, &t.v[1], &r), -1);
        CHECK(r.chapter == 1 && r.page == 0);
    }
    rd_toc_free(&t);

    /* The walk steps over the broken chapter, both ways. */
    rd_loc_t cur = {0, 0}, out;
    int allvalid = 1, reached2 = 0, steps = 0;
    while (rd_doc_next(d, cur, &out) == 0 && ++steps < 10000) {
        cur = out;
        allvalid &= rd_doc_valid(d, cur);
        reached2 |= cur.chapter == 2;
    }
    CHECK(allvalid && reached2);
    CHECK_EQ_INT(rd_doc_prev(d, (rd_loc_t){2, 0}, &out), 0);
    CHECK(out.chapter == 0 && out.page == pages[0] - 1);
    rd_doc_close(d);
}

static void test_prev_invalid(void)
{
    rd_doc_t *d = open_laid_out("small.epub", 36);
    CHECK(d != NULL);
    if (!d)
        return;
    int p0 = rd_doc_chapter_pages(d, 0), p1 = rd_doc_chapter_pages(d, 1);
    rd_loc_t out;
    CHECK_EQ_INT(rd_doc_prev(d, (rd_loc_t){0, 9999}, &out), 0);
    CHECK(out.chapter == 0 && out.page == p0 - 1);
    CHECK_EQ_INT(rd_doc_prev(d, (rd_loc_t){2, -3}, &out), 0);
    CHECK(out.chapter == 1 && out.page == p1 - 1);
    CHECK(rd_doc_valid(d, out));
    CHECK_EQ_INT(rd_doc_prev(d, (rd_loc_t){9, 0}, &out), 1);
    CHECK(out.chapter == 9 && out.page == 0);
    CHECK_EQ_INT(rd_doc_prev(d, (rd_loc_t){-1, 0}, &out), 1);
    rd_doc_close(d);
}

static void test_render_epub_ink(void)
{
    rd_doc_t *d = open_laid_out("small.epub", 36);
    CHECK(d != NULL);
    if (!d)
        return;
    memset(gray, 0x55, sizeof gray);
    CHECK_EQ_INT(rd_doc_render(d, (rd_loc_t){0, 0}, gray, W, H), 0);
    CHECK(dark(gray, 0, 0, W, H) >= 1000);
    int margin_white = 1;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < RD_MARGIN_X - 4; x++)
            if (gray[y * W + x] != 255)
                margin_white = 0;
    CHECK(margin_white);
    /* Invalid locations fail without touching MuPDF state. */
    CHECK_EQ_INT(rd_doc_render(d, (rd_loc_t){9, 0}, gray, W, H), -1);
    CHECK_EQ_INT(rd_doc_render(d, (rd_loc_t){0, 0}, NULL, W, H), -1);
    rd_doc_close(d);
}

static void test_render_inter(void)
{
    char err[256];
    rd_doc_t *d = rd_doc_open(fix("notoc.epub"), err, sizeof err);
    CHECK(d != NULL);
    if (!d)
        return;
    CHECK_EQ_INT(rd_doc_layout(d, W, H, 52, RD_FACE_INTER), 0);
    CHECK_EQ_INT(rd_doc_render(d, (rd_loc_t){1, 0}, gray, W, H), 0);
    CHECK(dark(gray, 0, 0, W, H) >= 1000);
    rd_doc_close(d);
}

static void test_render_pdf_fitted(void)
{
    char err[256] = "";
    rd_doc_t *d = rd_doc_open(fix("doc.pdf"), err, sizeof err);
    CHECK(d != NULL);
    if (!d)
        return;
    CHECK_EQ_INT(rd_doc_reflowable(d), 0);
    CHECK_EQ_INT(rd_doc_layout(d, W, H, 36, RD_FACE_LITERATA), 0);
    CHECK_EQ_INT(rd_doc_chapters(d), 1);
    CHECK_EQ_INT(rd_doc_chapter_pages(d, 0), 3);
    CHECK_EQ_INT(rd_doc_render(d, (rd_loc_t){0, 0}, gray, W, H), 0);
    int row10 = 1;
    for (int x = 0; x < W; x++)
        if (gray[10 * W + x] != 255)
            row10 = 0;
    CHECK(row10);
    CHECK(dark(gray, 0, 21, W, 1003) > 0);
    rd_doc_close(d);
}

static void test_open_broken(void)
{
    char err[256] = "";
    rd_doc_t *d = rd_doc_open(fix("broken.epub"), err, sizeof err);
    CHECK(d == NULL);
    CHECK(err[0] != 0);
    if (d)
        rd_doc_close(d);
    err[0] = 0;
    d = rd_doc_open(fix("does-not-exist.epub"), err, sizeof err);
    CHECK(d == NULL);
    CHECK(err[0] != 0);
    if (d)
        rd_doc_close(d);
}

static void test_cbz_big(void)
{
    char err[256] = "";
    rd_doc_t *d = rd_doc_open(fix("big.cbz"), err, sizeof err);
    CHECK(d != NULL);
    if (!d)
        return;
    CHECK_EQ_INT(rd_doc_layout(d, W, H, 36, RD_FACE_LITERATA), 0);
    CHECK_EQ_INT(rd_doc_render(d, (rd_loc_t){0, 0}, gray, W, H), 0);
    CHECK(dark(gray, 0, 0, W, H) > 1000);
    rd_doc_close(d);
}

static void test_render_broken_page(void)
{
    char err[256] = "";
    rd_doc_t *d = rd_doc_open(fix("brokenpage.cbz"), err, sizeof err);
    CHECK(d != NULL);
    if (!d)
        return;
    CHECK_EQ_INT(rd_doc_layout(d, W, H, 36, RD_FACE_LITERATA), 0);
    memset(gray, 0x55, sizeof gray);
    CHECK_EQ_INT(rd_doc_render(d, (rd_loc_t){0, 1}, gray, W, H), -1);
    int white = 1;
    for (size_t i = 0; i < sizeof gray; i++)
        if (gray[i] != 255)
            white = 0;
    CHECK(white); /* the reader can carry on with a blank page */
    CHECK_EQ_INT(rd_doc_render(d, (rd_loc_t){0, 0}, gray, W, H), 0);
    CHECK_EQ_INT(rd_doc_render(d, (rd_loc_t){0, 2}, gray, W, H), 0);
    rd_doc_close(d);
}

static void test_store_env(void)
{
    setenv("KINDLING_READER_STORE_MB", "8", 1);
    CHECK(rd_doc_store_bytes() == (8u << 20));
    setenv("KINDLING_READER_STORE_MB", "128", 1);
    CHECK(rd_doc_store_bytes() == ((size_t)128 << 20));
    setenv("KINDLING_READER_STORE_MB", "1", 1);
    CHECK(rd_doc_store_bytes() == ((size_t)RD_STORE_MB_DEFAULT << 20));
    setenv("KINDLING_READER_STORE_MB", "129", 1);
    CHECK(rd_doc_store_bytes() == ((size_t)RD_STORE_MB_DEFAULT << 20));
    setenv("KINDLING_READER_STORE_MB", "abc", 1);
    CHECK(rd_doc_store_bytes() == ((size_t)RD_STORE_MB_DEFAULT << 20));
    setenv("KINDLING_READER_STORE_MB", "8x", 1);
    CHECK(rd_doc_store_bytes() == ((size_t)RD_STORE_MB_DEFAULT << 20));
    unsetenv("KINDLING_READER_STORE_MB");
    CHECK(rd_doc_store_bytes() == ((size_t)RD_STORE_MB_DEFAULT << 20));
    CHECK_EQ_INT(RD_STORE_MB_DEFAULT, 24);
}


/* ---- background page counter (paginate.c) ----------------------------------- */

static char storage[256];

static void storage_new(void)
{
    const char *t = getenv("TMPDIR");
    snprintf(storage, sizeof storage, "%s/rd-pages-test.XXXXXX", t && *t ? t : "/tmp");
    if (!mkdtemp(storage)) {
        perror("mkdtemp");
        exit(2);
    }
    setenv("KINDLING_STORAGE", storage, 1);
}

static void storage_rm(void)
{
    char cmd[512];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", storage);
    if (system(cmd) != 0)
        fprintf(stderr, "cannot remove %s\n", storage);
    unsetenv("KINDLING_STORAGE");
}

/* Counts of book at (size_idx, LITERATA) from a fresh doc; nch or -1. */
static int fresh_counts(const char *name, int size_idx, int *pages, int max)
{
    rd_doc_t *d = open_laid_out(name, rd_size_px[size_idx]);
    if (!d)
        return -1;
    int n = rd_doc_count_all(d, pages, max);
    rd_doc_close(d);
    return n;
}

static int cache_load(const char *name, int size_idx, rd_pages_t *out)
{
    rd_key_t k;
    if (rd_book_key(fix(name), &k) != 0)
        return -1;
    return rd_pages_load(&k, RD_LAYOUT_VERSION, rd_size_px[size_idx], RD_FACE_LITERATA,
                         RD_PAGINATE_W, RD_PAGINATE_H, out);
}

static void test_paginate_run(void)
{
    storage_new();
    CHECK_EQ_INT(rd_paginate_run(fix("small.epub"), 2, RD_FACE_LITERATA), 0);
    rd_pages_t e = {0};
    CHECK_EQ_INT(cache_load("small.epub", 2, &e), 0);
    CHECK_EQ_INT(e.nchapters, 3);
    int want[8] = {0}, total = 0;
    CHECK_EQ_INT(fresh_counts("small.epub", 2, want, 8), 3);
    if (e.pages && e.nchapters == 3) {
        for (int c = 0; c < 3; c++) {
            CHECK_EQ_INT(e.pages[c], want[c]);
            total += want[c];
        }
        CHECK_EQ_INT(e.total, total);
    }
    rd_pages_free(&e);
    /* other sizes stay uncached */
    CHECK_EQ_INT(cache_load("small.epub", 3, &e), -1);
    storage_rm();
}

/* A chapter that fails to count: nothing saved, non-zero exit. */
static void test_paginate_bad_chapter(void)
{
    storage_new();
    CHECK(rd_paginate_run(fix("badchapter.epub"), 2, RD_FACE_LITERATA) != 0);
    rd_pages_t e = {0};
    CHECK_EQ_INT(cache_load("badchapter.epub", 2, &e), -1);
    rd_pages_free(&e);
    CHECK(rd_paginate_run(fix("broken.epub"), 2, RD_FACE_LITERATA) != 0);
    CHECK(rd_paginate_run(fix("doc.pdf"), 2, RD_FACE_LITERATA) != 0); /* fixed layout */
    CHECK(rd_paginate_run(fix("small.epub"), 9, RD_FACE_LITERATA) != 0);
    storage_rm();
}

static void test_paginate_args(void)
{
    int s = -1;
    rd_face_t f = RD_FACE_COUNT;
    CHECK_EQ_INT(rd_paginate_args("3", "inter", &s, &f), 0);
    CHECK(s == 3 && f == RD_FACE_INTER);
    CHECK_EQ_INT(rd_paginate_args("0", "literata", &s, &f), 0);
    CHECK(s == 0 && f == RD_FACE_LITERATA);
    CHECK_EQ_INT(rd_paginate_args("6", "inter", &s, &f), -1);
    CHECK_EQ_INT(rd_paginate_args("-1", "inter", &s, &f), -1);
    CHECK_EQ_INT(rd_paginate_args("2x", "inter", &s, &f), -1);
    CHECK_EQ_INT(rd_paginate_args("", "inter", &s, &f), -1);
    CHECK_EQ_INT(rd_paginate_args("2", "Comic", &s, &f), -1);
}

/* Wait up to ms for the helper; the last poll result. */
static int poll_until(pid_t *pid, int ms)
{
    int r = 0;
    for (int i = 0; i < ms / 10 && (r = rd_paginate_poll(pid)) == 0; i++)
        usleep(10000);
    return r;
}

/* start execs /proc/self/exe = this binary, whose main() runs --paginate
 * like the reader's (RD_TEST_NO_FDS: the helper exits 9 if it inherited
 * any fd above stderr). */
static void test_paginate_start(void)
{
    storage_new();
    /* an fd without O_CLOEXEC (as MuPDF's fopen leaves them) */
    int leak = open(fix("small.epub"), O_RDONLY);
    CHECK(leak > 2);
    setenv("RD_TEST_NO_FDS", "1", 1);
    pid_t pid = rd_paginate_start(fix("small.epub"), 2, RD_FACE_LITERATA);
    CHECK(pid > 0);
    CHECK_EQ_INT(poll_until(&pid, 20000), 1);
    CHECK_EQ_INT(pid, 0);
    unsetenv("RD_TEST_NO_FDS");
    close(leak);
    rd_pages_t e = {0};
    CHECK_EQ_INT(cache_load("small.epub", 2, &e), 0);
    CHECK_EQ_INT(e.nchapters, 3);
    rd_pages_free(&e);

    /* failure: -1 and the pid cleared */
    pid = rd_paginate_start(fix("badchapter.epub"), 2, RD_FACE_LITERATA);
    CHECK(pid > 0);
    CHECK_EQ_INT(poll_until(&pid, 20000), -1);
    CHECK_EQ_INT(pid, 0);
    CHECK_EQ_INT(rd_paginate_poll(&pid), -1); /* no child */
    rd_paginate_cancel(&pid);                /* no-op */
    storage_rm();
}

static void test_paginate_cancel(void)
{
    storage_new();
    setenv("KINDLING_READER_PAGINATE_DELAY_MS", "20000", 1);
    pid_t pid = rd_paginate_start(fix("small.epub"), 2, RD_FACE_LITERATA);
    unsetenv("KINDLING_READER_PAGINATE_DELAY_MS");
    CHECK(pid > 0);
    usleep(100000);
    CHECK_EQ_INT(rd_paginate_poll(&pid), 0); /* still waiting */
    pid_t was = pid;
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    rd_paginate_cancel(&pid);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    CHECK_EQ_INT(pid, 0);
    CHECK(t1.tv_sec - t0.tv_sec < 5);
    /* reaped: no such child any more */
    CHECK(waitpid(was, NULL, WNOHANG) == -1);
    rd_pages_t e = {0};
    CHECK_EQ_INT(cache_load("small.epub", 2, &e), -1);
    rd_pages_free(&e);
    storage_rm();
}

static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* No process with that pid any more (or only a zombie of someone else's). */
static int pid_gone(pid_t pid)
{
    char path[64], buf[256];
    snprintf(path, sizeof path, "/proc/%d/stat", (int)pid);
    FILE *f = fopen(path, "r");
    if (!f)
        return 1;
    int z = 0;
    if (fgets(buf, sizeof buf, f)) {
        char *rp = strrchr(buf, ')');
        z = rp && rp[1] == ' ' && rp[2] == 'Z';
    }
    fclose(f);
    return z;
}

static int g_term_pipe[2] = {-1, -1};

/* Like the reader's on_signal: if it ever ran in a forked child it would
 * write into the parent's pipe. */
static void on_term(int sig)
{
    (void)sig;
    ssize_t r = write(g_term_pipe[1], "x", 1);
    (void)r;
}

/* Cancel right after start, many times: the reader's SIGTERM handler is in
 * place (as in the reader); the cancel must never hang, never leave a
 * process, never run the handler in the child. */
static void test_paginate_cancel_race(void)
{
    storage_new();
    CHECK_EQ_INT(pipe2(g_term_pipe, O_CLOEXEC | O_NONBLOCK), 0);
    struct sigaction sa, old;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_term;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGTERM, &sa, &old);
    setenv("KINDLING_READER_PAGINATE_DELAY_MS", "20000", 1);
    long long worst = 0;
    int left = 0, started = 0;
    for (int i = 0; i < 200; i++) {
        pid_t pid = rd_paginate_start(fix("small.epub"), 2, RD_FACE_LITERATA);
        if (pid <= 0)
            continue;
        started++;
        pid_t was = pid;
        if (i % 4 == 1)
            sched_yield(); /* vary where in fork..exec the signal lands */
        else if (i % 4 == 2)
            usleep(200);
        else if (i % 4 == 3)
            usleep(2000);
        long long t0 = now_ms();
        rd_paginate_cancel(&pid);
        long long dt = now_ms() - t0;
        worst = dt > worst ? dt : worst;
        left += !pid_gone(was) || pid != 0;
    }
    unsetenv("KINDLING_READER_PAGINATE_DELAY_MS");
    sigaction(SIGTERM, &old, NULL);
    char c;
    CHECK(read(g_term_pipe[0], &c, 1) < 0); /* the handler never ran in a child */
    close(g_term_pipe[0]);
    close(g_term_pipe[1]);
    CHECK_EQ_INT(started, 200);
    CHECK_EQ_INT(left, 0);
    CHECK(worst < 1500); /* never the whole count; normally a few ms */
    printf("    cancel right after start: worst %lld ms over %d\n", worst, started);
    CHECK(waitpid(-1, NULL, WNOHANG) == -1); /* no child left at all */
    storage_rm();
}

/* A helper that ignores SIGTERM: the cancel kills it after ~1 s. */
static void test_paginate_cancel_kill(void)
{
    storage_new();
    setenv("RD_TEST_IGNORE_TERM", "1", 1);
    setenv("KINDLING_READER_PAGINATE_DELAY_MS", "20000", 1);
    pid_t pid = rd_paginate_start(fix("small.epub"), 2, RD_FACE_LITERATA);
    unsetenv("KINDLING_READER_PAGINATE_DELAY_MS");
    unsetenv("RD_TEST_IGNORE_TERM");
    CHECK(pid > 0);
    usleep(200000); /* past exec: SIGTERM is ignored now */
    pid_t was = pid;
    long long t0 = now_ms();
    rd_paginate_cancel(&pid);
    long long dt = now_ms() - t0;
    CHECK_EQ_INT(pid, 0);
    CHECK(dt >= 900 && dt < 3000);
    CHECK(pid_gone(was));
    storage_rm();
}

/* The reader SIGKILLed: PR_SET_PDEATHSIG takes the helper with it. */
static void test_paginate_orphan(void)
{
    storage_new();
    int fds[2];
    CHECK_EQ_INT(pipe(fds), 0);
    setenv("KINDLING_READER_PAGINATE_DELAY_MS", "20000", 1);
    fflush(stdout);
    pid_t mid = fork();
    if (mid == 0) { /* the "reader" */
        close(fds[0]);
        pid_t h = rd_paginate_start(fix("small.epub"), 2, RD_FACE_LITERATA);
        ssize_t r = write(fds[1], &h, sizeof h);
        (void)r;
        for (;;)
            pause();
    }
    unsetenv("KINDLING_READER_PAGINATE_DELAY_MS");
    close(fds[1]);
    pid_t h = 0;
    CHECK(read(fds[0], &h, sizeof h) == (ssize_t)sizeof h);
    close(fds[0]);
    CHECK(h > 0);
    usleep(200000); /* the helper is past exec */
    CHECK(h > 0 && !pid_gone(h));
    kill(mid, SIGKILL);
    waitpid(mid, NULL, 0);
    int gone = 0;
    for (int i = 0; i < 200 && !gone; i++) {
        gone = h > 0 && pid_gone(h);
        if (!gone)
            usleep(10000);
    }
    CHECK(gone);
    if (!gone && h > 0)
        kill(h, SIGKILL);
    storage_rm();
}

/* The book replaced while the helper counts: nothing saved. */
static void test_paginate_key_changed(void)
{
    storage_new();
    char book[300], cmd[1024];
    snprintf(book, sizeof book, "%s/book.epub", storage);
    snprintf(cmd, sizeof cmd, "cp '%s' '%s'", fix("small.epub"), book);
    CHECK_EQ_INT(system(cmd), 0);
    setenv("KINDLING_READER_PAGINATE_DELAY_MS", "400", 1);
    pid_t pid = rd_paginate_start(book, 2, RD_FACE_LITERATA);
    unsetenv("KINDLING_READER_PAGINATE_DELAY_MS");
    CHECK(pid > 0);
    usleep(150000); /* the helper has the key of small.epub */
    snprintf(cmd, sizeof cmd, "cp '%s' '%s.new' && mv '%s.new' '%s'", fix("long.epub"), book,
             book, book);
    CHECK_EQ_INT(system(cmd), 0);
    CHECK_EQ_INT(poll_until(&pid, 20000), -1);
    rd_pages_t e = {0};
    CHECK_EQ_INT(cache_load("small.epub", 2, &e), -1);
    rd_pages_free(&e);
    CHECK_EQ_INT(cache_load("long.epub", 2, &e), -1);
    rd_pages_free(&e);
    storage_rm();
}

/* --paginate entry of this test binary (see test_paginate_start). */
static int paginate_main(char **argv)
{
    if (getenv("RD_TEST_NO_FDS")) {
        DIR *d = opendir("/proc/self/fd");
        if (!d)
            return 8;
        struct dirent *e;
        int bad = 0;
        while ((e = readdir(d)) != NULL) {
            int fd = atoi(e->d_name);
            if (e->d_name[0] != '.' && fd > 2 && fd != dirfd(d))
                bad = 1;
        }
        closedir(d);
        if (bad)
            return 9;
    }
    if (getenv("RD_TEST_IGNORE_TERM"))
        signal(SIGTERM, SIG_IGN);
    int size;
    rd_face_t face;
    if (rd_paginate_args(argv[2], argv[3], &size, &face) != 0)
        return 1;
    return rd_paginate_run(argv[4], size, face);
}

/* The page's internal links in screen px; external ones dropped. */
static void test_links_epub(void)
{
    rd_doc_t *d = open_laid_out("links.epub", 36);
    CHECK(d != NULL);
    if (!d)
        return;
    rd_links_t l;
    CHECK_EQ_INT(rd_doc_links(d, (rd_loc_t){0, 0}, W, H, &l), 0);
    CHECK_EQ_INT(l.n, 3); /* the http: link is not listed */
    int deep = -1, two = -1, none = -1;
    for (int i = 0; i < l.n; i++) {
        CHECK_EQ_INT(l.v[i].resolved, 0); /* the caller's cache starts empty */
        if (strstr(l.v[i].uri, "ch3.xhtml#deep"))
            deep = i;
        else if (strstr(l.v[i].uri, "#no-such-note"))
            none = i;
        else if (strstr(l.v[i].uri, "ch2.xhtml"))
            two = i;
    }
    CHECK(deep >= 0 && two >= 0 && none >= 0);
    if (none >= 0) { /* listed, but its #fragment is nowhere: unresolvable */
        rd_loc_t t;
        CHECK_EQ_INT(rd_doc_link_resolve(d, l.v[none].uri, &t), -1);
        CHECK(l.v[none].y0 > l.v[deep < 0 ? none : deep].y0);
    }
    if (deep >= 0 && two >= 0) {
        rd_link_t *a = &l.v[deep], *b = &l.v[two];
        /* on the page, inside the margins, the first one above the second */
        CHECK(a->x0 >= RD_MARGIN_X - 2 && a->x1 > a->x0 + 50 && a->x1 <= W - RD_MARGIN_X + 2);
        CHECK(a->y0 >= RD_MARGIN_TOP - 2 && a->y1 > a->y0 + 10 && a->y1 < H / 2);
        CHECK(b->y0 >= a->y1 - 2);
        /* the link text is drawn inside its rectangle */
        CHECK_EQ_INT(rd_doc_render(d, (rd_loc_t){0, 0}, gray, W, H), 0);
        CHECK(dark(gray, a->x0, a->y0, a->x1, a->y1) > 20);
        rd_loc_t t;
        CHECK_EQ_INT(rd_doc_link_resolve(d, a->uri, &t), 0);
        CHECK_EQ_INT(t.chapter, 2);
        CHECK(t.page >= 1 && rd_doc_valid(d, t));
        CHECK_EQ_INT(rd_doc_link_resolve(d, b->uri, &t), 0);
        CHECK(t.chapter == 1 && t.page == 0);
    }
    rd_loc_t t;
    CHECK_EQ_INT(rd_doc_link_resolve(d, "http://example.com/", &t), -1);
    CHECK_EQ_INT(rd_doc_link_resolve(d, NULL, &t), -1);
    rd_links_free(&l);
    CHECK(l.v == NULL && l.n == 0);
    /* a page without links; an invalid page */
    CHECK_EQ_INT(rd_doc_links(d, (rd_loc_t){1, 0}, W, H, &l), 0);
    CHECK_EQ_INT(l.n, 0);
    rd_links_free(&l);
    CHECK_EQ_INT(rd_doc_links(d, (rd_loc_t){9, 0}, W, H, &l), -1);
    CHECK_EQ_INT(l.n, 0);
    rd_doc_close(d);
}

/* Fixed layout: the link rectangle is scaled and centred like the render. */
static void test_links_pdf(void)
{
    char err[256];
    rd_doc_t *d = rd_doc_open(fix("doc.pdf"), err, sizeof err);
    CHECK(d != NULL);
    if (!d)
        return;
    rd_links_t l;
    CHECK_EQ_INT(rd_doc_links(d, (rd_loc_t){0, 0}, W, H, &l), 0);
    CHECK_EQ_INT(l.n, 1);
    if (l.n == 1) {
        /* PDF rect [72 380 300 450] on 612x792, scale 758/612, centred */
        double s = (double)W / 612, oy = (H - 792 * s) / 2;
        CHECK(abs(l.v[0].x0 - (int)(72 * s)) <= 2 && abs(l.v[0].x1 - (int)(300 * s)) <= 2);
        CHECK(abs(l.v[0].y0 - (int)((792 - 450) * s + oy)) <= 2);
        CHECK(abs(l.v[0].y1 - (int)((792 - 380) * s + oy)) <= 2);
        rd_loc_t t;
        CHECK_EQ_INT(rd_doc_link_resolve(d, l.v[0].uri, &t), 0);
        CHECK(t.chapter == 0 && t.page == 2);
    }
    rd_links_free(&l);
    CHECK_EQ_INT(rd_doc_links(d, (rd_loc_t){0, 1}, W, H, &l), 0);
    CHECK_EQ_INT(l.n, 0);
    rd_doc_close(d);
}

int main(int argc, char **argv)
{
    if (argc == 5 && strcmp(argv[1], "--paginate") == 0)
        return paginate_main(argv);
    fixdir = getenv("READER_FIXTURES");
    const char *fonts = getenv("KINDLING_READER_FONTS");
    if (!fixdir || !*fixdir || !fonts || fonts[0] != '/') {
        fprintf(stderr, "test_doc: set READER_FIXTURES and KINDLING_READER_FONTS (absolute)\n");
        return 2;
    }
    RUN(test_open_small_epub);
    RUN(test_title);
    RUN(test_toc_small);
    RUN(test_toc_none);
    RUN(test_toc_pdf);
    RUN(test_count_all);
    RUN(test_walk_edges);
    RUN(test_empty_chapter_walk);
    RUN(test_position_relayout);
    RUN(test_before_layout);
    RUN(test_relayout_rules);
    RUN(test_toc_no_pagination);
    RUN(test_toc_fragments);
    RUN(test_bad_chapter);
    RUN(test_prev_invalid);
    RUN(test_render_epub_ink);
    RUN(test_links_epub);
    RUN(test_links_pdf);
    RUN(test_render_inter);
    RUN(test_render_pdf_fitted);
    RUN(test_open_broken);
    RUN(test_cbz_big);
    RUN(test_render_broken_page);
    RUN(test_store_env);
    RUN(test_paginate_args);
    RUN(test_paginate_run);
    RUN(test_paginate_bad_chapter);
    RUN(test_paginate_start);
    RUN(test_paginate_cancel);
    RUN(test_paginate_cancel_race);
    RUN(test_paginate_cancel_kill);
    RUN(test_paginate_orphan);
    RUN(test_paginate_key_changed);
    if (TEST_SUMMARY("test_doc"))
        return 1;
    puts("ALL DOC TESTS PASSED");
    return 0;
}
