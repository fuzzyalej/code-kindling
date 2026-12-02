/* kindling-reader — e-book reader on MuPDF.
 *
 *   kindling-reader BOOK
 *                      read BOOK: the launcher runs it in the foreground (the
 *                      reader shares the touchscreen, never grabs it) and
 *                      shows an error dialog when it exits non-zero.
 *   kindling-reader --version
 *   kindling-reader --paginate SIZE FACE BOOK
 *                      the background page counter (paginate.h): the reader
 *                      runs itself this way (/proc/self/exe); SIZE is the
 *                      size index 0..5, FACE literata|inter. Exit 0 = the
 *                      counts are in BOOK's page-count cache.
 *   kindling-reader --cover BOOK OUTDIR
 *                      the launcher's cover helper (cover.h): nice 19, no
 *                      display; writes OUTDIR/<key>.pgm (when a cover could
 *                      be made) then OUTDIR/<key>.meta. Exit RD_COVER_OK (0),
 *                      RD_COVER_FAIL (1: bad arguments, OUTDIR not
 *                      writable), RD_COVER_OPEN (2: book unreadable).
 *   kindling-reader --sleep-cover BOOK OUTDIR
 *                      the reader's own sleep-cover helper (cover.h), started
 *                      once per opened book after the page counter, when
 *                      OUTDIR/<key>-sleep.pgm (OUTDIR = <storage>/kindling/
 *                      covers) is missing: nice 19, the cover memory cap;
 *                      writes the cover fitted to 758x1024 for the sleep
 *                      screen. Exit codes as --cover.
 *   kindling-reader --render DIR BOOK [SHOTS]
 *                      host: render screens of BOOK into a 758x1024 memory
 *                      framebuffer and write DIR/<stem>-NN-<name>.pgm, NN
 *                      counting the shots taken. SHOTS: comma-separated names
 *                      from first, next, last, menu, menu-larger, menu-inter,
 *                      contents, contents-p2, sleep, menu-light (in that
 *                      order of use; menu-light taps the light +);
 *                      default all of them for reflowable books,
 *                      first,next,last for fixed layout. The menu shots are
 *                      taken over the opening page. State (settings, .pos,
 *                      .pages) lives in a private temp KINDLING_STORAGE
 *                      (seeded with the real settings), removed afterwards:
 *                      the real settings.conf is never written. Likewise the
 *                      frontlight: KINDLING_FRONTLIGHT points at a file in
 *                      that dir (seeded with the current level) and
 *                      KINDLING_STATUS at a missing one.
 *
 * Reading: one poll() loop over the touchscreen, kindling-powerd's events
 * FIFO ($KINDLING_EVENTS) and a signal self-pipe. Every gesture touches
 * $KINDLING_ACTIVITY first (powerd's idle timer). "suspend" draws the sleep
 * screen and waits for "wake" (or a touch, checked every 30 s); "wake"
 * drops the queued touches and redraws the page (GC16), closing the menu.
 * While nothing is queued the next page is prerendered (rd_view_idle);
 * after that the page-count helper starts (rd_view_pages_start; nice 19,
 * its own process) and is reaped on the loop's 1 s tick. Every exit path
 * (Library, signals, touch loss, a failed restyle) kills and reaps it
 * before the view is closed.
 * SIGTERM / SIGINT: save the position and exit 0.
 * KINDLING_TOUCH_RANGE="minx,maxx,miny,maxy" overrides the raw touch axis
 * ranges (calibration aid; the host loop test's FIFO has no EVIOCGABS).
 * Debug log (KINDLING_DEBUG=1, besides view.h's): "event: tap X,Y" /
 * "event: swipe D (X1,Y1 -> X2,Y2)" / "event: long-press X,Y",
 * "menu: open", "menu: close", "turn: N gestures -> +D" (queued turns
 * netted into one), "powerd: suspend", "powerd: wake",
 * "wake: touch (no wake line)", "touch: read error (N/3), reopening",
 * "error: <text>" (also "error: touchscreen lost (...)"), "exit: <code>".
 * A touchscreen that keeps failing (see touch_once) ends reading with
 * RD_EXIT_DISPLAY, never a reader without input.
 *
 * Exit codes: RD_EXIT_* below. --render exits RD_EXIT_USAGE (1) with a
 * message when a PGM can't be written, RD_EXIT_OPEN / RD_EXIT_DISPLAY as
 * for reading.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "cover.h"
#include "events.h"
#include "fonts.h"
#include "kindle-eink.h"
#include "light.h"
#include "paginate.h"
#include "sleepscreen.h"
#include "store.h"
#include "util.h"
#include "view.h"

#ifndef KINDLING_VERSION
#define KINDLING_VERSION "dev"
#endif

#define RD_EXIT_OK 0
#define RD_EXIT_USAGE 1   /* bad arguments; --render: a PGM could not be written */
#define RD_EXIT_OPEN 2    /* the document can't be opened */
#define RD_EXIT_DISPLAY 3 /* framebuffer, touchscreen or UI font missing */

