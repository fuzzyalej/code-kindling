/*
 * library.h — find readable books under the storage root (pure filesystem
 * code, unit-tested).
 *
 * Scan rules:
 *   - <root> and <root>/documents (where the stock Kindle keeps books) are
 *     scanned recursively, up to KL_LIB_MAX_DEPTH directory levels below
 *     each (so documents/ gets its full depth too).
 *   - Hidden entries (".*"), KOReader sidecars ("*.sdr"), and these top-level
 *     directories are skipped: kindling (our system files), system (Amazon
 *     internals), extensions (KUAL), koreader (a stock-side KOReader
 *     install), documents (scanned separately).
 *   - Symlinks are never followed; only regular files count.
 *   - At most KL_LIB_MAX_BOOKS entries (the rest is ignored, `truncated` set).
 *   - Sorted case-insensitively by file name, then by path.
 */
#ifndef KL_LIBRARY_H
#define KL_LIBRARY_H

#include "util.h"
#include <stdint.h>

#define KL_LIB_MAX_DEPTH 3
#define KL_LIB_MAX_BOOKS 5000

typedef struct {
    char *path;        /* absolute path (malloc'd) */
    const char *name;  /* points into path: the base name */
    char *dir;         /* directory relative to root ("" for top level) */
    uint64_t size;
    kl_format_t fmt;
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
/* Sort books (exposed for tests). */
void kl_library_sort(kl_booklist_t *list);
/* Add one entry (exposed for tests). 0 / -1 (full or OOM). */
int kl_library_add(kl_booklist_t *list, const char *path, const char *reldir,
                   uint64_t size, kl_format_t fmt);

#endif
