/* covers.c — see covers.h. */
#define _GNU_SOURCE
#include "covers.h"
#include "reader.h"
#include "util.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static long long mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* 16 lower-case hex digits. */
static int key_ok(const char *k)
{
    if (!k)
        return 0;
    for (int i = 0; i < 16; i++)
        if (!((k[i] >= '0' && k[i] <= '9') || (k[i] >= 'a' && k[i] <= 'f')))
            return 0;
    return k[16] == '\0';
}

static int is_dir(const char *path)
{
    struct stat st;
    return lstat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static int is_reg(const char *path)
{
    struct stat st;
    return lstat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static const char *base_of(const char *path)
{
    const char *s = strrchr(path, '/');
    return s ? s + 1 : path;
}

/* Path relative to the storage root ("documents/S/x.epub"). 0 / -1. */
static int rel_of(const kl_book_t *b, char *out, size_t n)
{
    if (b->dir && b->dir[0])
        return kl_snprintf(out, n, "%s/%s", b->dir, b->name);
    return kl_snprintf(out, n, "%s", b->name);
}

/* Absolute path -> relative to root, for paths that are not in the list. */
static int rel_of_path(const kl_covers_t *c, const char *path, char *out, size_t n)
{
    size_t rl = strlen(c->root);
    if (strncmp(path, c->root, rl) != 0 || path[rl] != '/' || !path[rl + 1])
        return -1;
    return kl_snprintf(out, n, "%s", path + rl + 1);
}

static int cache_file(const kl_covers_t *c, const char *key, const char *ext, char *out, size_t n)
{
    if (!c->dir[0] || !key_ok(key))
        return -1;
    return kl_snprintf(out, n, "%s/%s.%s", c->dir, key, ext);
}

static void save_index(kl_covers_t *c, long long now)
{
    char f[PATH_MAX];
    if (c->idx.dirty && c->dir[0] && kl_snprintf(f, sizeof f, "%s/index", c->dir) == 0) {
        if (kl_cindex_save(f, &c->idx) < 0)
            fprintf(stderr, "covers: save %s: %s\n", f, strerror(errno));
    }
    c->saved_ms = now;
}

/* ---- book lookup by path (list indices sorted by path) ------------------ */

static const kl_booklist_t *sort_list;
static int byname_cmp(const void *a, const void *b)
{
    return strcmp(sort_list->v[*(const int *)a].path, sort_list->v[*(const int *)b].path);
}

static void lookup_build(kl_covers_t *c)
{
    free(c->byname);
    c->byname = NULL;
    c->nbyname = 0;
    if (!c->list || c->list->n == 0)
        return;
    c->byname = malloc((size_t)c->list->n * sizeof *c->byname);
    if (!c->byname)
        return;
    for (int i = 0; i < c->list->n; i++)
        c->byname[i] = i;
    sort_list = c->list;
    qsort(c->byname, (size_t)c->list->n, sizeof *c->byname, byname_cmp);
    c->nbyname = c->list->n;
}

static int lookup_try(const kl_covers_t *c, const char *path)
{
    int lo = 0, hi = c->nbyname - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2, i = c->byname[mid];
        if (i >= c->list->n)
            return -2;
        int r = strcmp(path, c->list->v[i].path);
        if (r == 0)
            return i;
        if (r < 0)
            hi = mid - 1;
        else
            lo = mid + 1;
    }
    return -1;
}

/* Book with this path, or NULL. Falls back to a linear search (and rebuilds
 * the lookup) if the list changed under us. */
static kl_book_t *find_book(kl_covers_t *c, const char *path)
{
    if (!c->list)
        return NULL;
    if (c->nbyname != c->list->n)
        lookup_build(c);
    int i = c->byname ? lookup_try(c, path) : -2;
    if (i >= 0)
        return &c->list->v[i];
    i = kl_library_find(c->list, path);
    if (i >= 0 && c->byname)
        lookup_build(c); /* stale lookup */
    return i >= 0 ? &c->list->v[i] : NULL;
}

/* ---- queue -------------------------------------------------------------- */

static void queue_clear(kl_covers_t *c)
{
    for (int i = 0; i < c->nq; i++)
        free(c->queue[i]);
    c->nq = 0;
}

static void queue_del(kl_covers_t *c, int i)
{
    free(c->queue[i]);
    memmove(c->queue + i, c->queue + i + 1, (size_t)(c->nq - i - 1) * sizeof *c->queue);
    c->nq--;
}

/* Insert a copy of path at position at (0 = front, nq = back). 0 / -1. */
static int queue_ins(kl_covers_t *c, int at, const char *path)
{
    if (c->nq == c->capq) {
        int cap = c->capq ? c->capq * 2 : 64;
        char **q = realloc(c->queue, (size_t)cap * sizeof *q);
        if (!q)
            return -1;
        c->queue = q;
        c->capq = cap;
    }
    char *s = strdup(path);
    if (!s)
        return -1;
    memmove(c->queue + at + 1, c->queue + at, (size_t)(c->nq - at) * sizeof *c->queue);
    c->queue[at] = s;
    c->nq++;
    return 0;
}

static int queue_find(const kl_covers_t *c, const char *path)
{
    for (int i = 0; i < c->nq; i++)
        if (strcmp(c->queue[i], path) == 0)
            return i;
    return -1;
}

/* ---- results ------------------------------------------------------------ */

static int same_str(const char *a, const char *b)
{
    return strcmp(a ? a : "", b ? b : "") == 0;
}

/* Record a result for the book at path (size/mtime as when it was keyed):
 * index entry, and the listed book if it is still the same file. */
static int set_result(kl_covers_t *c, const char *path, uint64_t size, int64_t mtime,
                      const char *key, char state, const char *title, const char *author)
{
    kl_book_t *b = find_book(c, path);
    char rel[PATH_MAX];
    int have_rel = b ? rel_of(b, rel, sizeof rel) == 0 : rel_of_path(c, path, rel, sizeof rel) == 0;
    if (have_rel && c->dir[0])
        kl_cindex_put(&c->idx, rel, size, mtime, key, state, title, author);
    if (!b || b->size != size || b->mtime != mtime)
        return 0;
    kl_strlcpy(b->key, key, sizeof b->key);
    const kl_cidx_entry_t *e = have_rel && c->dir[0] ? kl_cindex_find(&c->idx, rel) : NULL;
    /* Use the cleaned strings the index stored. */
    const char *t = e ? e->title : title, *a = e ? e->author : author;
    if (!same_str(b->title, t))
        c->titles_changed = 1;
    int64_t r = kl_book_read_at(b, c->root); /* the key finds its .pos now */
    if (r != b->read_at) {
        b->read_at = r;
        c->titles_changed = 1;
    }
    kl_book_set_meta(b, t, a);
    b->cover = state == 'c' ? KL_COVER_READY : KL_COVER_NONE;
    b->cover_dirty = 1;
    return KL_COVERS_TILES;
}

/* Read <key>.meta: 0 (state and m set) or -1 (missing or bad). */
static int read_meta(const kl_covers_t *c, const char *key, char *state, kl_meta_t *m)
{
    char f[PATH_MAX], text[2048];
    if (cache_file(c, key, "meta", f, sizeof f) < 0 || !is_reg(f) ||
        kl_read_file(f, text, sizeof text) < 0 || kl_meta_parse(text, m) < 0)
        return -1;
    *state = 'n';
    if (m->cover && cache_file(c, key, "pgm", f, sizeof f) == 0 && is_reg(f))
        *state = 'c';
    return 0;
}

/* ---- init / attach ------------------------------------------------------ */

void covers_init(kl_covers_t *c, const char *storage_root, const char *helper, int spawn)
{
    memset(c, 0, sizeof *c);
    kl_strlcpy(c->root, storage_root ? storage_root : "", sizeof c->root);
    size_t rl = strlen(c->root);
    while (rl > 1 && c->root[rl - 1] == '/')
        c->root[--rl] = '\0';
    kl_strlcpy(c->helper, helper ? helper : "", sizeof c->helper);
    c->spawn = spawn;

    char k[PATH_MAX], d[PATH_MAX], f[PATH_MAX];
    if (c->root[0] && kl_snprintf(k, sizeof k, "%s/kindling", c->root) == 0 && is_dir(k) &&
        kl_snprintf(d, sizeof d, "%s/covers", k) == 0) {
        if (mkdir(d, 0755) < 0 && errno != EEXIST)
            fprintf(stderr, "covers: mkdir %s: %s\n", d, strerror(errno));
        if (is_dir(d))
            kl_strlcpy(c->dir, d, sizeof c->dir);
    }
    if (c->dir[0] && kl_snprintf(f, sizeof f, "%s/index", c->dir) == 0)
        kl_cindex_load(f, &c->idx);
}

void covers_attach(kl_covers_t *c, kl_booklist_t *list)
{
    c->list = list;
    c->pruned = 0;
    queue_clear(c);
    if (!list)
        return;
    for (int i = 0; i < list->n; i++) {
        kl_book_t *b = &list->v[i];
        if (!c->dir[0]) {
            b->cover = KL_COVER_NONE;
            continue;
        }
        char rel[PATH_MAX];
        const kl_cidx_entry_t *e = rel_of(b, rel, sizeof rel) == 0 ? kl_cindex_find(&c->idx, rel) : NULL;
        if (e && e->size == b->size && e->mtime == b->mtime) {
            kl_strlcpy(b->key, e->key, sizeof b->key);
            kl_book_set_meta(b, e->title, e->author);
            b->cover = e->state == 'c' ? KL_COVER_READY : KL_COVER_NONE;
            char pgm[PATH_MAX];
            if (b->cover == KL_COVER_READY &&
                (cache_file(c, b->key, "pgm", pgm, sizeof pgm) < 0 || !is_reg(pgm)))
                b->cover = KL_COVER_QUEUED; /* cover file gone: make it again */
            b->cover_dirty = 1;
        }
        /* The book just closed: its key is known even if never indexed. */
        if (!b->key[0] && c->opened_key[0] && strcmp(b->path, c->opened) == 0)
            kl_strlcpy(b->key, c->opened_key, sizeof b->key);
    }
    kl_library_recency(list, c->root);
    kl_library_sort(list);
    c->titles_changed = 0; /* sorted with every title and read time known now */
    lookup_build(c);
    if (!c->dir[0])
        return;
    for (int i = 0; i < list->n; i++) {
        kl_book_t *b = &list->v[i];
        int done = b->cover == KL_COVER_READY || b->cover == KL_COVER_NONE;
        if (!b->key[0] || (reader_handles(b->fmt) && !done))
            queue_ins(c, c->nq, b->path);
    }
}

void covers_opened(kl_covers_t *c, const char *path, const char key[17])
{
    c->opened[0] = c->opened_key[0] = '\0';
    if (path && key && key_ok(key) && strlen(path) < sizeof c->opened) {
        kl_strlcpy(c->opened, path, sizeof c->opened);
        kl_strlcpy(c->opened_key, key, sizeof c->opened_key);
    }
}

void covers_prefer(kl_covers_t *c, const char *path)
{
    int i = path ? queue_find(c, path) : -1;
    if (i <= 0)
        return;
    char *s = c->queue[i];
    memmove(c->queue + 1, c->queue, (size_t)i * sizeof *c->queue);
    c->queue[0] = s;
}

int covers_busy(const kl_covers_t *c)
{
    return !c->paused && (c->nq > 0 || c->pid > 0 || c->reap > 0 ||
                          (c->titles_changed && c->list && !c->hold_sort));
}

/* ---- the helper --------------------------------------------------------- */

#define RC_UNKNOWN (-2) /* reaped by someone else: judge by the .meta file */

/* waitpid(WNOHANG) for up to ms. 1 reaped (or not ours any more), 0 not yet. */
static int reap_bounded(pid_t pid, int *status, int ms)
{
    long long end = mono_ms() + ms;
    for (;;) {
        pid_t r = waitpid(pid, status, WNOHANG);
        if (r == pid || (r < 0 && errno == ECHILD))
            return 1;
        if (r < 0 && errno == EINTR)
            continue;
        if (mono_ms() >= end)
            return 0;
        usleep(5000);
    }
}

static int wait_rc(int status)
{
    if (WIFEXITED(status))
        return WEXITSTATUS(status);
    if (WIFSIGNALED(status))
        return 128 + WTERMSIG(status);
    return -1;
}

/* If the helper has ended: kill what is left of its session (while the
 * zombie still holds the process group id), reap it, c->pid = 0, *rc set,
 * return 1. Still running: 0. */
static int helper_poll(kl_covers_t *c, int *rc)
{
    siginfo_t si;
    memset(&si, 0, sizeof si);
    if (waitid(P_PID, (id_t)c->pid, &si, WEXITED | WNOHANG | WNOWAIT) < 0) {
        if (errno == EINTR)
            return 0;
        *rc = RC_UNKNOWN; /* ECHILD: not ours to wait for any more */
        c->pid = 0;
        return 1;
    }
    if (si.si_pid != c->pid)
        return 0;
    kill(-c->pid, SIGKILL);
    int status = 0;
    if (!reap_bounded(c->pid, &status, 1000)) {
        c->reap = c->pid; /* exited per waitid, so this can't really happen */
        status = 0;
    }
    *rc = wait_rc(status);
    c->pid = 0;
    return 1;
}

/* Stop the helper: with grace_ms, SIGTERM its process group and wait up to
 * grace_ms; then SIGKILL; reap. */
static void helper_kill(kl_covers_t *c, int grace_ms)
{
    pid_t pid = c->pid;
    int rc;
    if (pid <= 0)
        return;
    if (grace_ms > 0) {
        if (kill(-pid, SIGTERM) < 0)
            kill(pid, SIGTERM);
        long long end = mono_ms() + grace_ms;
        for (;;) {
            if (helper_poll(c, &rc))
                return;
            if (mono_ms() >= end)
                break;
            usleep(10000);
        }
    }
    if (kill(-pid, SIGKILL) < 0)
        kill(pid, SIGKILL);
    int status;
    if (!reap_bounded(pid, &status, 1000)) {
        fprintf(stderr, "covers: helper %d not reaped yet\n", (int)pid);
        c->reap = pid; /* reaped by a later tick; no new helper until then */
    }
    c->pid = 0;
}

/* The helper ended with rc (timed_out: killed by us). */
static int helper_done(kl_covers_t *c, int rc, int timed_out)
{
    fprintf(stderr, "covers: done %s rc=%d%s\n", base_of(c->cur), rc, timed_out ? " (timeout)" : "");
    kl_meta_t m;
    char state;
    if (!timed_out && (rc == 0 || rc == RC_UNKNOWN) && read_meta(c, c->cur_key, &state, &m) == 0)
        return set_result(c, c->cur, c->cur_size, c->cur_mtime, c->cur_key, state, m.title, m.author);
    if (rc == 127 || rc == 1 || rc == RC_UNKNOWN) {
        /* exec failed / bad arguments or output dir / unknown end: not known
         * to be the book's fault, typographic cover for now but nothing
         * stored (retried at the next rescan). */
        kl_book_t *b = find_book(c, c->cur);
        if (b && b->size == c->cur_size && b->mtime == c->cur_mtime) {
            b->cover = KL_COVER_NONE;
            b->cover_dirty = 1;
            return KL_COVERS_TILES;
        }
        return 0;
    }
    return set_result(c, c->cur, c->cur_size, c->cur_mtime, c->cur_key, 'n', NULL, NULL);
}

static int helper_start(kl_covers_t *c, const kl_book_t *b, long long now)
{
    kl_strlcpy(c->cur, b->path, sizeof c->cur);
    kl_strlcpy(c->cur_key, b->key, sizeof c->cur_key);
    c->cur_size = b->size;
    c->cur_mtime = b->mtime;
    /* Everything the child needs is prepared before fork. */
    char *const argv[] = {"kindling-reader", "--cover", c->cur, c->dir, NULL};
    pid_t pid = fork();
    if (pid < 0) {
        fprintf(stderr, "covers: fork: %s\n", strerror(errno));
        return -1;
    }
    if (pid == 0) {
        /* Async-signal-safe calls only until execv. */
        struct sigaction sa;
        memset(&sa, 0, sizeof sa);
        sa.sa_handler = SIG_DFL;
        for (int s = 1; s < NSIG; s++)
            if (s != SIGKILL && s != SIGSTOP)
                sigaction(s, &sa, NULL);
        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, NULL);
        setsid();
        int in = open("/dev/null", O_RDONLY);
        if (in >= 0 && in != 0) {
            dup2(in, 0);
            close(in);
        }
        for (int fd = 3; fd < 1024; fd++)
            close(fd);
        execv(c->helper, argv);
        _exit(127);
    }
    c->pid = pid;
    c->started_ms = now;
    fprintf(stderr, "covers: start %s pid %d\n", base_of(c->cur), (int)pid);
    return 0;
}

