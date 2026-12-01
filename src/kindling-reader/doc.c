/* Document layer of kindling-reader over MuPDF 1.22 (see doc.h). */
#include "doc.h"

#include <errno.h>
#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <mupdf/fitz.h>

#define PAGES_UNKNOWN (-1)
#define PAGES_FAILED (-2) /* counting threw; not retried for this document */

struct rd_doc {
    fz_context *ctx;
    fz_document *doc;
    int reflowable;
    int nchapters;
    int *pages; /* per-chapter page counts of the layout, or PAGES_* */
    /* Reflowable only: set by the first successful rd_doc_layout. */
    int laid_out, lw, lh, lsize;
    rd_face_t lface;
    int loads; /* rd_doc_chapter_loads */
};

/* rd_doc_quiet_errors: the cover helper reports its own one-line failures. */
static int g_errors_quiet;

void rd_doc_quiet_errors(int quiet)
{
    g_errors_quiet = quiet;
}

static void log_caught(fz_context *ctx, const char *what)
{
    if (g_errors_quiet)
        return;
    fprintf(stderr, "kindling-reader: %s: %s\n", what, fz_caught_message(ctx));
}

/* MuPDF's own warnings and errors (e.g. "unknown epub version: 3.0") go
 * to stderr only with KINDLING_DEBUG=1; failures we act on are reported by
 * log_caught / the caller anyway. */
static int g_mupdf_quiet;

void rd_doc_quiet_mupdf(int quiet)
{
    g_mupdf_quiet = quiet;
}

static void mupdf_message(void *user, const char *msg)
{
    if (g_mupdf_quiet)
        return;
    const char *e = getenv("KINDLING_DEBUG");
    if (e && *e && strcmp(e, "0") != 0)
        fprintf(stderr, "kindling-reader: mupdf %s: %s\n", (const char *)user, msg);
}

/* Chapters may be parsed: MuPDF 1.22 keeps each parsed EPUB chapter (store
 * key: doc + chapter) with the user CSS in force at parse time, so nothing
 * may parse one before the layout has set our CSS. Fixed layout: always. */
static int ready(const rd_doc_t *d)
{
    return d && (d->laid_out || !d->reflowable);
}

size_t rd_doc_store_bytes(void)
{
    const char *e = getenv("KINDLING_READER_STORE_MB");
    if (e && *e) {
        char *end;
        errno = 0;
        long v = strtol(e, &end, 10);
        if (errno == 0 && *end == 0 && v >= 4 && v <= 128)
            return (size_t)v << 20;
    }
    return (size_t)RD_STORE_MB_DEFAULT << 20;
}

/* ---- memory cap (rd_doc_mem_limit) ---------------------------------------- */

/* Each block carries its size in a header (MEM_HDR keeps the alignment of
 * malloc), so free and realloc know how many live bytes they release. */
#define MEM_HDR 16
static size_t g_mem_limit, g_mem_live;
static int g_mem_hit;

static void *cap_malloc(void *user, size_t n)
{
    (void)user;
    if (n > g_mem_limit - g_mem_live || n > SIZE_MAX - MEM_HDR) {
        g_mem_hit = 1;
        return NULL;
    }
    unsigned char *p = malloc(n + MEM_HDR);
    if (!p)
        return NULL;
    memcpy(p, &n, sizeof n);
    g_mem_live += n;
    return p + MEM_HDR;
}

static void cap_free(void *user, void *ptr)
{
    (void)user;
    if (!ptr)
        return;
    unsigned char *p = (unsigned char *)ptr - MEM_HDR;
    size_t n;
    memcpy(&n, p, sizeof n);
    g_mem_live -= n;
    free(p);
}

static void *cap_realloc(void *user, void *ptr, size_t n)
{
    if (!ptr)
        return cap_malloc(user, n);
    if (n == 0) {
        cap_free(user, ptr);
        return NULL;
    }
    unsigned char *p = (unsigned char *)ptr - MEM_HDR;
    size_t old;
    memcpy(&old, p, sizeof old);
    if ((n > old && n - old > g_mem_limit - g_mem_live) || n > SIZE_MAX - MEM_HDR) {
        g_mem_hit = 1;
        return NULL;
    }
    unsigned char *q = realloc(p, n + MEM_HDR);
    if (!q)
        return NULL;
    memcpy(q, &n, sizeof n);
    g_mem_live = g_mem_live - old + n;
    return q + MEM_HDR;
}

