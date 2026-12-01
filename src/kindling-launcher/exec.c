/* exec.c — see exec.h. */
#define _GNU_SOURCE
#include "exec.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

volatile sig_atomic_t kl_quit_requested;
volatile sig_atomic_t kl_wait_pid;

static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

int kl_run(const char *const argv[], char *out, size_t outlen, int timeout_ms)
{
    if (out && outlen)
        out[0] = '\0';
    if (!argv || !argv[0])
        return KL_RUN_FORK_FAILED;
    int pfd[2];
    if (pipe2(pfd, O_CLOEXEC) < 0)
        return KL_RUN_FORK_FAILED;
    pid_t pid = fork();
    if (pid < 0) {
        close(pfd[0]);
        close(pfd[1]);
        return KL_RUN_FORK_FAILED;
    }
    if (pid == 0) {
        for (int s = 1; s < NSIG; s++)
            if (s != SIGKILL && s != SIGSTOP)
                signal(s, SIG_DFL);
        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, NULL);
        int in = open("/dev/null", O_RDONLY);
        if (in >= 0 && in != 0) {
            dup2(in, 0);
            close(in);
        }
        dup2(pfd[1], 1);
        dup2(pfd[1], 2);
        execvp(argv[0], (char *const *)argv);
        _exit(KL_RUN_EXEC_FAILED);
    }
    close(pfd[1]);

    size_t used = 0;
    long long deadline = timeout_ms < 0 ? -1 : now_ms() + timeout_ms;
    int timed_out = 0;
    for (;;) {
        int wait = -1;
        if (deadline >= 0) {
            long long left = deadline - now_ms();
            if (left <= 0) {
                timed_out = 1;
                break;
            }
            wait = (int)left;
        }
        struct pollfd p = {pfd[0], POLLIN, 0};
        int rc = poll(&p, 1, wait);
        if (rc < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (rc == 0)
            continue;
        char tmp[1024];
        ssize_t r = read(pfd[0], tmp, sizeof tmp);
        if (r < 0) {
            if (errno == EINTR || errno == EAGAIN)
                continue;
            break;
        }
        if (r == 0)
            break; /* EOF: all writers closed */
        if (out && outlen > 1 && used < outlen - 1) {
            size_t take = (size_t)r;
            if (take > outlen - 1 - used)
                take = outlen - 1 - used;
            memcpy(out + used, tmp, take);
            used += take;
            out[used] = '\0';
        }
    }
    close(pfd[0]);
    if (timed_out)
        kill(pid, SIGKILL);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR)
            return KL_RUN_FORK_FAILED;
    }
    if (timed_out)
        return KL_RUN_TIMEOUT;
    if (WIFEXITED(status))
        return WEXITSTATUS(status);
    if (WIFSIGNALED(status))
        return 128 + WTERMSIG(status);
    return KL_RUN_FORK_FAILED;
}

/* Quitting: SIGTERM to the group, bounded wait, then SIGKILL. */
static int stop_child(pid_t pid, int *status)
{
    if (kill(-pid, SIGTERM) < 0)
        kill(pid, SIGTERM);
    long long end = now_ms() + KL_WAIT_TERM_MS;
    for (;;) {
        pid_t r = waitpid(pid, status, WNOHANG);
        if (r == pid)
            return 0;
        if (r < 0 && errno != EINTR)
            return -1;
        if (now_ms() >= end)
            break;
        usleep(10000);
    }
    if (kill(-pid, SIGKILL) < 0)
        kill(pid, SIGKILL);
    while (waitpid(pid, status, 0) < 0) {
        if (errno != EINTR)
            return -1;
    }
    return 0;
}

int kl_wait_child(pid_t pid, int *status)
{
    int rc;
    kl_wait_pid = (sig_atomic_t)pid; /* from here on SIGTERM stops it */
    for (;;) {
        if (kl_quit_requested) {
            rc = stop_child(pid, status);
            break;
        }
        if (waitpid(pid, status, 0) == pid) {
            rc = 0;
            break;
        }
        if (errno != EINTR) {
            rc = -1;
            break;
        }
    }
    kl_wait_pid = 0;
    return rc;
}