/* ---- tick --------------------------------------------------------------- */

static int helper_needed(const kl_book_t *b)
{
    return b->key[0] && reader_handles(b->fmt) && b->cover != KL_COVER_READY &&
           b->cover != KL_COVER_NONE;
}

/* Compute keys of queued books for up to KL_COVER_KEY_BUDGET_MS; resolve
 * those that need no helper. */
static int compute_keys(kl_covers_t *c)
{
    int res = 0;
    long long end = mono_ms() + KL_COVER_KEY_BUDGET_MS;
    for (int i = 0; i < c->nq;) {
        kl_book_t *b = find_book(c, c->queue[i]);
        if (!b || b->cover == KL_COVER_READY || b->cover == KL_COVER_NONE) {
            queue_del(c, i); /* gone, or already has a result */
            continue;
        }
        if (b->cover == KL_COVER_QUEUED && b->key[0]) {
            i++; /* waiting for a helper */
            continue;
        }
        if (!b->key[0] && mono_ms() >= end) {
            i++; /* next tick; keep resolving books keyed elsewhere */
            continue;
        }
        if (!b->key[0] && kl_book_key(b->path, b->key) < 0) {
            b->key[0] = '\0';
            b->cover = KL_COVER_NONE; /* unreadable: nothing stored */
            b->cover_dirty = 1;
            res |= KL_COVERS_TILES;
            queue_del(c, i);
            continue;
        }
        kl_meta_t m;
        char state;
        if (read_meta(c, b->key, &state, &m) == 0) {
            res |= set_result(c, b->path, b->size, b->mtime, b->key, state, m.title, m.author);
            queue_del(c, i);
        } else if (!reader_handles(b->fmt)) {
            res |= set_result(c, b->path, b->size, b->mtime, b->key, 'n', NULL, NULL);
            queue_del(c, i);
        } else {
            b->cover = KL_COVER_QUEUED;
            i++;
        }
    }
    return res;
}

