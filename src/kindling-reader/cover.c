/* Cover helper of kindling-reader (see cover.h). */
#define _GNU_SOURCE
#include "cover.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

#include "coverfmt.h"
#include "doc.h"
#include "store.h"
#include "style.h"
#include "util.h"

#define RD_COVER_NICE 19
#define RD_COVER_OPF_MAX 64 /* KiB of container/OPF read: bigger is not an OPF we parse */

/* $KINDLING_READER_COVER_MB (16..1024) else RD_COVER_MEM_MB, in bytes. */
static size_t mem_cap(void)
{
    const char *e = getenv("KINDLING_READER_COVER_MB");
    if (e && *e) {
        char *end;
        errno = 0;
        long v = strtol(e, &end, 10);
        if (errno == 0 && *end == 0 && v >= 16 && v <= 1024)
            return (size_t)v << 20;
    }
    return (size_t)RD_COVER_MEM_MB << 20;
}

static void cover_log(const char *book, const char *what)
{
    fprintf(stderr, "kindling-reader: cover: %s: %s\n", book, what);
}

/* An archive entry as text, NULL when absent or too big. */
static char *entry_text(rd_doc_t *d, const char *book, const char *entry)
{
    unsigned char *data;
    size_t len;
    if (rd_doc_archive_read(d, book, entry, &data, &len) != 0)
        return NULL;
    if (len > (size_t)RD_COVER_OPF_MAX << 10 || memchr(data, 0, len)) {
        free(data);
        return NULL;
    }
    return (char *)data;
}

/* EPUB: title/author from the OPF (m may be NULL); the cover image decoded
 * to at most rw x rh and fitted into px (tw x th) (1), or 0. */
static int epub_cover(rd_doc_t *d, const char *book, kl_meta_t *m, uint8_t *px, int rw, int rh,
                      int tw, int th)
{
    char opf_path[512], href[512], entry[512];
    char *container = entry_text(d, book, "META-INF/container.xml");
    if (!container)
        return 0;
    int ok = rd_container_opf(container, opf_path, sizeof opf_path) == 0;
    free(container);
    if (!ok)
        return 0;
    char *opf = entry_text(d, book, opf_path);
    if (!opf)
        return 0;
    if (m && rd_opf_meta(opf, m->title, sizeof m->title, m->author, sizeof m->author) != 0)
        m->title[0] = m->author[0] = 0;
    int have = rd_opf_cover_href(opf, href, sizeof href) == 0 &&
               rd_zip_join(opf_path, href, entry, sizeof entry) == 0;
    free(opf);
    if (!have)
        return 0;
    unsigned char *img;
    size_t len;
    if (rd_doc_archive_read(d, book, entry, &img, &len) != 0)
        return 0;
    uint8_t *gray;
    int w, h;
    int rc = rd_doc_image_gray(d, img, len, rw, rh, &gray, &w, &h);
    free(img);
    if (rc != 0)
        return 0;
    rd_gray_fit(gray, w, h, px, tw, th);
    free(gray);
    return 1;
}

/* The first page with ink, laid out and rendered at rw x rh, fitted into px
 * (tw x th) (1), or 0. */
static int page_cover(rd_doc_t *d, uint8_t *px, int rw, int rh, int tw, int th)
{
    if (rd_doc_layout(d, rw, rh, rd_size_px[0], RD_FACE_LITERATA) != 0)
        return 0;
    size_t n = (size_t)rw * rh;
    uint8_t *page = malloc(n);
    if (!page)
        return 0;
    rd_loc_t loc = {0, 0};
    int found = 0;
    if (!rd_doc_valid(d, loc) && rd_doc_next(d, loc, &loc) != 0)
        goto out;
    for (int tries = 0; tries <= RD_COVER_SKIP_BLANK; tries++) {
        if (rd_doc_render(d, loc, page, rw, rh) == 0 &&
            !rd_gray_blank(page, n)) {
            found = 1;
            break;
        }
        if (rd_doc_next(d, loc, &loc) != 0)
            break;
    }
    if (found)
        rd_gray_fit(page, rw, rh, px, tw, th);
out:
    free(page);
    return found;
}

/* Both helpers: arguments, nice 19, MuPDF quiet + capped, OUTDIR writable.
 * 0 or RD_COVER_FAIL. */