#define RD_RENDER_MAX_TURNS 100000

static void usage(void)
{
    fprintf(stderr, "usage: kindling-reader BOOK | --render DIR BOOK [SHOTS] | --version\n"
                    "       kindling-reader --paginate SIZE FACE BOOK\n"
                    "       kindling-reader --cover BOOK OUTDIR\n"
                    "       kindling-reader --sleep-cover BOOK OUTDIR\n");
}

#ifdef KINDLE_FB_MOCK
/* Host loop test hook: the sleep screen as a PGM at $KINDLING_READER_SLEEP_DUMP
 * (temp file + rename, so a reader of it never sees half a file). */
static void sleep_dump(kindle_fb_t *fb)
{
    const char *path = getenv("KINDLING_READER_SLEEP_DUMP");
    char tmp[PATH_MAX];
    if (!path || !*path || kl_snprintf(tmp, sizeof tmp, "%s.tmp", path) != 0)
        return;
    FILE *f = fopen(tmp, "wb");
    if (!f)
        return;
    int w = kindle_fb_width(fb), h = kindle_fb_height(fb);
    fprintf(f, "P5\n%d %d\n255\n", w, h);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            fputc(kindle_fb_get_pixel(fb, x, y), f);
    if (fclose(f) == 0)
        rename(tmp, path);
}
#endif

/* The sleep screen chosen in Settings > Display, shared with the launcher
 * (sleepscreen.c: graffiti, the open book's saved full-screen cover, or
 * blank; + the owner band in the small UI font), with a GC16 flash. Only
 * reads files: nothing is rendered at suspend time. Never waits for the
 * update: powerd doesn't wait for us either. */
static void show_sleep(rd_view_t *v)
{
    static rd_ui_fonts_t own; /* only if the view has none (loaded once) */
    kindle_font_t *band = v->fonts.ui_small;
    if (!band) {
        if (!own.ui_small)
            rd_ui_fonts_load(&own);
        band = own.ui_small;
    }
    char dir[PATH_MAX];
    if (rd_kindling_dir(dir, sizeof dir) != 0)
        dir[0] = '\0';
    kl_sleep_draw(v->fb, band, dir[0] ? dir : NULL, v->have_key ? v->key.hex : NULL);
#ifdef KINDLE_FB_MOCK
    sleep_dump(v->fb);
#endif
    kindle_fb_refresh_ex(v->fb, kindle_fb_bounds(v->fb), KINDLE_REFRESH_GC16, 1);
    rd_log("refresh: GC16 full=1");
}

/* ---- reading: the event loop ------------------------------------------------- */

static volatile sig_atomic_t g_stop;
static int g_sigpipe[2] = {-1, -1};

static void on_signal(int sig)
{
    (void)sig;
    int e = errno;
    g_stop = 1;
    if (g_sigpipe[1] >= 0) {
        ssize_t r = write(g_sigpipe[1], "x", 1); /* wakes poll(): no lost-wakeup race */
        (void)r;
    }
    errno = e;
}

static void drain_fd(int fd)
{
    char buf[64];
    while (fd >= 0 && read(fd, buf, sizeof buf) > 0) {
    }
}

/* SIGTERM / SIGINT -> g_stop (no SA_RESTART: blocking calls return EINTR),
 * SIGPIPE ignored. */
static void signals_init(void)
{
    if (pipe2(g_sigpipe, O_CLOEXEC | O_NONBLOCK) < 0) {
        fprintf(stderr, "kindling-reader: pipe: %s\n", strerror(errno));
        g_sigpipe[0] = g_sigpipe[1] = -1;
    }
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);
}