static const fz_alloc_context cap_alloc = {NULL, cap_malloc, cap_realloc, cap_free};

void rd_doc_mem_limit(size_t bytes)
{
    g_mem_limit = bytes;
}

int rd_doc_mem_hit(void)
{
    return g_mem_hit;
}

static void set_err(char *err, size_t errn, const char *msg)
{
    if (err && errn > 0)
        snprintf(err, errn, "%s", msg && *msg ? msg : "unknown error");
}

rd_doc_t *rd_doc_open(const char *path, char *err, size_t errn)
{
    if (err && errn > 0)
        err[0] = 0;
    if (!path || !*path) {
        set_err(err, errn, "no path");
        return NULL;
    }
    rd_doc_t *d = calloc(1, sizeof *d);
    if (!d) {
        set_err(err, errn, "out of memory");
        return NULL;
    }
    d->ctx = fz_new_context(g_mem_limit ? &cap_alloc : NULL, NULL, rd_doc_store_bytes());
    if (!d->ctx) {
        set_err(err, errn, "cannot create MuPDF context");
        free(d);
        return NULL;
    }
    fz_context *ctx = d->ctx;
    fz_set_warning_callback(ctx, mupdf_message, (void *)"warning");
    fz_set_error_callback(ctx, mupdf_message, (void *)"error");
    int ok = 0;
    fz_var(ok);
    fz_try(ctx) {
        fz_register_document_handlers(ctx);
        d->doc = fz_open_document(ctx, path);
        d->reflowable = fz_is_document_reflowable(ctx, d->doc);
        d->nchapters = fz_count_chapters(ctx, d->doc);
        ok = 1;
    }
    fz_catch(ctx) {
        log_caught(ctx, path);
        set_err(err, errn, fz_caught_message(ctx));
    }
    if (ok && d->nchapters > 0) {
        d->pages = malloc((size_t)d->nchapters * sizeof *d->pages);
        if (!d->pages) {
            set_err(err, errn, "out of memory");
            ok = 0;
        } else {
            for (int i = 0; i < d->nchapters; i++)
                d->pages[i] = PAGES_UNKNOWN;
        }
    } else if (ok) {
        set_err(err, errn, "document has no pages");
        ok = 0;
    }
    if (!ok) {
        rd_doc_close(d);
        return NULL;
    }
    return d;
}

void rd_doc_close(rd_doc_t *d)
{
    if (!d)
        return;
    if (d->ctx) {
        fz_try(d->ctx)
            fz_drop_document(d->ctx, d->doc);
        fz_catch(d->ctx)
            log_caught(d->ctx, "close");
        fz_drop_context(d->ctx);
    }
    free(d->pages);
    free(d);
}

int rd_doc_reflowable(const rd_doc_t *d)
{
    return d ? d->reflowable : 0;
}

int rd_doc_layout(rd_doc_t *d, int w, int h, int size_px, rd_face_t face)
{
    if (!d || w <= 0 || h <= 0 || size_px <= 0)
        return -1;
    if (!d->reflowable)
        return 0;
    if (d->laid_out) {
        if (w == d->lw && h == d->lh && size_px == d->lsize && face == d->lface)
            return 0;
        fprintf(stderr, "kindling-reader: layout change needs close + open + layout\n");
        return -1;
    }
    char css[4096];
    if (rd_user_css(face, rd_font_dir(), css, sizeof css) != 0) {
        fprintf(stderr, "kindling-reader: user CSS too long\n");
        return -1;
    }
    fz_context *ctx = d->ctx;
    int rc = -1;
    fz_var(rc);
    fz_try(ctx) {
        fz_set_user_css(ctx, css);
        fz_layout_document(ctx, d->doc, (float)w, (float)h, (float)size_px);
        rc = 0;
    }
    fz_catch(ctx)
        log_caught(ctx, "layout");
    for (int i = 0; i < d->nchapters; i++)
        d->pages[i] = PAGES_UNKNOWN;
    if (rc == 0) {
        d->laid_out = 1;
        d->lw = w;
        d->lh = h;
        d->lsize = size_px;
        d->lface = face;
    }
    return rc;
}

