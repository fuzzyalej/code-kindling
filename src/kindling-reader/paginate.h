/* Background page counter of kindling-reader.
 *
 * Counting every chapter's pages takes long (~24 s for War and Peace on the
 * device), so a helper process does it: the reader fork+execs itself
 * (/proc/self/exe --paginate SIZE FACE BOOK), the helper lowers its own
 * priority to nice 19, opens the book in its own MuPDF context (same store
 * budget, rd_doc_store_bytes), lays it out at RD_PAGINATE_W x
 * RD_PAGINATE_H, counts every chapter (rd_doc_count_all) and saves the
 * result in the book's page-count cache (rd_pages_save). The reader reaps it
 * (rd_paginate_poll) and reloads the cache.
 *
 * The helper starts from exec with a clean process: every inherited fd
 * above stderr is marked close-on-exec between fork and exec, so it never
 * holds the framebuffer, the touchscreen or the events FIFO. SIGTERM/SIGINT
 * are blocked in the reader around fork and reset to SIG_DFL in the child
 * before the mask is restored (the reader's handler never runs in the
 * child; a cancel during the fork..exec window still kills it). The child
 * sets PR_SET_PDEATHSIG(SIGKILL): a reader that dies, even by SIGKILL,
 * takes the helper with it. It shares stdout/stderr (its own lines are
 * prefixed "paginate:"; MuPDF's chatter is dropped in the helper, the
 * reader already logged it). If any chapter fails to count, or the book's
 * key (content) changed between the start and the save, nothing is saved
 * and the helper exits non-zero (the menu keeps the percentage label).
 * SIGTERM ends it at once, except during the (atomic) cache write, which
 * it finishes first (the cancel's SIGKILL fallback still applies).
 *
 * Debug log (KINDLING_DEBUG=1, rd_log): the reader logs "pages: started"
 * and "pages: cancelled" (+ "pages: helper killed" before it when SIGTERM
 * was not enough) (view.c logs "pages: total N" / "pages: failed");
 * the helper logs "pages: counted C chapters, N pages in T ms".
 *
 * KINDLING_READER_PAGINATE_DELAY_MS (0..60000): the helper sleeps that long
 * after taking the book key, before opening and counting (tests use it to
 * catch a helper that is still running). */
#ifndef KINDLING_READER_PAGINATE_H
#define KINDLING_READER_PAGINATE_H

#include <sys/types.h>

#include "style.h"

#define RD_PAGINATE_W 758
#define RD_PAGINATE_H 1024

/* Worker (the --paginate entry point): setpriority(PRIO_PROCESS, 0, 19),
 * open, lay out RD_PAGINATE_W x RD_PAGINATE_H at rd_size_px[size_idx] /
 * face, count, save. Returns the exit code: 0 saved, 1 failed (bad
 * arguments, not reflowable, a chapter failed to count, the key changed,
 * save failed), 2 no key / the book can't be opened or laid out. */
int rd_paginate_run(const char *book, int size_idx, rd_face_t face);
/* fork + exec /proc/self/exe with argv (argv[0] is only the name), with the
 * hygiene above (close-on-exec sweep, signals, PR_SET_PDEATHSIG). The
 * child's pid, or 0 on failure. Logs "<what>: started". Shared by the page
 * counter and the sleep-cover helper (cover.h). */
pid_t rd_helper_start(const char *const argv[], const char *what);
/* rd_paginate_cancel for any helper: logs "<what>: helper killed" /
 * "<what>: cancelled". */
void rd_helper_cancel(pid_t *pid, const char *what);
/* rd_helper_start of /proc/self/exe --paginate SIZE FACE BOOK; the child's
 * pid, or 0 on failure. Logs "pages: started". */
pid_t rd_paginate_start(const char *book, int size_idx, rd_face_t face);
/* waitpid(WNOHANG): 1 exited 0 (*pid = 0), 0 still running, -1 failed or
 * killed (*pid = 0). -1 without a child (*pid <= 0). */
int rd_paginate_poll(pid_t *pid);
/* *pid = 0 always. A helper that already exited is only reaped (no log).
 * Else SIGTERM, up to 1 s of waitpid(WNOHANG) polling, then SIGKILL +
 * waitpid: never blocks longer than ~1 s. Logs "pages: cancelled".
 * No-op when *pid <= 0. */
void rd_paginate_cancel(pid_t *pid);

/* Parse the --paginate arguments: size index 0..RD_SIZE_COUNT-1 and a face
 * key (rd_face_key). 0 / -1. */
int rd_paginate_args(const char *size, const char *face, int *size_idx, rd_face_t *out);

#endif
