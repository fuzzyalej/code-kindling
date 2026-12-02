/* Background page counter of kindling-reader (see paginate.h). */
#define _GNU_SOURCE
#include "paginate.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "doc.h"
#include "store.h"

#define RD_PAGINATE_NICE 19
#define RD_PAGINATE_DELAY_MAX_MS 60000
#define RD_PAGINATE_FD_SWEEP_MAX 65536 /* close-on-exec sweep limit */
#define RD_PAGINATE_TERM_WAIT_MS 1000  /* cancel: SIGTERM grace, then SIGKILL */

/* rd_log (view.c) without linking the view: KINDLING_DEBUG=1 -> stdout. */
static void pg_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void pg_log(const char *fmt, ...)
{
    const char *e = getenv("KINDLING_DEBUG");
    if (!e || !*e || strcmp(e, "0") == 0)
        return;
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    putchar('\n');
    fflush(stdout);
}

static long long mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

int rd_paginate_args(const char *size, const char *face, int *size_idx, rd_face_t *out)
{
    if (!size || !face || size[0] < '0' || size[0] > '9' || size[1] != '\0')
        return -1;
    int s = size[0] - '0';
    rd_face_t f;
    if (s >= RD_SIZE_COUNT || rd_face_from_key(face, &f) != 0)
        return -1;
    *size_idx = s;
    *out = f;
    return 0;
}

/* KINDLING_READER_PAGINATE_DELAY_MS, 0 if unset or invalid. */
static int delay_ms(void)
{
    const char *e = getenv("KINDLING_READER_PAGINATE_DELAY_MS");
    if (!e || !*e)
        return 0;
    char *end;
    errno = 0;
    long v = strtol(e, &end, 10);
    if (errno || *end || v < 0 || v > RD_PAGINATE_DELAY_MAX_MS)
        return 0;
    return (int)v;
}

int rd_paginate_run(const char *book, int size_idx, rd_face_t face)
{
    if (setpriority(PRIO_PROCESS, 0, RD_PAGINATE_NICE) != 0)
        fprintf(stderr, "kindling-reader: paginate: setpriority: %s\n", strerror(errno));
    if (!book || size_idx < 0 || size_idx >= RD_SIZE_COUNT || face < 0 || face >= RD_FACE_COUNT)
        return 1;
    rd_doc_quiet_mupdf(1); /* the reader already logs MuPDF's chatter */
    /* The key of the content we count: the file must still have it when
     * the counts are saved (a book replaced meanwhile gets nothing). */
    rd_key_t key;
    if (rd_book_key(book, &key) != 0) {
        fprintf(stderr, "kindling-reader: paginate: %s: no book key\n", book);
        return 2;
    }
    int d = delay_ms();
    if (d > 0)
        usleep((useconds_t)d * 1000);

    long long t0 = mono_ms();
    char err[256];
    rd_doc_t *doc = rd_doc_open(book, err, sizeof err);
    if (!doc) {
        fprintf(stderr, "kindling-reader: paginate: %s: %s\n", book, err);
        return 2;
    }
    int rc = 1;
    int *pages = NULL;
    if (!rd_doc_reflowable(doc)) {
        fprintf(stderr, "kindling-reader: paginate: %s: fixed layout\n", book);
        goto out;
    }
    if (rd_doc_layout(doc, RD_PAGINATE_W, RD_PAGINATE_H, rd_size_px[size_idx], face) != 0) {
        fprintf(stderr, "kindling-reader: paginate: %s: cannot lay out\n", book);
        rc = 2;
        goto out;
    }
    int nch = rd_doc_chapters(doc);
    if (nch < 1 || nch > RD_PAGES_MAX_CHAPTERS) {
        fprintf(stderr, "kindling-reader: paginate: %s: %d chapters\n", book, nch);
        goto out;
    }
    pages = malloc((size_t)nch * sizeof *pages);
    if (!pages || rd_doc_count_all(doc, pages, nch) != nch)
        goto out;
    long total = 0;
    for (int c = 0; c < nch; c++) {
        if (pages[c] < 0) {
            fprintf(stderr, "kindling-reader: paginate: %s: chapter %d failed to count\n", book,
                    c);
            goto out;
        }
        total += pages[c];
    }
    rd_key_t now;
    if (rd_book_key(book, &now) != 0 || strcmp(now.hex, key.hex) != 0) {
        fprintf(stderr, "kindling-reader: paginate: %s changed while counting\n", book);
        goto out;
    }
    if (rd_state_mkdir() != 0) {
        fprintf(stderr, "kindling-reader: paginate: no state for %s\n", book);
        goto out;
    }
    rd_pages_t e = {RD_LAYOUT_VERSION, rd_size_px[size_idx], face, RD_PAGINATE_W, RD_PAGINATE_H,
                    nch, pages, (int)total};
    /* The write is atomic; finish it rather than leave a temp file behind. */
    sigset_t term, old;
    sigemptyset(&term);
    sigaddset(&term, SIGTERM);
    sigprocmask(SIG_BLOCK, &term, &old);
    int saved = rd_pages_save(&key, &e);
    sigprocmask(SIG_SETMASK, &old, NULL);
    if (saved != 0) {
        fprintf(stderr, "kindling-reader: paginate: cannot save the page counts\n");
        goto out;
    }
    pg_log("pages: counted %d chapters, %ld pages in %lld ms", nch, total, mono_ms() - t0);
    rc = 0;
out:
    free(pages);
    rd_doc_close(doc);
    return rc;
}