int rd_doc_chapters(rd_doc_t *d)
{
    return d ? d->nchapters : -1;
}

int rd_doc_chapter_loads(const rd_doc_t *d)
{
    return d ? d->loads : 0;
}

int rd_doc_cached_pages(const rd_doc_t *d, int chapter)
{
    if (!d || chapter < 0 || chapter >= d->nchapters || d->pages[chapter] < 0)
        return -1;
    return d->pages[chapter];
}

int rd_doc_chapter_pages(rd_doc_t *d, int chapter)
{
    if (!ready(d) || chapter < 0 || chapter >= d->nchapters)
        return -1;
    if (d->pages[chapter] >= 0)
        return d->pages[chapter];
    if (d->pages[chapter] == PAGES_FAILED)
        return -1;
    fz_context *ctx = d->ctx;
    int n = -1;
    fz_var(n);
    d->loads++;
    fz_try(ctx)
        n = fz_count_chapter_pages(ctx, d->doc, chapter);
    fz_catch(ctx) {
        log_caught(ctx, "count pages");
        n = -1;
    }
    d->pages[chapter] = n >= 0 ? n : PAGES_FAILED;
    return n >= 0 ? n : -1;
}

int rd_doc_valid(rd_doc_t *d, rd_loc_t loc)
{
    if (!ready(d) || loc.chapter < 0 || loc.chapter >= d->nchapters || loc.page < 0)
        return 0;
    return loc.page < rd_doc_chapter_pages(d, loc.chapter);
}

int rd_doc_next(rd_doc_t *d, rd_loc_t cur, rd_loc_t *out)
{
    *out = cur;
    if (!ready(d) || cur.chapter < 0 || cur.chapter >= d->nchapters)
        return 1;
    int n = rd_doc_chapter_pages(d, cur.chapter);
    if (n > 0 && cur.page + 1 < n) {
        out->page = cur.page < 0 ? 0 : cur.page + 1;
        return 0;
    }
    for (int c = cur.chapter + 1; c < d->nchapters; c++) {
        if (rd_doc_chapter_pages(d, c) > 0) {
            out->chapter = c;
            out->page = 0;
            return 0;
        }
    }
    return 1;
}

int rd_doc_prev(rd_doc_t *d, rd_loc_t cur, rd_loc_t *out)
{
    *out = cur;
    if (!ready(d) || cur.chapter < 0 || cur.chapter >= d->nchapters)
        return 1;
    int n = rd_doc_chapter_pages(d, cur.chapter);
    if (n > 0 && cur.page > 0) {
        out->page = (cur.page > n ? n : cur.page) - 1;
        return 0;
    }
    for (int c = cur.chapter - 1; c >= 0; c--) {
        int pn = rd_doc_chapter_pages(d, c);
        if (pn > 0) {
            out->chapter = c;
            out->page = pn - 1;
            return 0;
        }
    }
    return 1;
}

/* Page space -> the w x h screen: identity for reflowable pages (1 CSS px =
 * 1 pixel), fixed-layout pages scaled by min(w/pw, h/ph) and centred.
 * Throws for an empty fixed-layout page. */
static fz_matrix page_ctm(rd_doc_t *d, fz_page *page, int w, int h)
{
    fz_context *ctx = d->ctx;
    if (d->reflowable)
        return fz_identity;
    fz_rect b = fz_bound_page(ctx, page);
    float pw = b.x1 - b.x0, ph = b.y1 - b.y0;
    if (pw <= 0 || ph <= 0)
        fz_throw(ctx, FZ_ERROR_GENERIC, "empty page");
    float s = (float)w / pw;
    if ((float)h / ph < s)
        s = (float)h / ph;
    float ox = ((float)w - pw * s) / 2, oy = ((float)h - ph * s) / 2;
    return fz_concat(fz_scale(s, s), fz_translate(ox - b.x0 * s, oy - b.y0 * s));
}