typedef struct {
    rd_view_t *v;
    kindle_touch_t *touch;
    int touch_buffered; /* gestures may still sit in the touch buffer */
    int touch_fails;    /* consecutive failed reads (touch_once) */
    long long touch_fail_ms;
    int ev_fd;
    rd_linebuf_t evb;
    /* A gesture read while coalescing turns that is not a turn: handled
     * next, before any new input (activity already touched, logged). */
    kindle_event_t pending;
    int have_pending;
} rd_app_t;

static long long mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static kindle_touch_t *touch_open(int w, int h)
{
    kindle_touch_t *t = kindle_touch_open(); /* never grabs the device */
    if (!t)
        return NULL;
    kindle_touch_set_display_size(t, w, h);
    const char *range = getenv("KINDLING_TOUCH_RANGE");
    int x0, x1, y0, y1;
    if (range && sscanf(range, "%d,%d,%d,%d", &x0, &x1, &y0, &y1) == 4 && x1 > x0 && y1 > y0) {
        kindle_gesture_t *g = kindle_touch_gesture(t);
        kindle_gesture_init(g, x0, x1, y0, y1, w, h, g->flags);
    }
    return t;
}

static void log_event(const kindle_event_t *ev)
{
    switch (ev->type) {
    case KINDLE_EVENT_TAP:
        rd_log("event: tap %d,%d", ev->tap.x, ev->tap.y);
        break;
    case KINDLE_EVENT_LONG_PRESS:
        rd_log("event: long-press %d,%d", ev->long_press.x, ev->long_press.y);
        break;
    case KINDLE_EVENT_SWIPE:
        rd_log("event: swipe %d (%d,%d -> %d,%d)", (int)ev->swipe.dir, ev->swipe.x1, ev->swipe.y1,
               ev->swipe.x2, ev->swipe.y2);
        break;
    default:
        break;
    }
}

/* Touchscreen failures: each failed read closes the device, waits
 * RD_TOUCH_BACKOFF_MS and reopens it once. RD_TOUCH_MAX_FAILS consecutive
 * failures (none more than RD_TOUCH_FAIL_WINDOW_MS after the previous one),
 * or a failed reopen, mean the touchscreen is gone: the reader exits
 * RD_EXIT_DISPLAY (position saved) instead of running without input. */
#define RD_TOUCH_BACKOFF_MS 500
#define RD_TOUCH_MAX_FAILS 3
#define RD_TOUCH_FAIL_WINDOW_MS 5000

static int touch_lost(rd_app_t *a, const char *why)
{
    kindle_touch_close(a->touch);
    a->touch = NULL;
    a->touch_buffered = 0;
    fprintf(stderr, "kindling-reader: touch: touchscreen lost (%s)\n", why);
    rd_log("error: touchscreen lost (%s)", why);
    return -1;
}

/* One gesture read (1 ms: a 0 timeout never reads the fd). 1 event, 0
 * none (also after a successful reopen), -1 the touchscreen is gone
 * (a->touch NULL; the caller exits RD_EXIT_DISPLAY). */
static int touch_once(rd_app_t *a, kindle_event_t *ev)
{
    if (!a->touch)
        return -1;
    int r = kindle_touch_read_timeout(a->touch, 1, ev);
    a->touch_buffered = r == 1;
    if (r == 1)
        a->touch_fails = 0;
    if (r >= 0)
        return r;
    long long now = mono_ms();
    if (a->touch_fails > 0 && now - a->touch_fail_ms > RD_TOUCH_FAIL_WINDOW_MS)
        a->touch_fails = 0; /* an old failure: start counting again */
    a->touch_fails++;
    a->touch_fail_ms = now;
    if (a->touch_fails >= RD_TOUCH_MAX_FAILS)
        return touch_lost(a, "repeated read errors");
    fprintf(stderr, "kindling-reader: touch: read error (%d/%d), reopening\n", a->touch_fails,
            RD_TOUCH_MAX_FAILS);
    rd_log("touch: read error (%d/%d), reopening", a->touch_fails, RD_TOUCH_MAX_FAILS);
    kindle_touch_close(a->touch);
    a->touch = NULL;
    usleep(RD_TOUCH_BACKOFF_MS * 1000); /* cut short by SIGTERM: then g_stop wins */
    a->touch = touch_open(a->v->w, a->v->h);
    if (!a->touch)
        return touch_lost(a, "cannot reopen");
    return 0;
}

