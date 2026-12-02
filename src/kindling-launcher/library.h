/*
 * library.h — find readable books under the storage root (pure filesystem
 * code, unit-tested).
 *
 * Scan rules:
 *   - <root> and <root>/documents (where the stock Kindle keeps books) are
 *     scanned recursively, up to KL_LIB_MAX_DEPTH directory levels below
 *     each (so documents/ gets its full depth too).
 *   - Hidden entries (".*") and these top-level directories are skipped:
 *     kindling (our system files), system (stock system files), extensions
 *     (KUAL), documents (scanned separately).
 *   - Symlinks are never followed; only regular files count.
 *   - At most KL_LIB_MAX_BOOKS entries (the rest is ignored, `truncated` set).
 *   - Sorted by kl_book_cmp: opened books (read_at set) first, most recently
 *     read first; then the others, newest file (mtime) first; ties in natural
 *     order (kl_natcmp) of the displayed title, then by path. The scan itself
 *     knows no keys: kl_library_recency (covers_attach) fills read_at.
 *   - A book's shelf is the folder directly inside documents/ (NULL = none).
 */
#ifndef KL_LIBRARY_H
#define KL_LIBRARY_H

#include "util.h"
#include <stdint.h>

#define KL_LIB_MAX_DEPTH 3
#define KL_LIB_MAX_BOOKS 5000

typedef enum { KL_COVER_UNKNOWN = 0, KL_COVER_QUEUED, KL_COVER_READY, KL_COVER_NONE } kl_cover_state_t;

typedef struct {
    char *path;        /* absolute path (malloc'd) */
    const char *name;  /* points into path: the base name */
    char *dir;         /* directory relative to root ("" for top level) */
    uint64_t size;
    kl_format_t fmt;
    int64_t mtime;
    char *shelf;       /* folder directly inside documents/, NULL = unshelved */
    char *title, *author; /* from the cover helper, NULL = unknown */
    char key[17];      /* "" = not computed yet */
    int64_t read_at;   /* last read (kl_book_read_at), 0 = never opened */
    kl_cover_state_t cover;
    unsigned char cover_dirty; /* cover/title changed since Home last drew it */
} kl_book_t;

typedef struct {
    kl_book_t *v;
    int n, cap;
    int truncated;
} kl_booklist_t;

/* Scan root (an existing absolute directory). Replaces the list contents.
 * Returns the number of books (0 on an unreadable root, never fails). */
int kl_library_scan(const char *root, kl_booklist_t *list);
void kl_library_free(kl_booklist_t *list);
/* Sort books by kl_book_cmp (exposed for tests). */
void kl_library_sort(kl_booklist_t *list);
/* qsort order: read_at != 0 first (read_at descending), then mtime descending,
 * then kl_natcmp of kl_book_display, then path. */
int kl_book_cmp(const kl_book_t *x, const kl_book_t *y);
/* When the book was last read, 0 = never opened: the mtime of
 * <root>/kindling/reader/<key>.pos (kindling-reader; needs b->key). One stat. */
int64_t kl_book_read_at(const kl_book_t *b, const char *root);
/* kl_book_read_at for every book (no sort). */
void kl_library_recency(kl_booklist_t *list, const char *root);
/* Add one entry (exposed for tests). 0 / -1 (full or OOM). */
int kl_library_add(kl_booklist_t *list, const char *path, const char *reldir,
                   uint64_t size, int64_t mtime, kl_format_t fmt);
/* 1 + name if reldir is documents/<S>[/...], else 0. */
int kl_shelf_of(const char *reldir, char *out, size_t n);
/* Title, else the file name without its extension (written to buf). */
const char *kl_book_display(const kl_book_t *b, char *buf, size_t n);
/* Set title/author ("" -> NULL). 0 / -1 (OOM). */
int kl_book_set_meta(kl_book_t *b, const char *title, const char *author);
/* Title, author or file name contains the trimmed query; "" matches all. */
int kl_book_matches(const kl_book_t *b, const char *query);
/* Index of the book with this path, or -1. */
int kl_library_find(const kl_booklist_t *l, const char *path);

typedef struct { int *v; int n, cap; } kl_view_t;
/* Indices of books on `shelf` (NULL + unshelved=0: all books; NULL + unshelved=1:
 * books with no shelf) that match query, in list order. Returns n or -1. */
int kl_library_filter(const kl_booklist_t *l, const char *shelf, int unshelved,
                      const char *query, kl_view_t *out);
void kl_view_free(kl_view_t *v);

typedef struct { char **name; int *count; int n; int unshelved; } kl_shelves_t;
/* Folders directly inside <root>/documents (no hidden or symlinks),
 * natural order, with their book counts from l; unshelved = books with no shelf.
 * A missing documents/ gives n = 0. Returns n or -1 (OOM). */
int kl_shelves_load(const char *root, const kl_booklist_t *l, kl_shelves_t *out);
void kl_shelves_free(kl_shelves_t *s);

#endif