int rd_doc_render(rd_doc_t *d, rd_loc_t loc, uint8_t *gray, int w, int h)
{
    if (!d || !gray || w <= 0 || h <= 0)
        return -1;
    memset(gray, 0xff, (size_t)w * (size_t)h);
    if (!rd_doc_valid(d, loc))
        return -1;
    fz_context *ctx = d->ctx;
    fz_page *page = NULL;
    fz_pixmap *pix = NULL;
    fz_device *dev = NULL;
    int rc = -1;
    fz_var(rc);
    fz_var(page);
    fz_var(pix);
    fz_var(dev);
    d->loads++;
    fz_try(ctx) {
        page = fz_load_chapter_page(ctx, d->doc, loc.chapter, loc.page);
        fz_matrix ctm = page_ctm(d, page, w, h);
        pix = fz_new_pixmap_with_data(ctx, fz_device_gray(ctx), w, h, NULL, 0, w, gray);
        dev = fz_new_draw_device(ctx, fz_identity, pix);
        fz_run_page(ctx, page, dev, ctm, NULL);
        fz_close_device(ctx, dev);
        rc = 0;
    }
    fz_always(ctx) {
        fz_drop_device(ctx, dev);
        fz_drop_pixmap(ctx, pix);
        fz_drop_page(ctx, page);
    }
    fz_catch(ctx) {
        log_caught(ctx, "render");
        memset(gray, 0xff, (size_t)w * (size_t)h);
    }
    return rc;
}

/* fz_lookup_metadata in fz_try, in its own function: no caller locals live
 * across the setjmp (the cross gcc's -Wclobbered flagged rd_doc_title's
 * path argument). */
static int lookup_title(rd_doc_t *d, char *meta, int n)
{
    int got = -1;
    meta[0] = 0;
    fz_var(got);
    fz_try(d->ctx)
        got = fz_lookup_metadata(d->ctx, d->doc, FZ_META_INFO_TITLE, meta, n);
    fz_catch(d->ctx) {
        log_caught(d->ctx, "title");
        got = -1;
    }
    return got;
}

void rd_doc_title(rd_doc_t *d, const char *path, char *buf, size_t n)
{
    if (!buf || n == 0)
        return;
    buf[0] = 0;
    if (d) {
        char meta[512];
        int got = lookup_title(d, meta, (int)sizeof meta);
        const char *t = meta;
        while (*t == ' ' || *t == '\t' || *t == '\n' || *t == '\r')
            t++;
        if (got > 0 && *t) {
            snprintf(buf, n, "%s", t);
            return;
        }
    }
    if (!path)
        return;
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    const char *dot = strrchr(base, '.');
    size_t len = (dot && dot != base) ? (size_t)(dot - base) : strlen(base);
    snprintf(buf, n, "%.*s", (int)len, base);
}

static int lookup_meta(rd_doc_t *d, const char *key, char *buf, int n)
{
    int got = -1;
    buf[0] = 0;
    fz_var(got);
    fz_try(d->ctx)
        got = fz_lookup_metadata(d->ctx, d->doc, key, buf, n);
    fz_catch(d->ctx) {
        log_caught(d->ctx, "metadata");
        got = -2;
    }
    return got;
}

int rd_doc_meta(rd_doc_t *d, const char *key, char *buf, size_t n)
{
    if (!buf || n == 0)
        return -1;
    buf[0] = 0;
    if (!d || !key)
        return -1;
    int got = lookup_meta(d, key, buf, n > INT_MAX ? INT_MAX : (int)n);
    if (got == -2) {
        buf[0] = 0;
        return -1;
    }
    if (got <= 0) {
        buf[0] = 0;
        return 0;
    }
    char *t = buf;
    while (*t == ' ' || *t == '\t' || *t == '\n' || *t == '\r')
        t++;
    size_t len = strlen(t);
    while (len > 0 && (t[len - 1] == ' ' || t[len - 1] == '\t' || t[len - 1] == '\n' ||
                       t[len - 1] == '\r'))
        len--;
    memmove(buf, t, len);
    buf[len] = 0;
    return len > 0;
}