/* +1 / -1 if ev turns the page in the current view (page mode), else 0.
 * Via rd_view_page_action: a tap on a link that resolves is not a turn, a
 * tap on one that doesn't is (it falls back to the tap zones). */
static int turn_dir(rd_view_t *v, const kindle_event_t *ev)
{
    if (v->mode != RD_MODE_PAGE)
        return 0;
    switch (rd_view_page_action(v, ev)) {
    case RD_ACT_NEXT:
        return +1;
    case RD_ACT_PREV:
        return -1;
    default:
        return 0;
    }
}

/* A turn gesture: net every turn gesture already queued behind it into one
 * page delta, so a burst of taps (queued while the panel was busy) renders
 * and refreshes only the final page. The first non-turn gesture found ends
 * the scan and is kept in a->pending. "turn: N gestures -> +D" when more
 * than one was netted. */
static void coalesced_turn(rd_app_t *a, int dir)
{
    int delta = dir, n = 1;
    kindle_event_t ev;
    while (a->touch_buffered && !a->have_pending && touch_once(a, &ev) == 1) {
        rd_activity_touch();
        log_event(&ev);
        int d = turn_dir(a->v, &ev);
        if (!d) {
            a->pending = ev;
            a->have_pending = 1;
            break;
        }
        delta += d;
        n++;
    }
    if (n > 1)
        rd_log("turn: %d gestures -> %+d", n, delta);
    rd_view_turn_by(a->v, delta); /* no-op for 0 */
}

/* A gesture: activity first (unless fresh is 0: already done), then the
 * view. -1 = keep reading, else the exit code. */
static int on_gesture(rd_app_t *a, const kindle_event_t *ev, int fresh)
{
    rd_view_t *v = a->v;
    if (fresh) {
        rd_activity_touch();
        log_event(ev);
    }
    rd_mode_t before = v->mode;
    int dir = turn_dir(v, ev);
    if (dir) {
        coalesced_turn(a, dir);
        return -1;
    }
    if (rd_view_event(v, ev) == RD_VIEW_EXIT) {
        if (v->doc)
            return RD_EXIT_OK; /* Library */
        /* A restyle could not reopen the book: v is closed (error screen
         * shown); only rd_view_close-safe calls from here on. */
        fprintf(stderr, "kindling-reader: error: %s\n", v->error);
        rd_log("error: %s", v->error);
        return RD_EXIT_OPEN;
    }
    if (before != RD_MODE_MENU && v->mode == RD_MODE_MENU)
        rd_log("menu: open");
    else if (before == RD_MODE_MENU && v->mode != RD_MODE_MENU)
        rd_log("menu: close");
    return -1;
}

/* Read one gesture and act on it: -1 keep reading, else the exit code. */
static int handle_touch(rd_app_t *a)
{
    kindle_event_t ev;
    int rc = touch_once(a, &ev);
    if (rc < 0)
        return RD_EXIT_DISPLAY;
    return rc == 1 ? on_gesture(a, &ev, 1) : -1;
}

/* Sleep screen, then wait for "wake" without a deadline. If powerd died or
 * the suspend aborted without a wake line, a touch (checked every 30 s, not
 * at once: a stray touch right after "suspend" must not redraw the page
 * before the device sleeps) gets us back. A signal ends the wait.
 * 1 = the wake line came, 0 = a touch or a signal ended the wait. */
static int on_suspend(rd_app_t *a)
{
    rd_log("powerd: suspend");
    show_sleep(a->v);
    while (!g_stop) {
        struct pollfd w[2] = {{a->ev_fd, POLLIN, 0}, {g_sigpipe[0], POLLIN, 0}};
        int r = poll(w, 2, 30000);
        if (r > 0 && (w[0].revents & POLLIN) && rd_events_read(a->ev_fd, &a->evb) == RD_EV_WAKE)
            return 1;
        if (r > 0 && (w[1].revents & POLLIN))
            drain_fd(g_sigpipe[0]);
        /* reap + reload only: nothing drawn over the sleep screen (the
         * menu may still be open), no new helper; the wake redraw shows it */
        if (r == 0)
            rd_view_pages_poll(a->v, 0);
        if (r == 0 && a->touch) {
            struct pollfd t = {kindle_touch_fd(a->touch), POLLIN, 0};
            if (poll(&t, 1, 0) > 0)
                return 0;
        }
    }
    return 0;
}

