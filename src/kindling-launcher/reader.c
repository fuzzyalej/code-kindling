/* reader.c — see reader.h. */
#define _GNU_SOURCE
#include "reader.h"
#include "exec.h"
#include "paths.h"
#include "util.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

const char *reader_bin(void)
{
    return kl_env("KINDLING_READER", "/usr/bin/kindling-reader");
}

int reader_available(const char *bin)
{
    struct stat st;
    return bin && stat(bin, &st) == 0 && S_ISREG(st.st_mode) && access(bin, X_OK) == 0;
}

int reader_handles(kl_format_t f)
{
    switch (f) {
    case KL_FMT_EPUB:
    case KL_FMT_PDF:
    case KL_FMT_CBZ:
    case KL_FMT_FB2:
    case KL_FMT_XPS:
        return 1;
    default:
        return 0;
    }
}

static void child_exec(const char *bin, const char *path) __attribute__((noreturn));
static void child_exec(const char *bin, const char *path)
{
    /* Undo the launcher's signal setup (SIG_IGN survives exec). */
    for (int s = 1; s < NSIG; s++)
        if (s != SIGKILL && s != SIGSTOP)
            signal(s, SIG_DFL);
    sigset_t none;
    sigemptyset(&none);
    sigprocmask(SIG_SETMASK, &none, NULL);
    setsid();

    int in = open("/dev/null", O_RDONLY);
    if (in >= 0) {
        dup2(in, 0);
        if (in > 0)
            close(in);
    }
    char *const argv[] = {(char *)bin, (char *)path, NULL};
    execv(bin, argv);
    fprintf(stderr, "kindling-launcher: exec %s: %s\n", bin, strerror(errno));
    _exit(127);
}

int reader_launch(const char *bin, const char *path)
{
    if (!bin || !path || !reader_available(bin))
        return -1;
    pid_t pid = fork();
    if (pid < 0)
        return -1;
    if (pid == 0)
        child_exec(bin, path);
    int status = 0;
    if (kl_wait_child(pid, &status) < 0) /* SIGTERM to the launcher: the reader too */
        return -1;
    kill(-pid, SIGTERM); /* the reader is its own session leader: reap leftovers */
    if (WIFEXITED(status))
        return WEXITSTATUS(status);
    if (WIFSIGNALED(status))
        return 128 + WTERMSIG(status);
    return -1;
}

void reader_strerror(int rc, char *buf, size_t n)
{
    if (rc == 0)
        kl_strlcpy(buf, "OK", n);
    else if (rc < 0)
        kl_strlcpy(buf, "kindling-reader is not installed or could not be started.", n);
    else if (rc == KL_READER_EXIT_OPEN)
        kl_strlcpy(buf, "The file is damaged or not a format the reader can open.", n);
    else if (rc == KL_READER_EXIT_DISPLAY)
        kl_strlcpy(buf, "The reader could not open the display.", n);
    else if (rc == 127)
        kl_strlcpy(buf, "kindling-reader could not be started (missing program or library).", n);
    else if (rc > 128)
        snprintf(buf, n, "The reader stopped unexpectedly (signal %d).", rc - 128);
    else
        snprintf(buf, n, "The reader exited with error %d.", rc);
}
