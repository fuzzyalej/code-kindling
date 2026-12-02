/*
 * covers.h — the launcher's background cover scheduler.
 *
 * Books found by the library scan are matched against the cover index
 * (kindling/covers/index: path + size + mtime -> key, state, title, author).
 * Books without an entry join a queue; covers_tick() computes their keys a
 * few at a time (KL_COVER_KEY_BUDGET_MS per tick) and runs one
 * `kindling-reader --cover BOOK DIR` helper at a time for the formats the
 * reader opens. A helper that hangs is killed after KL_COVER_TIMEOUT_MS; a
 * book whose helper failed gets the typographic cover ('n') and is not
 * retried until the file changes. covers_pause() kills and requeues the
 * helper while a book is open.
 *
 * Nothing is created unless <root>/kindling exists (dir == "" then: every
 * book is KL_COVER_NONE). Cache files are only ever deleted inside
 * <root>/kindling/covers, plus the exact <key>.pos/<key>.pages reading
 * position files in <root>/kindling/reader (covers_forget).
 */
#ifndef KL_COVERS_H
#define KL_COVERS_H

#include "covercache.h"
#include "library.h"

#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#define KL_COVER_TIMEOUT_MS 60000  /* helper killed after this */
#define KL_COVER_TICK_MS 250       /* app_wait poll cap while busy */
#define KL_COVER_KEY_BUDGET_MS 40  /* key computing per tick */
#define KL_COVERS_TILES 1          /* covers_tick result bits */
#define KL_COVERS_RESORTED 2
#define KL_COVER_SAVE_MS 10000     /* dirty index saved at least this often */

typedef struct {
    char root[PATH_MAX], dir[PATH_MAX];   /* dir = <root>/kindling/covers, "" = no cache */
    char helper[PATH_MAX];
    int spawn;                            /* 0: never run helpers (render mode, tests) */
    kl_cindex_t idx;
    kl_booklist_t *list;                  /* borrowed, set by covers_attach */
    char **queue; int nq, capq;           /* book paths, [0] = next */
    pid_t pid; char cur[PATH_MAX]; char cur_key[17]; long long started_ms;
    int paused;
    int titles_changed;                   /* a re-sort is pending: a title or a read
                                           * time (kl_book_t.read_at) changed */
    int hold_sort;                        /* 1: covers_tick never re-sorts the list (a dialog
                                           * waits on it, or an Organize shelf view is shown);
                                           * the re-sort stays pending, not busy */
    long long saved_ms;
    /* private */
    uint64_t cur_size; int64_t cur_mtime; /* the running helper's book */
    int pruned;                           /* prune done since the last attach */
    int *byname; int nbyname;             /* list indices sorted by path */
    pid_t reap;                           /* killed helper not reaped yet, 0 = none */
    char opened[PATH_MAX], opened_key[17]; /* covers_opened, "" = none */
} kl_covers_t;

void covers_init(kl_covers_t *c, const char *storage_root, const char *helper, int spawn);
void covers_free(kl_covers_t *c);                    /* cancel helper, save index if dirty */
/* Apply the index to every book (key, title, author, cover state; a match needs
 * the same relative path, size and mtime; the covers_opened key for its book if
 * the index has none), fill every read_at (kl_library_recency), re-sort the
 * list, rebuild the queue:
 * books without a key, and reader_handles() books without a result. With no
 * cache (dir == "") every book is KL_COVER_NONE and nothing is queued. */
void covers_attach(kl_covers_t *c, kl_booklist_t *list);
/* Remember the key of the book being opened (the launcher computes it for
 * last-book): the next covers_attach gives it to that book, so a book read
 * before it was ever keyed still finds its .pos and sorts first at once. */
void covers_opened(kl_covers_t *c, const char *path, const char key[17]);
void covers_prefer(kl_covers_t *c, const char *path);  /* move to the queue front */
int covers_busy(const kl_covers_t *c);                 /* queue, helper or re-sort pending (not held), not paused */
int covers_tick(kl_covers_t *c, long long now_ms);     /* KL_COVERS_* bits */
void covers_pause(kl_covers_t *c);   /* SIGTERM, 1 s, SIGKILL; requeue at front; save index */
void covers_resume(kl_covers_t *c);
void covers_moved(kl_covers_t *c, const char *oldpath, const char *newpath);
/* Remove <key>.pgm/.meta and kindling/reader/<key>.pos/.pages of the book at path,
 * unless another listed book (whose file still exists) or index entry has the same
 * key; drop its index entry (the index is saved by the next idle tick, or covers_pause /
 * covers_free). Reading positions are kept when the list is truncated.
 * covers_forget = covers_key_of + covers_forget_key. 0 / -1. */
int covers_forget(kl_covers_t *c, const char *path);
/* The book's key (list, else computed from the file, else the index). 0 / -1. */
int covers_key_of(kl_covers_t *c, const char *path, char key[17]);
/* Forget by a key taken earlier: Organize takes the key, deletes the book, and
 * only then forgets (a failed delete keeps the cover and reading position). */
int covers_forget_key(kl_covers_t *c, const char *path, const char *key);
int covers_pgm_path(const kl_covers_t *c, const char *key, char *out, size_t n); /* 0 / -1 */

#endif
