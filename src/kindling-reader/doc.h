/* Document layer of kindling-reader over MuPDF 1.22: open, layout, chapter
 * and page walking, rendering to 8-bit gray, title, outline, page counts.
 *
 * One fz_context per document; every MuPDF call runs inside fz_try and
 * errors are logged (stderr) and returned as -1 / NULL.
 *
 * EPUB fonts come only from the @font-face rules of rd_user_css(face,
 * rd_font_dir(), ...) (absolute paths). Saved positions are rd_pos_t
 * (chapter, page, chfrac; store.h), not fz_bookmark.
 *
 * Layout rules (reflowable documents). MuPDF 1.22 caches each parsed EPUB
 * chapter with the user CSS in force when it was parsed, keyed only by
 * (document, chapter). Therefore:
 *  - rd_doc_layout must come first: before it, chapter_pages/count_all/toc/
 *    render return -1, valid returns 0, next/prev return 1;
 *  - layout happens once per rd_doc_t: a second rd_doc_layout with the same
 *    arguments is a no-op (0), with any different w/h/size/face it fails
 *    (-1). Change size or face with rd_doc_close + rd_doc_open +
 *    rd_doc_layout.
 * Fixed-layout documents (PDF, CBZ) have no such state: every call works
 * without a layout and rd_doc_layout is always a no-op (0). */
#ifndef KINDLING_READER_DOC_H
#define KINDLING_READER_DOC_H

#include <stddef.h>
#include <stdint.h>

#include "style.h"

typedef struct rd_doc rd_doc_t;
typedef struct { int chapter, page; } rd_loc_t;
/* loc: where the entry's file starts (fragment ignored, no layout needed);
 * uri: the link as in the outline (with #fragment), NULL if none. Resolve
 * the fragment with rd_doc_toc_resolve when the user picks the entry. */
typedef struct { char *title, *uri; int depth; rd_loc_t loc; } rd_toc_entry_t;
typedef struct { rd_toc_entry_t *v; int n; } rd_toc_t;

#define RD_TOC_MAX_DEPTH 1    /* depth 0 and 1 are listed */
#define RD_STORE_MB_DEFAULT 24 /* spike: VmHWM 33 MB on War and Peace */

/* quiet != 0: drop MuPDF's own warnings/errors (KINDLING_DEBUG chatter)
 * for the rest of the process; failures are still reported by doc.c. The
 * page-count helper uses it: the reader already logged them for the book. */
void rd_doc_quiet_mupdf(int quiet);
/* quiet != 0: doc.c's own error lines (MuPDF exceptions it catches) are
 * dropped for the rest of the process; return values are unchanged. The
 * cover helper uses it: it logs one line of its own. */
void rd_doc_quiet_errors(int quiet);
/* bytes != 0: documents opened from now on allocate through a counting
 * allocator that fails (MuPDF throws, after emptying its store) once the
 * process's live MuPDF bytes would exceed bytes; 0: no cap (default). The
 * count is process-wide: meant for one-document helpers. rd_doc_mem_hit:
 * 1 once an allocation has been refused. */
void rd_doc_mem_limit(size_t bytes);
int rd_doc_mem_hit(void);
/* $KINDLING_READER_STORE_MB (4..128) else RD_STORE_MB_DEFAULT, in bytes. */
size_t rd_doc_store_bytes(void);
/* NULL + message in err on failure. */
rd_doc_t *rd_doc_open(const char *path, char *err, size_t errn);
void rd_doc_close(rd_doc_t *d);
int rd_doc_reflowable(const rd_doc_t *d);
/* User CSS for face + fz_layout_document(w, h, size_px): 1 CSS px = 1 screen
 * pixel. 0 / -1 (also -1 for a different second layout, see above);
 * fixed layout: no-op (0). */
int rd_doc_layout(rd_doc_t *d, int w, int h, int size_px, rd_face_t face);
int rd_doc_chapters(rd_doc_t *d);                    /* -1 on error */
/* -1 on error; a chapter that fails to count stays -1 for this rd_doc_t
 * (not retried) and next/prev step over it. */
int rd_doc_chapter_pages(rd_doc_t *d, int chapter);
int rd_doc_next(rd_doc_t *d, rd_loc_t cur, rd_loc_t *out); /* 0 moved, 1 at end (out = cur) */
int rd_doc_prev(rd_doc_t *d, rd_loc_t cur, rd_loc_t *out); /* 0 moved, 1 at start (out = cur) */
/* next/prev from an invalid cur: chapter out of range -> 1 (out = cur);
 * otherwise 0 with a valid out, or 1 when there is nothing to move to. */
