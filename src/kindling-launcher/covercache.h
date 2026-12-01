/*
 * covercache.h — the launcher's cover cache files: the kindling/covers/index
 * text file (book path -> key, state, title, author), PGM parsing and gray
 * scaling. Pure logic, unit-tested on the host.
 */
#ifndef KL_COVERCACHE_H
#define KL_COVERCACHE_H

#include <stddef.h>
#include <stdint.h>

#define KL_CINDEX_HEADER "kindling-covers 1"

typedef struct {
    char *path;            /* relative to the storage root */
    uint64_t size;
    int64_t mtime;
    char key[17];
    char state;            /* 'c' cover image ready, 'n' no cover (typographic) */
    char *title, *author;  /* NULL = none */
} kl_cidx_entry_t;

typedef struct {
    kl_cidx_entry_t *v;    /* sorted by strcmp(path) */
    int n, cap;
    int dirty;
} kl_cindex_t;

/* Parse index text into *out (initialised here). Bad lines (wrong field count,
 * bad key/state/numbers, last line without '\n') are skipped, the rest kept.
 * A wrong header gives 0 entries. Returns 0 (-1 on out of memory). */
int kl_cindex_parse(const char *text, kl_cindex_t *out);
/* Malloc'd index text. 0 / -1. */
int kl_cindex_format(const kl_cindex_t *x, char **out, size_t *len);
/* Load a file; a missing or unreadable file gives 0 entries. Returns 0. */
int kl_cindex_load(const char *file, kl_cindex_t *out);
/* Atomic save; dirty = 0. 0 / -1. */
int kl_cindex_save(const char *file, kl_cindex_t *x);
const kl_cidx_entry_t *kl_cindex_find(const kl_cindex_t *x, const char *rel);
/* Insert or replace (sets dirty). Paths with '\t' or '\n' are refused.
 * title/author are copied and kl_field_clean'ed; NULL or empty = none. 0 / -1. */
int kl_cindex_put(kl_cindex_t *x, const char *rel, uint64_t size, int64_t mtime,
                  const char *key, char state, const char *title, const char *author);
void kl_cindex_remove(kl_cindex_t *x, const char *rel);
/* Move an entry to a new path (replacing any entry there). 0 / -1 not found. */
int kl_cindex_rename(kl_cindex_t *x, const char *oldrel, const char *newrel);
void kl_cindex_free(kl_cindex_t *x);

typedef struct {
    int w, h;
    uint8_t *px;
} kl_gray_t;

/* Binary PGM: P5, maxval 255, 1..1024 on each side; '#' comments allowed in
 * the header. 0 / -1. */
int kl_pgm_parse(const uint8_t *data, size_t n, kl_gray_t *out);
int kl_pgm_load(const char *path, kl_gray_t *out);
/* Area-average src into dst (dw*dh bytes). */
void kl_gray_scale(const kl_gray_t *src, uint8_t *dst, int dw, int dh);
void kl_gray_free(kl_gray_t *g);

#endif