static int key_cmp(const void *a, const void *b)
{
    return strcmp(a, b);
}

/* Drop index entries of unlisted books whose file is gone, delete cache files
 * no listed or indexed book uses. Only with a complete list. */
static void prune(kl_covers_t *c)
{
    kl_booklist_t *l = c->list;
    if (!c->dir[0] || !l || l->truncated || l->n == 0)
        return;
    char docs[PATH_MAX];
    if (kl_snprintf(docs, sizeof docs, "%s/documents", c->root) < 0)
        return;
    if (is_dir(docs)) {
        DIR *d = opendir(docs);
        if (!d)
            return; /* documents/ unreadable: the list is incomplete */
        closedir(d);
    }
    for (int i = 0; i < c->idx.n;) {
        char p[PATH_MAX];
        const char *rel = c->idx.v[i].path;
        int listed = kl_snprintf(p, sizeof p, "%s/%s", c->root, rel) == 0 && find_book(c, p);
        if (!listed && !is_reg(p)) {
            kl_cindex_remove(&c->idx, rel); /* dirty: saved by the next idle tick (one write per batch) */
            continue;
        }
        i++;
    }
    /* Keys in use: listed books and the index entries kept above. */
    int nk = 0;
    char (*keys)[17] = malloc((size_t)(l->n + c->idx.n + 1) * sizeof *keys);
    if (!keys)
        return;
    for (int i = 0; i < l->n; i++)
        if (l->v[i].key[0])
            memcpy(keys[nk++], l->v[i].key, 17);
    for (int i = 0; i < c->idx.n; i++)
        memcpy(keys[nk++], c->idx.v[i].key, 17);
    qsort(keys, (size_t)nk, sizeof *keys, key_cmp);
    DIR *d = opendir(c->dir);
    if (!d) {
        free(keys);
        return;
    }
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        char key[17];
        /* <key>.<ext>, and the reader's full-screen sleep cover <key>-sleep.pgm */
        if (strlen(e->d_name) < 18 ||
            (e->d_name[16] != '.' && strcmp(e->d_name + 16, "-sleep.pgm") != 0))
            continue;
        memcpy(key, e->d_name, 16);
        key[16] = '\0';
        if (!key_ok(key))
            continue;
        if (bsearch(key, keys, (size_t)nk, sizeof *keys, key_cmp))
            continue;
        struct stat st;
        if (fstatat(dirfd(d), e->d_name, &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISREG(st.st_mode)) {
            if (unlinkat(dirfd(d), e->d_name, 0) < 0)
                fprintf(stderr, "covers: prune %s: %s\n", e->d_name, strerror(errno));
        }
    }
    closedir(d);
    free(keys);
}

