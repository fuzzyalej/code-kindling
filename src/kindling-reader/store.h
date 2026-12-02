/* State store of kindling-reader: book key, reading position, settings and
 * the page-count cache, as small files on the user partition. Pure C. */
#ifndef KINDLING_READER_STORE_H
#define KINDLING_READER_STORE_H

#include <stddef.h>
#include <stdint.h>

#include "style.h"

typedef struct { char hex[17]; } rd_key_t;

uint64_t rd_fnv1a64(uint64_t h, const void *p, size_t n); /* h0 = 0xcbf29ce484222325 */
/* FNV-1a 64 of "<size>:" + first 65536 bytes (content, not path). 0 / -1. */
int rd_book_key(const char *path, rd_key_t *out);
/* "$KINDLING_STORAGE/kindling/reader" (default storage /mnt/storage). 0 / -1. */
int rd_state_dir(char *buf, size_t n);
int rd_state_mkdir(void); /* mkdir -p; 0 / -1 */
/* "$KINDLING_STORAGE/kindling" (default storage /mnt/storage): settings.conf,
 * last-book and covers/ shared with the launcher. 0 / -1. */
int rd_kindling_dir(char *buf, size_t n);

/* chfrac = position inside the chapter, parts per million (0..999999). */
typedef struct { int chapter, page, chfrac, size_idx; rd_face_t face; int layout; } rd_pos_t;
int rd_pos_format(const rd_pos_t *p, char *buf, size_t n); /* 0 / -1 */
int rd_pos_parse(const char *text, rd_pos_t *p);           /* 0 / -1: missing or invalid key */
int rd_pos_load(const rd_key_t *k, rd_pos_t *p);           /* <dir>/<hex>.pos */
int rd_pos_save(const rd_key_t *k, const rd_pos_t *p);
/* Page to open within p->chapter: p->page if layout, size and face all match,
 * else derived from chfrac; clamped to [0, chapter_pages-1]; 0 if no pages. */
int rd_pos_resolve(const rd_pos_t *p, int layout, int size_idx, rd_face_t face,
                   int chapter_pages);
/* page * 1000000 / chapter_pages clamped to [0, 999999]. */
int rd_chfrac(int page, int chapter_pages);

/* <dir>/settings.conf: SIZE=, FACE= (the reader's menu and the launcher's
 * Settings > Reading) and FULL_EVERY= (Settings > Reading only). Two writers:
 * the reader rewrites the file with all three keys it loaded, the launcher
 * changes one key in place (kl_conf_file_set); neither drops the others.
 * full_every: -1 unset/invalid (the default, RD_FULL_EVERY_DEFAULT), 0 never,
 * 1..100 pages. */
#define RD_FULL_EVERY_MAX 100
typedef struct { int size_idx; rd_face_t face; int full_every; } rd_settings_t;
void rd_settings_load(rd_settings_t *s); /* defaults on any error */
/* "SIZE=n\nFACE=f\n" + "FULL_EVERY=n\n" unless full_every is -1; atomic. */
int rd_settings_save(const rd_settings_t *s);

#define RD_PAGES_MAX_ENTRIES 12
#define RD_PAGES_MAX_CHAPTERS 20000 /* put and find both enforce 1..this */
typedef struct {
    int layout, size_px;
    rd_face_t face;
    int w, h, nchapters;
    int *pages;
    int total;
} rd_pages_t;
/* Find the entry for the given layout in cache text (header required).
 * out->pages is malloc'd on success (rd_pages_free) and NULL on failure. 0 / -1. */
int rd_pages_find(const char *text, int layout, int size_px, rd_face_t face, int w, int h,
                  rd_pages_t *out);
/* New cache text: text with e's entry replaced/appended, newest 12 kept. 0 / -1. */
int rd_pages_put(const char *text, const rd_pages_t *e, char *out, size_t n);
int rd_pages_load(const rd_key_t *k, int layout, int size_px, rd_face_t face, int w, int h,
                  rd_pages_t *out);
int rd_pages_save(const rd_key_t *k, const rd_pages_t *e); /* <dir>/<hex>.pages */
void rd_pages_free(rd_pages_t *p);

#endif