int rd_doc_archive_read(rd_doc_t *d, const char *path, const char *entry,
                        unsigned char **data, size_t *len)
{
    if (!data || !len)
        return -1;
    *data = NULL;
    *len = 0;
    if (!d || !path || !entry)
        return -1;
    fz_context *ctx = d->ctx;
    fz_archive *arch = NULL;
    fz_buffer *buf = NULL;
    unsigned char *out = NULL;
    size_t n = 0;
    fz_var(arch);
    fz_var(buf);
    fz_var(out);
    fz_var(n);
    fz_try(ctx) {
        arch = fz_open_archive(ctx, path);
        buf = fz_read_archive_entry(ctx, arch, entry);
        unsigned char *p;
        n = fz_buffer_storage(ctx, buf, &p);
        out = malloc(n + 1);
        if (!out)
            fz_throw(ctx, FZ_ERROR_GENERIC, "out of memory");
        if (n)
            memcpy(out, p, n);
        out[n] = 0;
    }
    fz_always(ctx) {
        fz_drop_buffer(ctx, buf);
        fz_drop_archive(ctx, arch);
    }
    fz_catch(ctx) {
        log_caught(ctx, entry);
        free(out);
        return -1;
    }
    *data = out;
    *len = n;
    return 0;
}

int rd_doc_image_gray(rd_doc_t *d, const unsigned char *data, size_t len, int maxw, int maxh,
                      uint8_t **gray, int *w, int *h)
{
    if (!gray || !w || !h)
        return -1;
    *gray = NULL;
    *w = *h = 0;
    if (!d || !data || len == 0 || maxw <= 0 || maxh <= 0)
        return -1;
    fz_context *ctx = d->ctx;
    fz_buffer *buf = NULL;
    fz_image *img = NULL;
    fz_pixmap *pix = NULL;
    fz_device *dev = NULL;
    uint8_t *out = NULL;
    int tw = 0, th = 0;
    fz_var(buf);
    fz_var(img);
    fz_var(pix);
    fz_var(dev);
    fz_var(out);
    fz_var(tw);
    fz_var(th);
    fz_try(ctx) {
        buf = fz_new_buffer_from_copied_data(ctx, data, len);
        img = fz_new_image_from_buffer(ctx, buf);
        int iw = img->w, ih = img->h;
        if (iw <= 0 || ih <= 0)
            fz_throw(ctx, FZ_ERROR_GENERIC, "empty image");
        /* min(maxw/iw, maxh/ih, 1), in integers */
        long long fw = iw, fh = ih;
        if (fw > maxw) {
            fh = fh * maxw / fw;
            fw = maxw;
        }
        if (fh > maxh) {
            fw = fw * maxh / fh;
            fh = maxh;
        }
        tw = fw < 1 ? 1 : (int)fw;
        th = fh < 1 ? 1 : (int)fh;
        pix = fz_new_pixmap(ctx, fz_device_gray(ctx), tw, th, NULL, 0);
        fz_clear_pixmap_with_value(ctx, pix, 255);
        dev = fz_new_draw_device(ctx, fz_identity, pix);
        fz_fill_image(ctx, dev, img, fz_scale((float)tw, (float)th), 1, fz_default_color_params);
        fz_close_device(ctx, dev);
        out = malloc((size_t)tw * (size_t)th);
        if (!out)
            fz_throw(ctx, FZ_ERROR_GENERIC, "out of memory");
        const unsigned char *s = fz_pixmap_samples(ctx, pix);
        ptrdiff_t stride = fz_pixmap_stride(ctx, pix);
        for (int y = 0; y < th; y++)
            memcpy(out + (size_t)y * (size_t)tw, s + y * stride, (size_t)tw);
    }
    fz_always(ctx) {
        fz_drop_device(ctx, dev);
        fz_drop_pixmap(ctx, pix);
        fz_drop_image(ctx, img);
        fz_drop_buffer(ctx, buf);
    }
    fz_catch(ctx) {
        log_caught(ctx, "image");
        free(out);
        return -1;
    }
    *gray = out;
    *w = tw;
    *h = th;
    return 0;
}

