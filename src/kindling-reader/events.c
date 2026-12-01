/* powerd events FIFO + activity file (see events.h). */
#define _GNU_SOURCE
#include "events.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const char *env_or(const char *name, const char *def)
{
    const char *v = getenv(name);
    return v && *v ? v : def;
}

static int line_event(const char *s, size_t n)
{
    if (n == 7 && memcmp(s, "suspend", 7) == 0)
        return RD_EV_SUSPEND;
    if (n == 4 && memcmp(s, "wake", 4) == 0)
        return RD_EV_WAKE;
    return RD_EV_NONE;
}

int rd_events_feed(rd_linebuf_t *b, const char *data, size_t n)
{
    int last = RD_EV_NONE, dropping = 0;
    if (b->len > sizeof b->buf)
        b->len = 0;
    for (size_t i = 0; i < n; i++) {
        char c = data[i];
        if (c == '\n') {
            if (!dropping) {
                int e = line_event(b->buf, b->len);
                if (e != RD_EV_NONE)
                    last = e;
            }
            b->len = 0;
            dropping = 0;
        } else if (dropping) {
            continue;
        } else if (b->len < sizeof b->buf) {
            b->buf[b->len++] = c;
        } else {
            b->len = 0; /* overlong: drop it */
            dropping = 1;
        }
    }
    if (dropping)
        b->len = 0;
    return last;
}

int rd_events_open(void)
{
    const char *p = env_or("KINDLING_EVENTS", "/run/kindling-events");
    struct stat st;
    if (stat(p, &st) < 0) {
        if (errno != ENOENT) {
            fprintf(stderr, "kindling-reader: %s: %s\n", p, strerror(errno));
            return -1;
        }
        mode_t old = umask(0);
        if (mkfifo(p, 0666) < 0 && errno != EEXIST)
            fprintf(stderr, "kindling-reader: mkfifo %s: %s\n", p, strerror(errno));
        umask(old);
    } else if (!S_ISFIFO(st.st_mode)) {
        fprintf(stderr, "kindling-reader: %s is not a FIFO; ignoring powerd events\n", p);
        return -1;
    }
    int fd = open(p, O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        fprintf(stderr, "kindling-reader: open %s: %s (no suspend/wake events)\n", p,
                strerror(errno));
        return -1;
    }
    if (fstat(fd, &st) < 0 || !S_ISFIFO(st.st_mode)) {
        fprintf(stderr, "kindling-reader: %s is not a FIFO; ignoring powerd events\n", p);
        close(fd);
        return -1;
    }
    return fd;
}

int rd_events_read(int fd, rd_linebuf_t *b)
{
    int last = RD_EV_NONE;
    if (fd < 0)
        return last;
    char tmp[256];
    for (;;) {
        ssize_t r = read(fd, tmp, sizeof tmp);
        if (r < 0 && errno == EINTR)
            continue;
        if (r <= 0)
            break;
        int e = rd_events_feed(b, tmp, (size_t)r);
        if (e != RD_EV_NONE)
            last = e;
    }
    return last;
}

void rd_activity_touch(void)
{
    const char *p = env_or("KINDLING_ACTIVITY", "/run/kindling-activity");
    if (utimensat(AT_FDCWD, p, NULL, 0) == 0 || errno != ENOENT)
        return;
    int fd = open(p, O_WRONLY | O_CREAT | O_CLOEXEC | O_NOCTTY, 0644);
    if (fd >= 0)
        close(fd);
}