int covers_tick(kl_covers_t *c, long long now_ms)
{
    int res = 0;
    if (c->paused)
        return 0;
    /* 0. a killed helper not reaped yet */
    if (c->reap > 0) {
        int st;
        pid_t r = waitpid(c->reap, &st, WNOHANG);
        if (r == c->reap || (r < 0 && errno == ECHILD))
            c->reap = 0;
    }
    /* 1. the running helper */
    if (c->pid > 0) {
        int rc;
        if (helper_poll(c, &rc)) {
            res |= helper_done(c, rc, 0);
        } else if (now_ms - c->started_ms > KL_COVER_TIMEOUT_MS) {
            helper_kill(c, 0);
            res |= helper_done(c, -1, 1);
        }
    }
    if (!c->list)
        return res;
    /* 2. keys */
    if (c->nq > 0)
        res |= compute_keys(c);
    /* 3. next helper */
    if (c->pid == 0 && c->reap == 0 && c->nq > 0) {
        int ok = c->spawn && c->helper[0] && reader_available(c->helper);
        for (int i = 0; i < c->nq; i++) {
            kl_book_t *b = find_book(c, c->queue[i]);
            if (!b || !helper_needed(b))
                continue;
            if (ok) {
                if (helper_start(c, b, now_ms) == 0)
                    queue_del(c, i);
                break; /* fork failed: retried on a later tick */
            }
            /* No helper: typographic cover this session, nothing stored. */
            b->cover = KL_COVER_NONE;
            b->cover_dirty = 1;
            res |= KL_COVERS_TILES;
            queue_del(c, i);
            i--;
        }
    }
    /* 4. idle */
    if (c->nq == 0 && c->pid == 0) {
        if (c->idx.dirty)
            save_index(c, now_ms);
        if (!c->pruned) {
            c->pruned = 1;
            prune(c);
            if (c->idx.dirty)
                save_index(c, now_ms);
        }
        if (c->titles_changed && !c->hold_sort) {
            c->titles_changed = 0;
            kl_library_sort(c->list);
            lookup_build(c);
            res |= KL_COVERS_RESORTED;
        }
    } else if (c->idx.dirty && now_ms - c->saved_ms >= KL_COVER_SAVE_MS) {
        save_index(c, now_ms);
    }
    return res;
}