/* Drop the wake-up touches, close the menu / contents, redraw (GC16).
 * -1 = done, else the exit code (the touchscreen was lost). */
static int on_wake(rd_app_t *a)
{
    kindle_event_t junk;
    int rc;
    while ((rc = touch_once(a, &junk)) == 1) {
    }
    a->have_pending = 0;
    if (rc < 0)
        return RD_EXIT_DISPLAY;
    if (a->v->mode == RD_MODE_MENU)
        rd_log("menu: close");
    a->v->mode = RD_MODE_PAGE;
    rd_view_show(a->v, RD_SHOW_REDRAW);
    return -1;
}

/* Runs until Library, a signal or a fatal error; returns the exit code.
 * Refreshes are submitted, never waited for, except that a turn waits for
 * the last update the view submitted (a page, or the menu-close / position
 * rows) while it still runs (rd_view_show, RD_TURN_WAIT_MS); a slow single
 * turn never waits (tap-to-submit stays
 * ~35 ms). Turn gestures queued meanwhile are netted into one turn
 * (coalesced_turn). */
static int read_loop(rd_app_t *a)
{
    rd_view_t *v = a->v;
    for (;;) {
        if (g_stop)
            return RD_EXIT_OK;
        if (!a->touch)
            return RD_EXIT_DISPLAY; /* never run without input */
        int code;
        if (a->have_pending) { /* left over from coalescing turns */
            a->have_pending = 0;
            if ((code = on_gesture(a, &a->pending, 0)) >= 0)
                return code;
            continue;
        }
        if (a->touch_buffered) {
            if ((code = handle_touch(a)) >= 0)
                return code;
            if (a->touch_buffered)
                continue; /* a gesture was handled: look for the next one */
        }

        rd_view_pages_poll(v, 1); /* waitpid(WNOHANG): reap + reload the counts */
        int idle = rd_view_idle_pending(v);
        if (!idle)
            rd_view_pages_start(v); /* page shown, next page prerendered */
        int lp = kindle_gesture_timeout_ms(kindle_touch_gesture(a->touch), mono_ms());
        int timeout = -1;
        if (idle)
            timeout = 0;
        else if (lp >= 0)
            timeout = lp;
        else if (v->helper > 0 || v->sleep_helper > 0)
            timeout = 1000; /* the page-count helper: reaped at the loop top */

        struct pollfd p[3];
        int n = 0, ti, fi = -1, si = -1;
        p[n] = (struct pollfd){kindle_touch_fd(a->touch), POLLIN, 0};
        ti = n++;
        if (a->ev_fd >= 0) {
            p[n] = (struct pollfd){a->ev_fd, POLLIN, 0};
            fi = n++;
        }
        if (g_sigpipe[0] >= 0) {
            p[n] = (struct pollfd){g_sigpipe[0], POLLIN, 0};
            si = n++;
        }
        int r = poll(p, (nfds_t)n, timeout);
        if (r < 0) {
            if (errno != EINTR) {
                fprintf(stderr, "kindling-reader: poll: %s\n", strerror(errno));
                usleep(100000);
            }
            continue;
        }
        if (r == 0) {
            if (idle)
                rd_view_idle(v);
            else if (lp >= 0 && (code = handle_touch(a)) >= 0) /* long-press deadline */
                return code;
            /* helper tick: rd_view_pages_poll at the loop top */
            continue;
        }
        if (si >= 0 && (p[si].revents & POLLIN)) {
            drain_fd(g_sigpipe[0]);
            continue; /* g_stop */
        }
        if (fi >= 0 && (p[fi].revents & POLLIN)) {
            int e = rd_events_read(a->ev_fd, &a->evb);
            if (e == RD_EV_SUSPEND) {
                int woke = on_suspend(a);
                if (g_stop)
                    continue;
                rd_log(woke ? "powerd: wake" : "wake: touch (no wake line)");
                if ((code = on_wake(a)) >= 0)
                    return code;
                continue;
            }
            if (e == RD_EV_WAKE) {
                rd_log("powerd: wake");
                if ((code = on_wake(a)) >= 0)
                    return code;
                continue;
            }
        }
        if ((p[ti].revents & (POLLIN | POLLERR | POLLHUP | POLLNVAL)) &&
            (code = handle_touch(a)) >= 0)
            return code;
    }
}