/* Child side, between fork and exec: only async-signal-safe calls (and
 * the prctl syscall). The parent blocked SIGTERM/SIGINT around fork, so the
 * reader's handler (which writes to the reader's self-pipe) can't run
 * here: they go back to SIG_DFL first, then the mask is restored, and a
 * cancel already pending kills the child at once. PR_SET_PDEATHSIG kills
 * the helper if the reader dies (even by SIGKILL); it survives exec. Every
 * fd above stderr becomes close-on-exec (MuPDF opens files without
 * O_CLOEXEC). Never returns. */
static void child_exec(char *const argv[], pid_t parent, const sigset_t *mask)
{
    struct sigaction dfl;
    memset(&dfl, 0, sizeof dfl);
    dfl.sa_handler = SIG_DFL;
    sigemptyset(&dfl.sa_mask);
    sigaction(SIGTERM, &dfl, NULL);
    sigaction(SIGINT, &dfl, NULL);
    prctl(PR_SET_PDEATHSIG, SIGKILL);
    if (getppid() != parent)
        _exit(126); /* the reader died before the prctl */
    struct rlimit rl;
    long max = 1024;
    if (getrlimit(RLIMIT_NOFILE, &rl) == 0 && rl.rlim_cur != RLIM_INFINITY)
        max = (long)rl.rlim_cur;
    if (max > RD_PAGINATE_FD_SWEEP_MAX)
        max = RD_PAGINATE_FD_SWEEP_MAX;
    for (int fd = 3; fd < max; fd++) {
        int fl = fcntl(fd, F_GETFD);
        if (fl >= 0 && !(fl & FD_CLOEXEC))
            fcntl(fd, F_SETFD, fl | FD_CLOEXEC);
    }
    sigprocmask(SIG_SETMASK, mask, NULL);
    execv("/proc/self/exe", argv);
    static const char msg[] = "kindling-reader: paginate: exec /proc/self/exe failed\n";
    ssize_t r = write(2, msg, sizeof msg - 1);
    (void)r;
    _exit(127); /* no atexit handlers, no stdio flush of the parent's buffers */
}

pid_t rd_helper_start(const char *const argv[], const char *what)
{
    if (!argv || !argv[0])
        return 0;
    fflush(stdout); /* nothing buffered twice */
    fflush(stderr);
    sigset_t block, old;
    sigemptyset(&block);
    sigaddset(&block, SIGTERM);
    sigaddset(&block, SIGINT);
    sigprocmask(SIG_BLOCK, &block, &old);
    pid_t parent = getpid();
    pid_t pid = fork();
    if (pid == 0)
        child_exec((char *const *)argv, parent, &old);
    int e = errno;
    sigprocmask(SIG_SETMASK, &old, NULL); /* a signal that came meanwhile is handled now */
    if (pid < 0) {
        fprintf(stderr, "kindling-reader: %s: fork: %s\n", what, strerror(e));
        return 0;
    }
    pg_log("%s: started", what);
    return pid;
}

pid_t rd_paginate_start(const char *book, int size_idx, rd_face_t face)
{
    if (!book || size_idx < 0 || size_idx >= RD_SIZE_COUNT || face < 0 || face >= RD_FACE_COUNT)
        return 0;
    char size[4];
    snprintf(size, sizeof size, "%d", size_idx);
    const char *const argv[] = {"kindling-reader", "--paginate", size, rd_face_key(face), book,
                                NULL};
    return rd_helper_start(argv, "pages");
}

int rd_paginate_poll(pid_t *pid)
{
    if (!pid || *pid <= 0)
        return -1;
    int st;
    pid_t r;
    do
        r = waitpid(*pid, &st, WNOHANG);
    while (r < 0 && errno == EINTR);
    if (r == 0)
        return 0;
    *pid = 0;
    return r > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0 ? 1 : -1;
}

/* waitpid(WNOHANG) through EINTR: the pid when reaped, 0 running, -1 error. */
static pid_t reap_nohang(pid_t pid)
{
    pid_t r;
    do
        r = waitpid(pid, NULL, WNOHANG);
    while (r < 0 && errno == EINTR);
    return r;
}

void rd_helper_cancel(pid_t *pid, const char *what)
{
    if (!pid || *pid <= 0)
        return;
    pid_t p = *pid;
    *pid = 0;
    if (reap_nohang(p) != 0)
        return; /* it had already finished (or is gone): nothing cancelled */
    kill(p, SIGTERM);
    long long end = mono_ms() + RD_PAGINATE_TERM_WAIT_MS;
    pid_t r;
    while ((r = reap_nohang(p)) == 0 && mono_ms() < end) {
        struct timespec ts = {0, 5 * 1000000};
        nanosleep(&ts, NULL);
    }
    if (r == 0) { /* SIGTERM ignored or blocked too long: no hang on exit */
        kill(p, SIGKILL);
        do
            r = waitpid(p, NULL, 0);
        while (r < 0 && errno == EINTR);
        pg_log("%s: helper killed", what);
    }
    pg_log("%s: cancelled", what);
}

void rd_paginate_cancel(pid_t *pid)
{
    rd_helper_cancel(pid, "pages");
}