void covers_pause(kl_covers_t *c)
{
    int rc;
    if (c->pid > 0 && helper_poll(c, &rc)) {
        helper_done(c, rc, 0); /* it just finished: keep the result */
    } else if (c->pid > 0) {
        helper_kill(c, 1000);
        fprintf(stderr, "covers: paused %s\n", base_of(c->cur));
        if (queue_find(c, c->cur) < 0)
            queue_ins(c, 0, c->cur);
        else
            covers_prefer(c, c->cur);
    }
    c->paused = 1;
    save_index(c, c->saved_ms);
}

void covers_resume(kl_covers_t *c)
{
    c->paused = 0;
}

void covers_free(kl_covers_t *c)
{
    if (c->pid > 0) {
        helper_kill(c, 0);
        fprintf(stderr, "covers: stopped %s\n", base_of(c->cur));
    }
    int st;
    if (c->reap > 0 && reap_bounded(c->reap, &st, 1000))
        c->reap = 0;
    save_index(c, c->saved_ms);
    queue_clear(c);
    free(c->queue);
    c->queue = NULL;
    c->capq = 0;
    free(c->byname);
    c->byname = NULL;
    c->nbyname = 0;
    kl_cindex_free(&c->idx);
    c->list = NULL;
}

/* ---- Organize hooks ----------------------------------------------------- */