static int finish(int code)
{
    rd_log("exit: %d", code);
    return code;
}

static int read_book(const char *path)
{
    static rd_view_t view;
    rd_view_t *v = &view;
    memset(v, 0, sizeof *v);
    signals_init();
    if (rd_ui_fonts_load(&v->fonts) != 0)
        return finish(RD_EXIT_DISPLAY);
    /* Opening the framebuffer only maps it: nothing is drawn until the book
     * has opened, so a bad file leaves the launcher's "Opening…" screen. */
    kindle_fb_t *fb = kindle_fb_open();
    if (!fb) {
        fprintf(stderr, "kindling-reader: cannot open framebuffer: %s\n", strerror(errno));
        rd_ui_fonts_free(&v->fonts);
        return finish(RD_EXIT_DISPLAY);
    }
    rd_app_t app = {.v = v, .ev_fd = -1};
    rd_app_t *a = &app;
    a->touch = touch_open(kindle_fb_width(fb), kindle_fb_height(fb));
    if (!a->touch) {
        fprintf(stderr, "kindling-reader: no touchscreen found\n");
        rd_ui_fonts_free(&v->fonts);
        kindle_fb_close(fb);
        return finish(RD_EXIT_DISPLAY);
    }
    char err[256];
    if (rd_view_open(v, fb, path, err, sizeof err) != 0) { /* frees the fonts */
        fprintf(stderr, "kindling-reader: %s\n", err);
        rd_log("error: %s", err);
        kindle_touch_close(a->touch);
        kindle_fb_close(fb);
        return finish(RD_EXIT_OPEN);
    }
    a->ev_fd = rd_events_open();

    int code = g_stop ? RD_EXIT_OK : read_loop(a);

    /* Kill + reap the helper before anything is closed (rd_view_close does
     * it too; a view a failed restyle closed has none left). */
    rd_view_pages_cancel(v);
    rd_view_close(v); /* saves the position; safe on a view a restyle closed */
    kindle_touch_close(a->touch);
    kindle_fb_close(fb);
    if (a->ev_fd >= 0)
        close(a->ev_fd);
    return finish(code);
}

/* ---- --render ---------------------------------------------------------------- */

static int write_pgm(kindle_fb_t *fb, const char *dir, const char *name)
{
    char path[PATH_MAX];
    if (kl_snprintf(path, sizeof path, "%s/%s.pgm", dir, name) != 0) {
        fprintf(stderr, "kindling-reader: %s/%s.pgm: path too long\n", dir, name);
        return -1;
    }
    FILE *f = fopen(path, "wb");
    if (!f) {
        fprintf(stderr, "kindling-reader: %s: %s\n", path, strerror(errno));
        return -1;
    }
    int w = kindle_fb_width(fb), h = kindle_fb_height(fb);
    fprintf(f, "P5\n%d %d\n255\n", w, h);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            fputc(kindle_fb_get_pixel(fb, x, y), f);
    int bad = ferror(f);
    if (fclose(f) != 0 || bad) {
        fprintf(stderr, "kindling-reader: %s: write failed\n", path);
        return -1;
    }
    return 0;
}

/* File name without directory and last extension. */
static void file_stem(const char *path, char *buf, size_t n)
{
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    kl_strlcpy(buf, base, n);
    char *dot = strrchr(buf, '.');
    if (dot && dot != buf)
        *dot = 0;
}

static const char *const SHOTS_REFLOW =
    "first,next,last,menu,menu-larger,menu-inter,contents,contents-p2,sleep,menu-light";
static const char *const SHOTS_FIXED = "first,next,last";
static const char *const SHOT_NAMES[] = {"first",      "next",       "last",     "menu",
                                         "menu-larger", "menu-inter", "contents", "contents-p2",
                                         "sleep",       "menu-light"};

static int shot_known(const char *s)
{
    for (size_t i = 0; i < sizeof SHOT_NAMES / sizeof SHOT_NAMES[0]; i++)
        if (strcmp(s, SHOT_NAMES[i]) == 0)
            return 1;
    return 0;
}

