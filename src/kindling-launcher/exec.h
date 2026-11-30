/*
 * exec.h — run external commands safely: fork + execvp with an argv array
 * (never through a shell, so file names / SSIDs can't inject commands),
 * stdin from /dev/null, stdout+stderr captured, hard timeout.
 */
#ifndef KL_EXEC_H
#define KL_EXEC_H

#include <stddef.h>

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

#endif