static int helper_setup(const char *book, const char *outdir)
{
    struct stat st;
    if (!book || !*book || !outdir || !*outdir) {
        fprintf(stderr, "kindling-reader: cover: bad arguments\n");
        return RD_COVER_FAIL;
    }
    if (setpriority(PRIO_PROCESS, 0, RD_COVER_NICE) != 0)
        fprintf(stderr, "kindling-reader: cover: setpriority: %s\n", strerror(errno));
    rd_doc_quiet_mupdf(1);
    rd_doc_quiet_errors(1);
    rd_doc_mem_limit(mem_cap());
    if (stat(outdir, &st) != 0 || !S_ISDIR(st.st_mode) || access(outdir, W_OK | X_OK) != 0) {
        cover_log(outdir, "not a writable directory");
        return RD_COVER_FAIL;
    }
    return 0;
}

int rd_cover_run(const char *book, const char *outdir)
{
    int rc = helper_setup(book, outdir);
    if (rc != 0)
        return rc;
    rd_key_t key;
    if (rd_book_key(book, &key) != 0) {
        cover_log(book, "cannot read");
        return RD_COVER_OPEN;
    }
    char err[256];
    rd_doc_t *d = rd_doc_open(book, err, sizeof err);
    if (!d) {
        cover_log(book, err);
        return RD_COVER_OPEN;
    }

    kl_meta_t m;
    memset(&m, 0, sizeof m);
    uint8_t px[KL_COVER_W * KL_COVER_H];
    int epub = kl_format_of(book) == KL_FMT_EPUB;
    if (epub)
        m.cover = epub_cover(d, book, &m, px, RD_COVER_RENDER_W, RD_COVER_RENDER_H, KL_COVER_W,
                             KL_COVER_H);
    if (!m.title[0])
        rd_doc_meta(d, "info:Title", m.title, sizeof m.title);
    if (!m.author[0])
        rd_doc_meta(d, "info:Author", m.author, sizeof m.author);
    if (!m.cover)
        m.cover = page_cover(d, px, RD_COVER_RENDER_W, RD_COVER_RENDER_H, KL_COVER_W, KL_COVER_H);
    rd_doc_close(d);
    if (!m.cover && rd_doc_mem_hit())
        cover_log(book, "memory limit reached, no cover");
    kl_field_clean(m.title);
    kl_field_clean(m.author);

    char pgm[PATH_MAX], meta[PATH_MAX], text[1024];
    if (kl_snprintf(pgm, sizeof pgm, "%s/%s.pgm", outdir, key.hex) != 0 ||
        kl_snprintf(meta, sizeof meta, "%s/%s.meta", outdir, key.hex) != 0 ||
        kl_meta_format(&m, text, sizeof text) != 0) {
        cover_log(outdir, "path too long");
        return RD_COVER_FAIL;
    }
    if (m.cover && rd_pgm_save(pgm, px, KL_COVER_W, KL_COVER_H) != 0) {
        cover_log(pgm, "cannot write");
        return RD_COVER_FAIL;
    }
    if (!m.cover && unlink(pgm) != 0 && errno != ENOENT) {
        cover_log(pgm, "cannot remove stale cover");
        return RD_COVER_FAIL;
    }
    /* Last: the .meta marks the book done. */
    if (kl_write_file_atomic(meta, text, strlen(text)) != 0) {
        cover_log(meta, "cannot write");
        if (m.cover)
            unlink(pgm);
        return RD_COVER_FAIL;
    }
    return RD_COVER_OK;
}

int rd_sleep_cover_run(const char *book, const char *outdir)
{
    int rc = helper_setup(book, outdir);
    if (rc != 0)
        return rc;
    rd_key_t key;
    if (rd_book_key(book, &key) != 0) {
        cover_log(book, "cannot read");
        return RD_COVER_OPEN;
    }
    char pgm[PATH_MAX];
    if (kl_snprintf(pgm, sizeof pgm, "%s/%s-sleep.pgm", outdir, key.hex) != 0) {
        cover_log(outdir, "path too long");
        return RD_COVER_FAIL;
    }
    char err[256];
    rd_doc_t *d = rd_doc_open(book, err, sizeof err);
    if (!d) {
        cover_log(book, err);
        return RD_COVER_OPEN;
    }
    const int w = RD_SLEEP_COVER_W, h = RD_SLEEP_COVER_H;
    uint8_t *px = malloc((size_t)w * h);
    int have = 0;
    if (px && kl_format_of(book) == KL_FMT_EPUB)
        have = epub_cover(d, book, NULL, px, w, h, w, h);
    if (px && !have)
        have = page_cover(d, px, w, h, w, h);
    rd_doc_close(d);
    rc = RD_COVER_OK;
    if (!have) {
        cover_log(book, rd_doc_mem_hit() ? "memory limit reached, no sleep cover" : "no sleep cover");
    } else if (rd_pgm_save(pgm, px, w, h) != 0) {
        cover_log(pgm, "cannot write");
        rc = RD_COVER_FAIL;
    }
    free(px);
    return rc;
}