void covers_moved(kl_covers_t *c, const char *oldpath, const char *newpath)
{
    char o[PATH_MAX], n[PATH_MAX];
    if (!oldpath || !newpath)
        return;
    if (rel_of_path(c, oldpath, o, sizeof o) == 0 && rel_of_path(c, newpath, n, sizeof n) == 0)
        kl_cindex_rename(&c->idx, o, n);
    for (int i = 0; i < c->nq; i++) {
        if (strcmp(c->queue[i], oldpath) == 0) {
            char *s = strdup(newpath);
            if (s) {
                free(c->queue[i]);
                c->queue[i] = s;
            }
        }
    }
    if (c->pid > 0 && strcmp(c->cur, oldpath) == 0)
        kl_strlcpy(c->cur, newpath, sizeof c->cur);
}

static int unlink_quiet(const char *path)
{
    if (unlink(path) == 0 || errno == ENOENT)
        return 0;
    fprintf(stderr, "covers: remove %s: %s\n", path, strerror(errno));
    return -1;
}

int covers_key_of(kl_covers_t *c, const char *path, char key[17])
{
    key[0] = '\0';
    if (!path)
        return -1;
    kl_book_t *b = find_book(c, path);
    char rel[PATH_MAX];
    int have_rel = b ? rel_of(b, rel, sizeof rel) == 0 : rel_of_path(c, path, rel, sizeof rel) == 0;
    if (!have_rel)
        return -1;
    if (b && b->key[0])
        kl_strlcpy(key, b->key, 17);
    if (!key[0] && kl_book_key(path, key) < 0) {
        const kl_cidx_entry_t *e = kl_cindex_find(&c->idx, rel);
        if (!e) {
            key[0] = '\0';
            return -1;
        }
        kl_strlcpy(key, e->key, 17);
    }
    if (!key_ok(key)) {
        key[0] = '\0';
        return -1;
    }
    if (b)
        kl_strlcpy(b->key, key, sizeof b->key);
    return 0;
}

