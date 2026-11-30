/*
 * lipc-wait-event — Code Kindling stand-in for Amazon's lipc-wait-event.
 *
 * Why it exists: on Kindle, KOReader opens a "fake_events" input source
 * (frontend/device/kindle/device.lua, openInputDevices). koreader-base's
 * input.c forks a generator that runs
 *     lipc-wait-event -m -s 0 com.lab126.powerd goingToScreenSaver,...
 * through a pipe (input-kindle.h, generateFakeEvent) and turns its output
 * into input events. Code Kindling has no lipc. Without this binary the
 * generator exits at once, the pipe reports EOF on every select(), and
 * KOReader's main loop spins: read() == 0 -> EPIPE -> "Polling for input
 * events returned an error: 32" logged, return, poll again, millions of
 * times per session.
 *
 * This stand-in never prints an event. It just keeps the pipe open (so
 * select() blocks) and exits when it is no longer needed:
 *   - its stdout's reader goes away (poll() reports POLLERR/POLLHUP):
 *     KOReader's generator exited or was killed;
 *   - SIGTERM, SIGINT (what the generator sends on exit), SIGHUP, SIGQUIT:
 *     default action, even if the parent had them ignored;
 *   - its parent dies (PR_SET_PDEATHSIG).
 * It never busy-waits: poll() with no events and no timeout only returns
 * on an error/hangup condition or a signal.
 *
 * Arguments are ignored. Exit status 0 when stdout's reader went away.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <sys/prctl.h>
#include <time.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;

    /* SIG_IGN survives exec: make sure these terminate us. */
    static const int term_sigs[] = {SIGTERM, SIGINT, SIGHUP, SIGQUIT, SIGPIPE};
    sigset_t unblock;
    sigemptyset(&unblock);
    for (size_t i = 0; i < sizeof term_sigs / sizeof term_sigs[0]; i++) {
        signal(term_sigs[i], SIG_DFL);
        sigaddset(&unblock, term_sigs[i]);
    }
    sigprocmask(SIG_UNBLOCK, &unblock, NULL);

    pid_t parent = getppid();
    prctl(PR_SET_PDEATHSIG, SIGTERM);
    if (getppid() != parent) /* parent died before prctl() took effect */
        return 0;

    fprintf(stderr, "lipc-wait-event: Code Kindling stand-in (no lipc): "
                    "no events, waiting until stdout is closed\n");

    for (;;) {
        struct pollfd p = {.fd = STDOUT_FILENO, .events = 0, .revents = 0};
        int r = poll(&p, 1, -1);
        if (r < 0) {
            if (errno == EINTR)
                continue;
            return 1;
        }
        if (p.revents & (POLLERR | POLLHUP | POLLNVAL))
            return 0;
        /* Not reachable with events == 0; never spin if it happens anyway. */
        struct timespec ts = {1, 0};
        nanosleep(&ts, NULL);
    }
}