/* 0 if every name in the comma list is known (and the list fits). */
static int shots_check(const char *list)
{
    char buf[256];
    if (kl_snprintf(buf, sizeof buf, "%s", list) != 0 || !*buf)
        return -1;
    for (char *save = NULL, *t = strtok_r(buf, ",", &save); t; t = strtok_r(NULL, ",", &save))
        if (!shot_known(t))
            return -1;
    return 0;
}

static void tap_rect(rd_view_t *v, kindle_rect_t r)
{
    (void)rd_view_menu_tap(v, r.x + r.w / 2, r.y + r.h / 2);
}

/* The menu open over the opening page. */
static void ensure_menu(rd_view_t *v, rd_loc_t start)
{
    if (v->mode == RD_MODE_MENU)
        return;
    if (v->mode == RD_MODE_TOC)
        (void)rd_view_toc_tap(v, 100, 36); /* Back */
    if (v->loc.chapter != start.chapter || v->loc.page != start.page)
        rd_view_jump(v, start);
    rd_view_menu_open(v);
}

static void ensure_toc(rd_view_t *v, rd_loc_t start)
{
    if (v->mode == RD_MODE_TOC)
        return;
    ensure_menu(v, start);
    if (v->menu.has_contents)
        tap_rect(v, v->menu.contents);
}

/* Remove <tmp>/kindling/reader/<files>, the two dirs and tmp itself. */
static void remove_state(const char *tmp)
{
    char d[PATH_MAX], f[PATH_MAX];
    snprintf(d, sizeof d, "%s/kindling/reader", tmp);
    DIR *dp = opendir(d);
    if (dp) {
        struct dirent *e;
        while ((e = readdir(dp)) != NULL) {
            if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
                continue;
            if (kl_snprintf(f, sizeof f, "%s/%s", d, e->d_name) == 0)
                unlink(f);
        }
        closedir(dp);
    }
    rmdir(d);
    snprintf(d, sizeof d, "%s/kindling", tmp);
    rmdir(d);
    rmdir(tmp);
}

/* Point KINDLING_STORAGE at a fresh temp dir holding a copy of the current
 * settings (real ones never rewritten), and the frontlight control file at
 * <tmp>/kindling/reader/frontlight seeded with the current level (the real
 * one is never written; KINDLING_STATUS at a missing file). 0 / -1; tmp
 * receives the dir. */
static int private_state(char *tmp, size_t n)
{
    rd_settings_t real;
    rd_settings_load(&real);
    int light = rd_light_get();
    char fl[PATH_MAX], st[PATH_MAX], lv[16];
    const char *t = getenv("TMPDIR");
    if (kl_snprintf(tmp, n, "%s/rd-render-state.XXXXXX", t && *t ? t : "/tmp") != 0 ||
        !mkdtemp(tmp)) {
        fprintf(stderr, "kindling-reader: cannot create a temp state dir\n");
        return -1;
    }
    snprintf(lv, sizeof lv, "%d\n", light);
    if (setenv("KINDLING_STORAGE", tmp, 1) != 0 || rd_state_mkdir() != 0 ||
        rd_settings_save(&real) != 0 ||
        kl_snprintf(fl, sizeof fl, "%s/kindling/reader/frontlight", tmp) != 0 ||
        kl_snprintf(st, sizeof st, "%s/kindling/reader/no-status", tmp) != 0 ||
        setenv("KINDLING_FRONTLIGHT", fl, 1) != 0 || setenv("KINDLING_STATUS", st, 1) != 0 ||
        (light >= 0 && kl_write_file_atomic(fl, lv, strlen(lv)) != 0)) {
        fprintf(stderr, "kindling-reader: cannot set up the temp state dir\n");
        remove_state(tmp);
        return -1;
    }
    return 0;
}

static int render_book_in(const char *dir, const char *book, const char *shots);

static int render_book(const char *dir, const char *book, const char *shots)
{
    char tmp[PATH_MAX];
    if (shots && shots_check(shots) != 0) {
        fprintf(stderr, "kindling-reader: bad shot list: %s\n", shots);
        usage();
        return RD_EXIT_USAGE;
    }
    if (private_state(tmp, sizeof tmp) != 0)
        return RD_EXIT_USAGE;
    int rc = render_book_in(dir, book, shots);
    remove_state(tmp);
    return rc;
}