int rd_doc_valid(rd_doc_t *d, rd_loc_t loc);         /* 1 / 0 */
/* Page count of chapter if already counted under the current layout, else -1.
 * Never counts (cheap; lets callers and tests see what is paginated). */
int rd_doc_cached_pages(const rd_doc_t *d, int chapter);
/* MuPDF calls made so far that can parse or lay out a chapter (page counts,
 * page loads, fragment resolves); for tests and timing logs. */
int rd_doc_chapter_loads(const rd_doc_t *d);
/* gray: w*h bytes, stride w; white-filled first. Reflowable pages render 1:1,
 * fixed-layout pages scaled by min(w/pw, h/ph) and centred. 0 / -1. */
int rd_doc_render(rd_doc_t *d, rd_loc_t loc, uint8_t *gray, int w, int h);
/* Metadata key (fz_lookup_metadata, e.g. "info:Title", "info:Author"),
 * leading/trailing white space trimmed: 1 found non-empty, 0 none, -1 error. */
int rd_doc_meta(rd_doc_t *d, const char *key, char *buf, size_t n);
/* Read the zip entry `entry` of the file at path with d's context
 * (fz_open_archive). *data malloc'd, NUL-terminated (not counted in *len).
 * 0 / -1. */
int rd_doc_archive_read(rd_doc_t *d, const char *path, const char *entry,
                        unsigned char **data, size_t *len);
/* Decode an image (any format MuPDF knows) to 8-bit gray no larger than
 * maxw x maxh: drawn through MuPDF's draw device at the fitted size, so the
 * codec decodes subsampled where it can (JPEG), then it is scaled down;
 * aspect kept, never enlarged, transparency over white. *gray malloc'd,
 * stride *w. 0 / -1. */
int rd_doc_image_gray(rd_doc_t *d, const unsigned char *data, size_t len, int maxw, int maxh,
                      uint8_t **gray, int *w, int *h);
/* info:Title, else the file name without directory and extension. */
void rd_doc_title(rd_doc_t *d, const char *path, char *buf, size_t n);
/* Flattened outline (depth <= RD_TOC_MAX_DEPTH); n = 0 when none. 0 / -1.
 * Free with rd_toc_free. Cheap: no chapter is parsed or laid out (EPUB
 * links are resolved with the #fragment stripped -> chapter, page 0; Gutenberg
 * books have a fragment on every link). Entries whose file does not resolve
 * are dropped. Fixed layout: loc is the exact page. */
int rd_doc_toc(rd_doc_t *d, rd_toc_t *out);
/* Exact location of an entry the user picked: resolves e->uri with its
 * fragment (lays out that one chapter). 0, or -1 with *out = e->loc (no
 * fragment target found, error, or before the layout). out->page is not
 * clamped. */
int rd_doc_toc_resolve(rd_doc_t *d, const rd_toc_entry_t *e, rd_loc_t *out);
void rd_toc_free(rd_toc_t *t);
/* Internal links of a page: screen rectangle (half-open, px, the transform
 * of rd_doc_render at w x h) and the link URI as MuPDF reports it.
 * resolved/to: a cache for the caller (rd_doc_links sets them to 0):
 * 0 not tried yet, 1 resolves to `to`, -1 does not resolve. */
typedef struct {
    int x0, y0, x1, y1;
    char *uri;
    int resolved;
    rd_loc_t to;
} rd_link_t;
typedef struct { rd_link_t *v; int n; } rd_links_t;
/* The internal links on page loc (fz_load_links): external ones (a URI
 * scheme: http:, mailto:, ...) are dropped. 0 (n may be 0), or -1 with an
 * empty *out (invalid loc, before the layout, error). Free with
 * rd_links_free. */
int rd_doc_links(rd_doc_t *d, rd_loc_t loc, int w, int h, rd_links_t *out);
void rd_links_free(rd_links_t *l);
/* Where an internal link URI points (fz_resolve_link; an EPUB #fragment
 * lays out the target chapter). 0, or -1 (external, unresolvable, before
 * the layout). out->page is not clamped. */
int rd_doc_link_resolve(rd_doc_t *d, const char *uri, rd_loc_t *out);
/* Per-chapter page counts into pages[0..max-1] (fills what fits); a chapter
 * that fails to count is -1 and the others are still counted. Returns
 * nchapters, or -1 only for no document / before the layout. Entries can
 * therefore be negative: callers summing totals must skip them. */
int rd_doc_count_all(rd_doc_t *d, int *pages, int max);

#endif
