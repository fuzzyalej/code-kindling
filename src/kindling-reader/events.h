/* powerd integration of kindling-reader: the events FIFO and the activity
 * file (src/kindling-powerd/README.md), same contract as the launcher. */
#ifndef KINDLING_READER_EVENTS_H
#define KINDLING_READER_EVENTS_H

#include <stddef.h>

/* Partial line carried between reads. Zero it before the first feed. */
typedef struct { char buf[256]; size_t len; } rd_linebuf_t;

enum { RD_EV_NONE = 0, RD_EV_SUSPEND = 1, RD_EV_WAKE = 2 };

/* Feed n bytes read from the FIFO. Returns the last of "suspend" / "wake"
 * completed by this data (RD_EV_NONE if neither); unknown lines are
 * ignored. A line that outgrows buf is dropped up to its newline, or up to
 * the end of this data if it has none (a writer that never ends its line
 * can't swallow the next event). */
int rd_events_feed(rd_linebuf_t *b, const char *data, size_t n);
/* $KINDLING_EVENTS (default /run/kindling-events): mkfifo 0666 if missing,
 * open O_RDWR|O_NONBLOCK|O_CLOEXEC (never EOF between powerd's per-event
 * open/close). -1 (logged) if it is not a FIFO or can't be opened. */
int rd_events_open(void);
/* Read everything pending on fd (non-blocking) through b; as rd_events_feed. */
int rd_events_read(int fd, rd_linebuf_t *b);
/* Bump the mtime of $KINDLING_ACTIVITY (default /run/kindling-activity),
 * creating it if missing: resets powerd's idle timer. */
void rd_activity_touch(void);

#endif