static int render_book_in(const char *dir, const char *book, const char *shots)
{
    static rd_view_t view;
    rd_view_t *v = &view;
    memset(v, 0, sizeof *v);
    if (rd_ui_fonts_load(&v->fonts) != 0)
        return RD_EXIT_DISPLAY;
    kindle_fb_t *fb = kindle_fb_open_mem(KINDLE_MOCK_WIDTH, KINDLE_MOCK_HEIGHT, 0, NULL);
    if (!fb) {
        rd_ui_fonts_free(&v->fonts);
        return RD_EXIT_DISPLAY;
    }
    char err[256];
    if (rd_view_open(v, fb, book, err, sizeof err) != 0) {
        fprintf(stderr, "kindling-reader: %s: %s\n", book, err);
        kindle_fb_close(fb);
        return RD_EXIT_OPEN;
    }

    char stem[128], name[192], list[256];
    int rc = 0, n = 0, reopen_failed = 0;
    rd_loc_t start = v->loc;
    file_stem(book, stem, sizeof stem);
    kl_strlcpy(list, shots ? shots : rd_doc_reflowable(v->doc) ? SHOTS_REFLOW : SHOTS_FIXED,
               sizeof list);

    int slept = 0;
    for (char *save = NULL, *s = strtok_r(list, ",", &save); s; s = strtok_r(NULL, ",", &save)) {
        if (slept) { /* as on wake: back to the page */
            v->mode = RD_MODE_PAGE;
            rd_view_show(v, RD_SHOW_REDRAW);
            slept = 0;
        }
        if (strcmp(s, "next") == 0) {
            rd_view_idle(v);
            rd_view_turn(v, +1);
        } else if (strcmp(s, "last") == 0) {
            for (int i = 0; i < RD_RENDER_MAX_TURNS; i++) {
                rd_loc_t before = v->loc;
                rd_view_turn(v, +1);
                if (v->loc.chapter == before.chapter && v->loc.page == before.page)
                    break;
            }
        } else if (strcmp(s, "menu") == 0) {
            ensure_menu(v, start);
        } else if (strcmp(s, "menu-larger") == 0 || strcmp(s, "menu-inter") == 0) {
            ensure_menu(v, start);
            int larger = strcmp(s, "menu-larger") == 0;
            if (v->menu.text_controls)
                tap_rect(v, larger ? v->menu.larger : v->menu.inter);
        } else if (strcmp(s, "menu-light") == 0) {
            ensure_menu(v, start);
            tap_rect(v, v->menu.light_plus);
        } else if (strcmp(s, "contents") == 0) {
            ensure_toc(v, start);
        } else if (strcmp(s, "contents-p2") == 0) {
            ensure_toc(v, start);
            rd_view_toc_page(v, +1);
        } else if (strcmp(s, "sleep") == 0) {
            show_sleep(v);
            slept = 1;
        }
        if (!v->doc) { /* a restyle could not reopen the book */
            fprintf(stderr, "kindling-reader: %s: %s\n", book, v->error);
            reopen_failed = 1;
            break;
        }
        snprintf(name, sizeof name, "%s-%02d-%s", stem, ++n, s);
        rc |= write_pgm(fb, dir, name);
    }

    rd_view_close(v);
    kindle_fb_close(fb);
    if (reopen_failed)
        return RD_EXIT_OPEN;
    return rc ? RD_EXIT_USAGE : RD_EXIT_OK;
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--version") == 0) {
        printf("kindling-reader %s\n", KINDLING_VERSION);
        return RD_EXIT_OK;
    }
    if (argc == 5 && strcmp(argv[1], "--paginate") == 0) {
        int size;
        rd_face_t face;
        if (rd_paginate_args(argv[2], argv[3], &size, &face) != 0) {
            usage();
            return RD_EXIT_USAGE;
        }
        return rd_paginate_run(argv[4], size, face);
    }
    if (argc == 4 && strcmp(argv[1], "--cover") == 0)
        return rd_cover_run(argv[2], argv[3]);
    if (argc == 4 && strcmp(argv[1], "--sleep-cover") == 0)
        return rd_sleep_cover_run(argv[2], argv[3]);
    if ((argc == 4 || argc == 5) && strcmp(argv[1], "--render") == 0)
        return render_book(argv[2], argv[3], argc == 5 ? argv[4] : NULL);
    if (argc == 2 && strncmp(argv[1], "--", 2) != 0)
        return read_book(argv[1]);
    usage();
    return RD_EXIT_USAGE;
}