/* ---- outline ------------------------------------------------------------- */

typedef struct {
    rd_toc_t *t;
    int cap;
    int oom;
} toc_acc_t;

/* fz_resolve_link in fz_try; chapter -1 on failure. With a #fragment
 * MuPDF parses and lays out the target chapter (epub_resolve_link); a bare
 * file path only matches the spine. */
static fz_location resolve_uri(rd_doc_t *d, const char *uri)
{
    fz_context *ctx = d->ctx;
    fz_location loc = fz_make_location(-1, -1);
    fz_var(loc);
    fz_try(ctx) {
        if (!fz_is_external_link(ctx, uri)) {
            float x, y;
            loc = fz_resolve_link(ctx, d->doc, uri, &x, &y);
        }
    }
    fz_catch(ctx) {
        log_caught(ctx, "outline link");
        loc = fz_make_location(-1, -1);
    }
    return loc;
}

/* Listing location of an outline item, or chapter -1. Never parses a
 * chapter: the fragment is stripped, giving page 0 of the linked file. */
static fz_location toc_resolve(rd_doc_t *d, fz_outline *o)
{
    fz_location loc = o->page;
    if (loc.chapter >= 0 || !o->uri)
        return loc;
    const char *hash = strchr(o->uri, '#');
    if (!hash)
        return resolve_uri(d, o->uri);
    if (hash == o->uri)
        return fz_make_location(-1, -1);
    char *file = strndup(o->uri, (size_t)(hash - o->uri));
    if (!file)
        return fz_make_location(-1, -1);
    loc = resolve_uri(d, file);
    free(file);
    return loc;
}

int rd_doc_toc_resolve(rd_doc_t *d, const rd_toc_entry_t *e, rd_loc_t *out)
{
    if (!out)
        return -1;
    out->chapter = out->page = -1;
    if (!e)
        return -1;
    *out = e->loc;
    if (!ready(d))
        return -1;
    /* Fixed layout: the listed page is exact; no fragment: page 0 is exact. */
    if (!d->reflowable || !e->uri || !strchr(e->uri, '#'))
        return 0;
    d->loads++;
    fz_location loc = resolve_uri(d, e->uri);
    if (loc.chapter < 0 || loc.chapter >= d->nchapters || loc.page < 0)
        return -1;
    out->chapter = loc.chapter;
    out->page = loc.page;
    return 0;
}

static void toc_add(rd_doc_t *d, toc_acc_t *a, fz_outline *o, int depth)
{
    for (; o && !a->oom; o = o->next) {
        fz_location loc = toc_resolve(d, o);
        if (loc.chapter >= 0 && loc.chapter < d->nchapters && loc.page >= 0) {
            if (a->t->n == a->cap) {
                int cap = a->cap ? a->cap * 2 : 16;
                rd_toc_entry_t *v = realloc(a->t->v, (size_t)cap * sizeof *v);
                if (!v) {
                    a->oom = 1;
                    return;
                }
                a->t->v = v;
                a->cap = cap;
            }
            char *title = strdup(o->title ? o->title : "");
            char *uri = o->uri ? strdup(o->uri) : NULL;
            if (!title || (o->uri && !uri)) {
                free(title);
                free(uri);
                a->oom = 1;
                return;
            }
            rd_toc_entry_t *e = &a->t->v[a->t->n++];
            e->title = title;
            e->uri = uri;
            e->depth = depth;
            e->loc.chapter = loc.chapter;
            e->loc.page = loc.page;
        }
        if (depth < RD_TOC_MAX_DEPTH && o->down)
            toc_add(d, a, o->down, depth + 1);
    }
}

int rd_doc_toc(rd_doc_t *d, rd_toc_t *out)
{
    if (!out)
        return -1;
    out->v = NULL;
    out->n = 0;
    if (!ready(d))
        return -1;
    fz_context *ctx = d->ctx;
    fz_outline *root = NULL;
    int rc = -1;
    fz_var(rc);
    fz_var(root);
    fz_try(ctx) {
        root = fz_load_outline(ctx, d->doc);
        rc = 0;
    }
    fz_catch(ctx)
        log_caught(ctx, "outline");
    if (rc != 0)
        return -1;
    toc_acc_t a = {out, 0, 0};
    toc_add(d, &a, root, 0); /* no chapter parsed; each link in its own fz_try */
    fz_try(ctx)
        fz_drop_outline(ctx, root);
    fz_catch(ctx)
        log_caught(ctx, "outline");
    if (a.oom) {
        rd_toc_free(out);
        return -1;
    }
    return 0;
}