int covers_forget(kl_covers_t *c, const char *path)
{
    char key[17];
    if (covers_key_of(c, path, key) < 0)
        return -1;
    return covers_forget_key(c, path, key);
}

int covers_forget_key(kl_covers_t *c, const char *path, const char *key)
{
    if (!path || !key || !key_ok(key))
        return -1;
    kl_book_t *b = find_book(c, path);
    char rel[PATH_MAX];
    int have_rel = b ? rel_of(b, rel, sizeof rel) == 0 : rel_of_path(c, path, rel, sizeof rel) == 0;
    if (!have_rel)
        return -1;

    /* Stop working on it. */
    int qi = queue_find(c, path);
    if (qi >= 0)
        queue_del(c, qi);
    if (c->pid > 0 && strcmp(c->cur, path) == 0) {
        helper_kill(c, 0);
        fprintf(stderr, "covers: done %s rc=-1 (forgotten)\n", base_of(path));
    }
    kl_cindex_remove(&c->idx, rel);

    /* Another copy of the same content keeps the files. A listed book whose
     * key isn't known yet is keyed now if its size matches (the key covers
     * the size, so other sizes can't share it; size unknown: any unkeyed
     * book is keyed). A listed copy whose file is gone (deleted earlier in
     * the same batch, list not rescanned yet) doesn't count. */
    int have_size = 0;
    uint64_t size = 0;
    struct stat st;
    if (b) {
        have_size = 1;
        size = b->size;
    } else if (stat(path, &st) == 0) {
        have_size = 1;
        size = (uint64_t)st.st_size;
    }
    if (c->list) {
        for (int i = 0; i < c->list->n; i++) {
            kl_book_t *o = &c->list->v[i];
            if (strcmp(o->path, path) == 0)
                continue;
            if (!o->key[0] && (!have_size || o->size == size) && kl_book_key(o->path, o->key) < 0)
                o->key[0] = '\0';
            struct stat ost;
            if (strcmp(o->key, key) == 0 && lstat(o->path, &ost) == 0)
                return 0;
        }
    }
    for (int i = 0; i < c->idx.n; i++) {
        if (strcmp(c->idx.v[i].key, key) == 0)
            return 0;
    }

    int rc = 0;
    char f[PATH_MAX];
    if (cache_file(c, key, "pgm", f, sizeof f) == 0)
        rc |= unlink_quiet(f);
    if (cache_file(c, key, "meta", f, sizeof f) == 0)
        rc |= unlink_quiet(f);
    if (c->dir[0] && kl_snprintf(f, sizeof f, "%s/%s-sleep.pgm", c->dir, key) == 0)
        rc |= unlink_quiet(f); /* the reader's full-screen sleep cover */
    /* With a truncated list a copy beyond the cap may share the reading
     * position: keep it. */
    char rd[PATH_MAX];
    if (!(c->list && c->list->truncated) &&
        kl_snprintf(rd, sizeof rd, "%s/kindling/reader", c->root) == 0 && is_dir(rd)) {
        if (kl_snprintf(f, sizeof f, "%s/%s.pos", rd, key) == 0)
            rc |= unlink_quiet(f);
        if (kl_snprintf(f, sizeof f, "%s/%s.pages", rd, key) == 0)
            rc |= unlink_quiet(f);
    }
    return rc ? -1 : 0;
}

int covers_pgm_path(const kl_covers_t *c, const char *key, char *out, size_t n)
{
    return cache_file(c, key, "pgm", out, n);
}
