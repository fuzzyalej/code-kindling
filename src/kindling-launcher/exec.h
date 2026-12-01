/*
 * exec.h — run external commands safely: fork + execvp with an argv array
 * (never through a shell, so file names / SSIDs can't inject commands),
 * stdin from /dev/null, stdout+stderr captured, hard timeout.
 */
#ifndef KL_EXEC_H
#define KL_EXEC_H

#include <signal.h>
#include <stddef.h>
#include <sys/types.h>

#define KL_RUN_FORK_FAILED (-1)
#define KL_RUN_TIMEOUT (-2)
#define KL_RUN_EXEC_FAILED 127

/* Run argv[0] (PATH lookup) with argv; NULL-terminated. Captures up to
 * outlen-1 bytes of combined stdout/stderr into out (may be NULL; output
 * beyond the buffer is drained and dropped). Kills the child (SIGKILL)
 * after timeout_ms (< 0: no timeout). Returns the exit status (0..255),
 * KL_RUN_EXEC_FAILED (127) if exec failed, 128+n if killed by signal n,
 * KL_RUN_TIMEOUT or KL_RUN_FORK_FAILED. */
int kl_run(const char *const argv[], char *out, size_t outlen, int timeout_ms);

/* Set by the launcher's SIGTERM handler (installed without SA_RESTART, so
 * blocking waits see EINTR); 0 elsewhere. */
extern volatile sig_atomic_t kl_quit_requested;
/* The child kl_wait_child is waiting for (0 = none): the SIGTERM handler
 * stops it directly. */
extern volatile sig_atomic_t kl_wait_pid;

/* waitpid(pid) for a child that leads its own process group (a reader).
 * If kl_quit_requested is set (before or during the wait), the group gets
 * SIGTERM, up to KL_WAIT_TERM_MS to exit, then SIGKILL. 0 = reaped (*status
 * set), -1 = waitpid error. */
#define KL_WAIT_TERM_MS 2000
int kl_wait_child(pid_t pid, int *status);

#endif