void rd_toc_free(rd_toc_t *t)
{
    if (!t)
        return;
    for (int i = 0; i < t->n; i++) {
        free(t->v[i].title);
        free(t->v[i].uri);
    }
    free(t->v);
    t->v = NULL;
    t->n = 0;
}

int rd_doc_count_all(rd_doc_t *d, int *pages, int max)
{
    if (!ready(d))
        return -1;
    for (int c = 0; c < d->nchapters; c++) {
        int n = rd_doc_chapter_pages(d, c); /* -1 for a chapter that fails */
        if (pages && c < max)
            pages[c] = n;
    }
    return d->nchapters;
}

/* ---- links ---------------------------------------------------------------- */

void rd_links_free(rd_links_t *l)
{
    if (!l)
        return;
    for (int i = 0; i < l->n; i++)
        free(l->v[i].uri);
    free(l->v);
    l->v = NULL;
    l->n = 0;
}

static int clamp_px(float v)
{
    return v < -1e6f ? -1000000 : v > 1e6f ? 1000000 : (int)v;
}

int rd_doc_links(rd_doc_t *d, rd_loc_t loc, int w, int h, rd_links_t *out)
{
    if (!out)
        return -1;
    out->v = NULL;
    out->n = 0;
    if (!d || w <= 0 || h <= 0 || !rd_doc_valid(d, loc))
        return -1;
    fz_context *ctx = d->ctx;
    fz_page *page = NULL;
    fz_link *links = NULL;
    int rc = -1;
    fz_var(page);
    fz_var(links);
    fz_var(rc);
    d->loads++;
    fz_try(ctx) {
        page = fz_load_chapter_page(ctx, d->doc, loc.chapter, loc.page);
        fz_matrix ctm = page_ctm(d, page, w, h);
        links = fz_load_links(ctx, page);
        int n = 0;
        for (fz_link *l = links; l; l = l->next)
            n++;
        if (n > 0) {
            out->v = calloc((size_t)n, sizeof *out->v);
            if (!out->v)
                fz_throw(ctx, FZ_ERROR_GENERIC, "out of memory");
        }
        for (fz_link *l = links; l; l = l->next) {
            if (!l->uri || !*l->uri || fz_is_external_link(ctx, l->uri))
                continue;
            fz_rect r = fz_transform_rect(l->rect, ctm);
            if (fz_is_empty_rect(r))
                continue;
            char *uri = strdup(l->uri);
            if (!uri)
                fz_throw(ctx, FZ_ERROR_GENERIC, "out of memory");
            rd_link_t *e = &out->v[out->n++];
            e->x0 = clamp_px(r.x0);
            e->y0 = clamp_px(r.y0);
            e->x1 = clamp_px(r.x1 + 0.999f);
            e->y1 = clamp_px(r.y1 + 0.999f);
            e->uri = uri;
        }
        rc = 0;
    }
    fz_always(ctx) {
        fz_drop_link(ctx, links);
        fz_drop_page(ctx, page);
    }
    fz_catch(ctx) {
        log_caught(ctx, "links");
        rd_links_free(out);
    }
    return rc;
}

int rd_doc_link_resolve(rd_doc_t *d, const char *uri, rd_loc_t *out)
{
    if (!out)
        return -1;
    out->chapter = out->page = -1;
    if (!ready(d) || !uri || !*uri)
        return -1;
    d->loads++;
    fz_location loc = resolve_uri(d, uri); /* chapter -1 for external links */
    if (loc.chapter < 0 || loc.chapter >= d->nchapters || loc.page < 0)
        return -1;
    out->chapter = loc.chapter;
    out->page = loc.page;
    return 0;
}
