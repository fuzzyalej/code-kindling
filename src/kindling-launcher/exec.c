/* exec.c — see exec.h. */
#define _GNU_SOURCE
#include "exec.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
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

/* ---- background jobs ---- */

int kl_job_start(kl_job_t *j, const char *const argv[], const char *cwd, size_t cap,
                 int timeout_ms)
{
    memset(j, 0, sizeof *j);
    j->fd = -1;
    j->pid = -1;
    if (!argv || !argv[0])
        return -1;
    j->buf = malloc(cap + 1);
    if (!j->buf)
        return -1;
    j->buf[0] = '\0';
    j->cap = cap;
    int pfd[2];
    if (pipe2(pfd, O_CLOEXEC) < 0) {
        free(j->buf);
        j->buf = NULL;
        return -1;
    }
    pid_t pid = fork();
    if (pid < 0) {
        close(pfd[0]);
        close(pfd[1]);
        free(j->buf);
        j->buf = NULL;
        return -1;
    }
    if (pid == 0) {
        setpgid(0, 0);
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
        if (cwd && chdir(cwd) < 0)
            _exit(KL_RUN_EXEC_FAILED);
        execvp(argv[0], (char *const *)argv);
        _exit(KL_RUN_EXEC_FAILED);
    }
    setpgid(pid, pid); /* also from here: no race with an early kill(-pid) */
    close(pfd[1]);
    fcntl(pfd[0], F_SETFL, fcntl(pfd[0], F_GETFL) | O_NONBLOCK);
    j->pid = pid;
    j->fd = pfd[0];
    j->deadline_ms = timeout_ms < 0 ? -1 : now_ms() + timeout_ms;
    return 0;
}

static void job_kill_group(kl_job_t *j)
{
    if (kill(-j->pid, SIGKILL) < 0)
        kill(j->pid, SIGKILL);
}

/* Read everything available now; 1 at EOF. */
static int job_drain(kl_job_t *j)
{
    char tmp[4096];
    for (;;) {
        ssize_t r = read(j->fd, tmp, sizeof tmp);
        if (r < 0 && errno == EINTR)
            continue;
        if (r < 0)
            return errno != EAGAIN && errno != EWOULDBLOCK; /* a real error ends the output */
        if (r == 0)
            return 1;
        size_t take = (size_t)r;
        if (take > j->cap - j->len) {
            take = j->cap - j->len;
            j->truncated = 1;
        }
        memcpy(j->buf + j->len, tmp, take);
        j->len += take;
        j->buf[j->len] = '\0';
    }
}

static void job_close(kl_job_t *j)
{
    if (j->fd >= 0) {
        close(j->fd);
        j->fd = -1;
    }
}

static int status_of(int st)
{
    if (WIFEXITED(st))
        return WEXITSTATUS(st);
    if (WIFSIGNALED(st))
        return 128 + WTERMSIG(st);
    return KL_RUN_FORK_FAILED;
}

/* Kill the group, reap the leader, close the pipe; status set to status. */
static void job_finish_killed(kl_job_t *j, int status)
{
    job_kill_group(j);
    int st;
    while (waitpid(j->pid, &st, 0) < 0 && errno == EINTR)
        ;
    job_close(j);
    j->status = status;
    j->done = 1;
}

int kl_job_poll(kl_job_t *j, int wait_ms)
{
    if (j->done)
        return 1;
    if (j->deadline_ms >= 0) {
        long long left = j->deadline_ms - now_ms();
        if (left <= 0) {
            if (j->fd >= 0)
                job_drain(j);
            job_finish_killed(j, KL_RUN_TIMEOUT);
            return 1;
        }
        if (wait_ms < 0 || left < wait_ms)
            wait_ms = (int)left;
    }
    if (j->fd >= 0) {
        struct pollfd p = {j->fd, POLLIN, 0};
        if (poll(&p, 1, wait_ms) > 0 && job_drain(j))
            job_close(j); /* EOF: every writer (incl. grandchildren) is gone */
    } else if (wait_ms > 0) {
        /* output closed (a daemonized writer may be gone) but not yet exited */
        struct timespec ts = {wait_ms / 1000, (long)(wait_ms % 1000) * 1000000L};
        nanosleep(&ts, NULL);
    }
    int st;
    pid_t r = waitpid(j->pid, &st, WNOHANG);
    if (r == j->pid) {
        /* the leader exited: take what is buffered, then end whatever it left
         * running in its group (a script's "sleep 300 &" would otherwise keep
         * the pipe open); a job's processes end with it */
        if (j->fd >= 0)
            job_drain(j);
        kill(-j->pid, SIGKILL);
        job_close(j);
        j->status = status_of(st);
        j->done = 1;
        return 1;
    }
    return 0;
}

void kl_job_kill(kl_job_t *j)
{
    if (j->done || j->pid <= 0)
        return;
    if (j->fd >= 0)
        job_drain(j);
    job_finish_killed(j, 128 + SIGKILL);
}

void kl_job_free(kl_job_t *j)
{
    if (!j->done && j->pid > 0)
        kl_job_kill(j);
    job_close(j);
    free(j->buf);
    j->buf = NULL;
    j->len = j->cap = 0;
}
