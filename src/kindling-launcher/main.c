/*
 * kindling-launcher — the Code Kindling home screen for the Kindle PW2.
 *
 *   kindling-launcher                     run on the device (runit service)
 *   kindling-launcher --render-screens D  host: render every screen into a
 *                                         758x1024 memory framebuffer and
 *                                         write D/NN-name.pgm
 *   kindling-launcher --version
 *
 * Event loop: poll() over the touchscreen, powerd's events FIFO
 * ($KINDLING_EVENTS, opened O_RDWR|O_NONBLOCK so it never reports EOF) and a
 * timer that fires at each minute boundary to redraw the status bar clock.
 * Every gesture touches $KINDLING_ACTIVITY (powerd's idle timer). On
 * "suspend" the sleep screen is drawn; on "wake" everything is redrawn with
 * a full GC16 refresh (and a library rescan). On "usb" (the usb service
 * changed $KINDLING_USB_STATE) the state is re-read (usb_check), also after
 * a book closes, on wake and every minute: USB usage = Files with a computer
 * attached shows the Connected screen (usbfiles.h).
 *
 * Background covers (covers.h): while the cover scheduler is busy the poll
 * wait is capped at KL_COVER_TICK_MS and covers_tick() runs after every
 * poll without input; changes reach the main loop as KL_IN_COVERS. The
 * helper is paused while a book is open; the library is rescanned when the
 * book closes.
 *
 * Get Books (getbooks.c) works the same way: while one of its kindling-fetch
 * jobs runs the wait is capped at KL_COVER_TICK_MS and getbooks_tick() polls
 * the jobs after every poll without input; its GB_* bits reach the main loop
 * as KL_IN_FETCH (GB_RESCAN: rescan the library). While a download runs,
 * $KINDLING_ACTIVITY is touched every 30 s so powerd doesn't suspend.
 *
 * SIGTERM (runit's "sv stop"): the handler sets kl_quit_requested and
 * writes a byte to a self-pipe that app_wait polls, so the flag is seen
 * right away; a running reader is stopped (kl_wait_child), the cover helper
 * killed, the index saved and the launcher exits 0.
 *
 * Boot-loop guard (bootgood.h): once this process has run for 60 s, shown a
 * full refresh and seen a touch, it deletes kindling/boot.attempts and
 * kindling/update.trial so the boot switcher counts this boot as good.
 */
#define _GNU_SOURCE
#include "bootgood.h"
#include "exec.h"
#include "reader.h"
#include "sleepprefs.h"
#include "paths.h"
#include "ui.h"
#include "usbfiles.h"
#include "util.h"
#include "wifi.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

typedef struct {
    kl_ui_t ui;
    kindle_touch_t *touch;
    int touch_buffered;      /* gestures may still sit in the touch buffer */
    long long touch_retry;   /* mono ms of the next reopen attempt */
    int fifo_fd;
    char fifo_buf[128];
    size_t fifo_len;
    long clock_min;          /* minute shown by the status bar clock */
    screen_t screen;
    kl_covers_t covers;      /* cover cache + scheduler */
    int covers_pending;      /* KL_COVERS_* bits not handled by the main loop yet */
    int wake_pending;        /* a wake the main loop has not rescanned for yet */
    int usb_pending;         /* a "usb" FIFO line not handled yet (KL_IN_USB) */
    kl_usb_edge_t usb_edge;  /* attach on link -> host only (usbfiles.h) */
    home_t home;
    organize_t org;
    getbooks_t *gb;          /* Get Books screen + its background jobs */
    int gb_pending;          /* GB_* bits not handled by the main loop yet */
    long long gb_awake_ms;   /* mono ms of the last keep-awake touch */
    settings_t settings;
    kl_bootgood_t boot;      /* boot-loop counter: "this boot is good" */
} app_t;

static void log_msg(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

static int g_quit_pipe[2] = {-1, -1}; /* self-pipe: SIGTERM wakes app_wait's poll */
static pid_t g_main_pid;               /* the launcher (not a child before its exec) */

/* Async-signal-safe: a flag, a write() and a kill(). A forked child that has
 * not reset its handlers yet does nothing (the pipe is shared). A running
 * reader is stopped right here, so a SIGTERM landing just before
 * kl_wait_child's waitpid() is not lost. */
static void on_sigterm(int sig)
{
    (void)sig;
    if (getpid() != g_main_pid)
        return;
    int e = errno;
    kl_quit_requested = 1;
    pid_t r = (pid_t)kl_wait_pid;
    if (r > 0 && kill(-r, SIGTERM) < 0)
        kill(r, SIGTERM);
    if (g_quit_pipe[1] >= 0) {
        ssize_t w = write(g_quit_pipe[1], "q", 1); /* full pipe: already woken */
        (void)w;
    }
    errno = e;
}

/* No SA_RESTART: a reader's waitpid sees EINTR (kl_wait_child). */
static void sigterm_install(void)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_sigterm;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGTERM, &sa, NULL);
}

static void signals_init(void)
{
    g_main_pid = getpid();
    if (pipe2(g_quit_pipe, O_NONBLOCK | O_CLOEXEC) < 0) {
        log_msg("pipe: %s", strerror(errno));
        g_quit_pipe[0] = g_quit_pipe[1] = -1;
    }
    sigterm_install();
}

/* Empty the self-pipe (kl_quit_requested carries the state). */
static void quit_pipe_drain(void)
{
    char buf[64];
    while (g_quit_pipe[0] >= 0 && read(g_quit_pipe[0], buf, sizeof buf) > 0) {
    }
}

static long long mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int ms_to_next_minute(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    long ms_in_min = (long)(ts.tv_sec % 60) * 1000 + ts.tv_nsec / 1000000;
    return (int)(60000 - ms_in_min) + 50;
}

static void log_msg(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fputs("kindling-launcher: ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
}

/* SIGTERM: kill the cover helper, save the index, exit 0. */
static void app_quit(app_t *a) __attribute__((noreturn));
static void app_quit(app_t *a)
{
    log_msg("SIGTERM: exiting");
    getbooks_free(a->gb); /* kills its jobs */
    a->gb = NULL;
    covers_free(&a->covers);
    exit(0);
}

/* Settings -> Reboot: no cover helper left running, index saved (pause,
 * not free: the app stays usable should the reboot fail). */
static void app_reboot(kl_ui_t *ui, int failed)
{
    app_t *a = ui->app;
    if (!failed) {
        covers_pause(&a->covers);
        return;
    }
    sigterm_install(); /* sys_reboot set SIGTERM to SIG_DFL */
    covers_resume(&a->covers);
}

/* SIGTERM seen inside a wait: the main loop's wait returns KL_IN_TIMEOUT
 * and the loop quits; a dialog's wait (which may just wait again on a
 * timeout) quits right here. */
static kl_in_t quit_seen(app_t *a)
{
    if (!a->ui.want_covers)
        app_quit(a);
    return KL_IN_TIMEOUT;
}

/* ---- powerd integration ------------------------------------------------ */

static int debug_enabled(void)
{
    static int d = -1;
    if (d < 0)
        d = getenv("KINDLING_DEBUG") != NULL;
    return d;
}

static void debug_event(const kindle_event_t *ev)
{
    if (!debug_enabled())
        return;
    switch (ev->type) {
    case KINDLE_EVENT_TAP:
        log_msg("event: tap %d,%d", ev->tap.x, ev->tap.y);
        break;
    case KINDLE_EVENT_LONG_PRESS:
        log_msg("event: long-press %d,%d", ev->long_press.x, ev->long_press.y);
        break;
    case KINDLE_EVENT_SWIPE:
        log_msg("event: swipe %d (%d,%d -> %d,%d)", (int)ev->swipe.dir, ev->swipe.x1, ev->swipe.y1,
                ev->swipe.x2, ev->swipe.y2);
        break;
    default:
        break;
    }
}

static void touch_activity(void)
{
    const char *p = kl_env("KINDLING_ACTIVITY", "/run/kindling-activity");
    if (utimensat(AT_FDCWD, p, NULL, 0) == 0)
        return;
    if (errno == ENOENT) {
        int fd = open(p, O_WRONLY | O_CREAT | O_CLOEXEC | O_NOCTTY, 0644);
        if (fd >= 0)
            close(fd);
    }
}

/* A gesture arrived: powerd's idle timer + the boot-good condition. */
static void got_touch(app_t *a)
{
    touch_activity();
    kl_bootgood_touched(&a->boot);
}

static void fifo_open(app_t *a)
{
    const char *p = kl_env("KINDLING_EVENTS", "/run/kindling-events");
    struct stat st;
    if (stat(p, &st) < 0 && errno == ENOENT) {
        mode_t old = umask(0);
        if (mkfifo(p, 0666) < 0 && errno != EEXIST)
            log_msg("mkfifo %s: %s", p, strerror(errno));
        umask(old);
    } else if (stat(p, &st) == 0 && !S_ISFIFO(st.st_mode)) {
        log_msg("%s is not a FIFO; ignoring powerd events", p);
        a->fifo_fd = -1;
        return;
    }
    a->fifo_fd = open(p, O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (a->fifo_fd < 0)
        log_msg("open %s: %s (no suspend/wake events)", p, strerror(errno));
    a->fifo_len = 0;
}

/* Read pending FIFO lines. Returns bit 1 = suspend seen, bit 2 = wake seen
 * (only the last of the two matters: wake after suspend = 2). */
static int fifo_read(app_t *a)
{
    int last = 0;
    if (a->fifo_fd < 0)
        return 0;
    for (;;) {
        ssize_t r = read(a->fifo_fd, a->fifo_buf + a->fifo_len, sizeof a->fifo_buf - 1 - a->fifo_len);
        if (r <= 0) {
            if (r < 0 && errno == EINTR)
                continue;
            break;
        }
        a->fifo_len += (size_t)r;
        a->fifo_buf[a->fifo_len] = '\0';
        char *nl;
        while ((nl = strchr(a->fifo_buf, '\n')) != NULL) {
            *nl = '\0';
            if (!strcmp(a->fifo_buf, "suspend"))
                last = 1;
            else if (!strcmp(a->fifo_buf, "wake"))
                last = 2;
            else if (!strcmp(a->fifo_buf, "usb"))
                a->usb_pending = 1;
            size_t used = (size_t)(nl + 1 - a->fifo_buf);
            memmove(a->fifo_buf, nl + 1, a->fifo_len - used + 1);
            a->fifo_len -= used;
        }
        if (a->fifo_len >= sizeof a->fifo_buf - 1)
            a->fifo_len = 0; /* garbage line: drop */
    }
    return last;
}

/* Discard everything queued (e.g. events that arrived while a book was open). */
static void fifo_drain(app_t *a)
{
    fifo_read(a);
    a->fifo_len = 0;
}

/* ---- touch ---------------------------------------------------------------- */

static void touch_open(app_t *a)
{
    a->touch = kindle_touch_open();
    a->touch_buffered = 0;
    if (!a->touch) {
        log_msg("no touchscreen found (retrying)");
        a->touch_retry = mono_ms() + 5000;
        return;
    }
    kindle_touch_set_display_size(a->touch, a->ui.w, a->ui.h);
    /* KINDLING_TOUCH_RANGE="minx,maxx,miny,maxy": override the raw axis
     * ranges (calibration aid; also used by the host loop test, whose FIFO
     * "device" has no EVIOCGABS). */
    const char *range = getenv("KINDLING_TOUCH_RANGE");
    int x0, x1, y0, y1;
    if (range && sscanf(range, "%d,%d,%d,%d", &x0, &x1, &y0, &y1) == 4 && x1 > x0 && y1 > y0) {
        kindle_gesture_t *g = kindle_touch_gesture(a->touch);
        kindle_gesture_init(g, x0, x1, y0, y1, a->ui.w, a->ui.h, g->flags);
    }
    log_msg("touch: %s", kindle_touch_name(a->touch));
}

static void touch_close(app_t *a)
{
    kindle_touch_close(a->touch);
    a->touch = NULL;
    a->touch_buffered = 0;
}

/* One non-blocking-ish gesture read. 1 = event, 0 = none, -1 = device lost.
 * (kindle_touch_read_timeout(…, 0, …) never reads the fd, hence 1 ms.) */
static int touch_poll_once(app_t *a, kindle_event_t *ev)
{
    int r = kindle_touch_read_timeout(a->touch, 1, ev);
    if (r < 0) {
        log_msg("touch device error; reopening");
        touch_close(a);
        a->touch_retry = mono_ms() + 1000;
    }
    a->touch_buffered = r == 1;
    if (r == 1)
        debug_event(ev);
    return r;
}

/* 1 while the background covers must not re-sort the book list: only the
 * main loop may (a dialog's screen holds row indices into it), and never under
 * the finger in an Organize shelf view (a tap or a Select checkbox would hit
 * another book). The held re-sort applies on leaving that view. */
static int sort_held(const app_t *a, const kl_ui_t *ui)
{
    return !ui->want_covers || (a->screen == SCREEN_ORGANIZE && a->org.view == ORG_SHELF);
}

static kl_in_t app_wait(kl_ui_t *ui, kindle_event_t *ev, int timeout_ms)
{
    app_t *a = ui->app;
    long long deadline = timeout_ms < 0 ? -1 : mono_ms() + timeout_ms;
    ev->type = KINDLE_EVENT_NONE;
    for (;;) {
        if (kl_quit_requested)
            return quit_seen(a);
        if (ui->want_covers && a->wake_pending)
            return KL_IN_WAKE; /* a wake that closed a dialog: the main loop rescans */
        if (ui->want_usb && a->usb_pending) {
            a->usb_pending = 0;
            return KL_IN_USB;
        }
        if (!a->touch && mono_ms() >= a->touch_retry)
            touch_open(a);
        if (a->touch && a->touch_buffered && touch_poll_once(a, ev) == 1) {
            got_touch(a);
            return KL_IN_EVENT;
        }

        long cur_min = (long)(time(NULL) / 60);
        if (cur_min != a->clock_min) {
            a->clock_min = cur_min;
            return KL_IN_TICK;
        }
        if (ui->want_covers && a->covers_pending)
            return KL_IN_COVERS;
        if (ui->want_covers && a->gb_pending)
            return KL_IN_FETCH;
        long long now = mono_ms();
        int wait = ms_to_next_minute();
        a->covers.hold_sort = sort_held(a, ui); /* a held re-sort is no reason to tick */
        if (covers_busy(&a->covers) && wait > KL_COVER_TICK_MS)
            wait = KL_COVER_TICK_MS;
        if (getbooks_busy(a->gb) && wait > KL_COVER_TICK_MS)
            wait = KL_COVER_TICK_MS;
        if (deadline >= 0) {
            long long left = deadline - now;
            if (left <= 0)
                return KL_IN_TIMEOUT;
            if (left < wait)
                wait = (int)left;
        }
        int lp = a->touch ? kindle_gesture_timeout_ms(kindle_touch_gesture(a->touch), now) : -1;
        if (lp >= 0 && lp < wait)
            wait = lp;
        if (!a->touch) {
            int r = (int)(a->touch_retry - now);
            if (r < 0)
                r = 0;
            if (r < wait)
                wait = r;
        }

        struct pollfd pfd[3];
        int n = 0, ti = -1, fi = -1, qi = -1;
        if (g_quit_pipe[0] >= 0) {
            pfd[n] = (struct pollfd){g_quit_pipe[0], POLLIN, 0};
            qi = n++;
        }
        if (a->touch) {
            pfd[n] = (struct pollfd){kindle_touch_fd(a->touch), POLLIN, 0};
            ti = n++;
        }
        if (a->fifo_fd >= 0) {
            pfd[n] = (struct pollfd){a->fifo_fd, POLLIN, 0};
            fi = n++;
        }
        int rc = poll(pfd, (nfds_t)n, wait);
        if (rc < 0) {
            if (errno == EINTR)
                continue; /* kl_quit_requested is checked at the top */
            log_msg("poll: %s", strerror(errno));
            usleep(100000);
            continue;
        }
        if (qi >= 0 && (pfd[qi].revents & POLLIN))
            quit_pipe_drain();
        if (fi >= 0 && (pfd[fi].revents & POLLIN)) {
            int f = fifo_read(a);
            if (f == 1) {
                log_msg("powerd: suspend");
                ui_draw_sleep(ui);
                /* Wait for the wake line (or any input) without a deadline. */
                for (;;) {
                    struct pollfd w[2] = {{a->fifo_fd, POLLIN, 0}, {g_quit_pipe[0], POLLIN, 0}};
                    if (poll(w, g_quit_pipe[0] >= 0 ? 2 : 1, 30000) > 0) {
                        if (w[1].revents & POLLIN)
                            quit_pipe_drain();
                        if (fifo_read(a) == 2)
                            break;
                    }
                    if (kl_quit_requested)
                        return quit_seen(a);
                    /* Fall back: if powerd died or the suspend aborted
                     * without a wake line, a touch gets us back. */
                    if (a->touch) {
                        struct pollfd t = {kindle_touch_fd(a->touch), POLLIN, 0};
                        if (poll(&t, 1, 0) > 0)
                            break;
                    }
                }
                f = 2;
            }
            if (f == 2) {
                log_msg("powerd: wake");
                a->wake_pending = 1;
                if (a->touch) { /* drop the wake-up touches */
                    kindle_event_t junk;
                    while (touch_poll_once(a, &junk) == 1) {
                    }
                }
                return KL_IN_WAKE;
            }
        }
        if (ti >= 0 && a->touch && (pfd[ti].revents & (POLLIN | POLLERR | POLLHUP))) {
            if (touch_poll_once(a, ev) == 1) {
                got_touch(a);
                return KL_IN_EVENT;
            }
        } else if (a->touch && lp >= 0 && lp <= wait) {
            if (touch_poll_once(a, ev) == 1) { /* long press deadline */
                got_touch(a);
                return KL_IN_EVENT;
            }
        }
        if (rc == 0) { /* no input: background covers, Get Books jobs */
            a->covers.hold_sort = sort_held(a, ui);
            a->covers_pending |= covers_tick(&a->covers, mono_ms());
            a->gb_pending |= getbooks_tick(a->gb);
            if (getbooks_downloading(a->gb) && mono_ms() - a->gb_awake_ms >= 30000) {
                touch_activity(); /* keep awake while a book downloads */
                a->gb_awake_ms = mono_ms();
            }
            if (ui->want_covers && a->covers_pending)
                return KL_IN_COVERS;
            if (ui->want_covers && a->gb_pending)
                return KL_IN_FETCH;
        }
    }
}

/* ---- screens ---------------------------------------------------------------- */

static void draw_screen(app_t *a)
{
    kl_ui_t *ui = &a->ui;
    statusbar_draw(ui);
    switch (a->screen) {
    case SCREEN_HOME:
        home_draw(&a->home, ui);
        break;
    case SCREEN_SETTINGS:
        settings_draw(&a->settings, ui);
        break;
    case SCREEN_ORGANIZE:
        organize_draw(&a->org, ui);
        break;
    case SCREEN_GETBOOKS:
        getbooks_draw(a->gb, ui);
        break;
    default:
        break;
    }
    ui_nav(ui, a->screen);
}

static void redraw(app_t *a)
{
    a->clock_min = (long)(time(NULL) / 60);
    draw_screen(a);
    ui_full_refresh(&a->ui);
    /* The first full refresh that the EPDC reports as done counts for the
     * boot-good condition. */
    if (!a->boot.refreshed && !a->ui.render_only && kindle_fb_wait(a->ui.fb) == 0)
        kl_bootgood_refreshed(&a->boot);
}

/* The reader may have changed the framebuffer (rotation, bpp, inversion):
 * map it again and re-read the geometry. */
static void reopen_display(app_t *a)
{
    kindle_fb_close(a->ui.fb);
    a->ui.fb = NULL;
    for (int i = 0; i < 10 && !a->ui.fb; i++) {
        a->ui.fb = kindle_fb_open();
        if (!a->ui.fb)
            usleep(200000);
    }
    if (!a->ui.fb) {
        log_msg("cannot reopen framebuffer: %s", strerror(errno));
        exit(1); /* runit restarts us */
    }
    a->ui.w = kindle_fb_width(a->ui.fb);
    a->ui.h = kindle_fb_height(a->ui.fb);
}

static void show_open_error(app_t *a, const char *path, int rc)
{
    const char *name = strrchr(path, '/');
    name = name ? name + 1 : path;
    char reason[512], msg[1024];
    reader_strerror(rc, reason, sizeof reason);
    snprintf(msg, sizeof msg, "kindling-reader could not open:\n%s\n\n%s", name, reason);
    log_msg("dialog: Cannot open book (%s)", name);
    draw_screen(a);
    ui_full_refresh(&a->ui);
    ui_message(&a->ui, "Cannot open book", msg, 10000);
}

/* A book the reader can't open (MOBI, AZW, CBR, DJVU, TXT...): it stays in
 * the library, but tapping it only explains why nothing opens. */
static void show_unsupported(app_t *a, const char *path)
{
    const char *name = strrchr(path, '/');
    name = name ? name + 1 : path;
    const char *label = kl_format_label(kl_format_of(name));
    char msg[1024];
    snprintf(msg, sizeof msg,
             "%s books can't be opened yet.\n\n%s\n\n"
             "The reader opens EPUB, PDF, CBZ, FB2 and XPS.",
             *label ? label : "These", name);
    log_msg("dialog: %s books can't be opened yet (%s)", *label ? label : "These", name);
    draw_screen(a);
    ui_full_refresh(&a->ui);
    ui_message(&a->ui, "Not supported yet", msg, 10000);
}

/* Rescan the library; Organize's rows index into it, so reload them too. */
static void library_rescan(app_t *a)
{
    home_rescan(&a->home);
    organize_load(&a->org);
}

/* Run the reader on path (formats it can't open only get a message); the
 * caller redraws afterwards. */
static void open_file(app_t *a, const char *path)
{
    log_msg("open: %s", path);
    const char *name = strrchr(path, '/');
    name = name ? name + 1 : path;
    if (!reader_handles(kl_format_of(name))) {
        show_unsupported(a, path);
        return;
    }
    if (!reader_available(reader_bin())) {
        log_msg("kindling-reader not found at %s", reader_bin());
        show_open_error(a, path, -1);
        return;
    }
    /* For Settings > Display > Sleep screen: Book cover (failures only logged) */
    char key[17];
    if (kl_book_key(path, key) < 0) {
        log_msg("last-book: cannot key %s", path);
    } else {
        if (kl_last_book_write(kl_kindling_dir(), path, key) < 0)
            log_msg("last-book: cannot write: %s", strerror(errno));
        covers_opened(&a->covers, path, key); /* sorts it first on return, keyed or not */
    }
    ui_notice(&a->ui, "Opening\xe2\x80\xa6", name); /* first: the pause may take 1 s */
    covers_pause(&a->covers); /* no cover helper while a book is open */
    kindle_fb_wait(a->ui.fb);
    /* Hand the touchscreen to the reader and stop polling while it runs. */
    touch_close(a);
    int rc = reader_launch(reader_bin(), path);
    log_msg("kindling-reader exited: %d", rc);
    if (kl_quit_requested)
        app_quit(a); /* SIGTERM while reading: the reader was stopped */
    reopen_display(a); /* a reader that failed early leaves our "Opening" screen */
    fifo_drain(a); /* suspend/wake while reading: we redraw anyway */
    touch_open(a);
    covers_resume(&a->covers);
    library_rescan(a); /* books may have been added while reading; the book
                        * just read moves to the front (covers_attach) */
    if (rc != 0)
        show_open_error(a, path, rc);
}

/* ---- USB file transfer ------------------------------------------------------ */

/* Re-read the usb service's state: the Connected screen (attach first, then
 * a rescan and Home) when a computer just came (kl_usb_edge_update), or
 * connect (the Home button); then the Home button up to date. After an eject
 * or Stop with the cable still in, nothing attaches on its own: the button
 * does. */
static void usb_check(app_t *a, int connect)
{
    kl_usb_state_t st;
    kl_usb_state_read(&st);
    if (kl_usb_edge_update(&a->usb_edge, &st) || connect) {
        covers_pause(&a->covers); /* nothing may hold documents/ open */
        usbfiles_screen(&a->ui);
        covers_resume(&a->covers);
        kl_usb_edge_used(&a->usb_edge);
        library_rescan(a); /* books may have been added or deleted on the computer */
        a->screen = SCREEN_HOME;
        connect = 1;
        kl_usb_state_read(&st);
        kl_usb_edge_update(&a->usb_edge, &st); /* unplugged meanwhile: connection over */
    }
    int b = kl_usb_wants_button(&st, kl_usb_charger_online(), &a->usb_edge);
    int changed = b != a->home.usb_button;
    if (changed) {
        a->home.usb_button = b;
        log_msg("usbfiles: connect button %s", b ? "shown" : "hidden");
    }
    if (connect || (changed && a->screen == SCREEN_HOME))
        redraw(a);
}

static void handle_event(app_t *a, const kindle_event_t *ev)
{
    kl_ui_t *ui = &a->ui;
    if (ev->type == KINDLE_EVENT_TAP) {
        int nav = kl_nav_hit(ui->w, ui->h, ev->tap.x, ev->tap.y);
        if (nav >= 0) {
            if (nav == SCREEN_SETTINGS)
                settings_reset(&a->settings); /* always opens on the main screen */
            if (nav == SCREEN_GETBOOKS)
                getbooks_enter(a->gb); /* presets, network state; sends nothing */
            if ((screen_t)nav != a->screen) {
                a->screen = (screen_t)nav;
                if (a->screen == SCREEN_ORGANIZE)
                    organize_load(&a->org); /* pick up shelves made over scp */
                ui_flash(ui, ui_nav_key(ui, nav));
            } else if (a->screen == SCREEN_HOME) {
                a->home.page = 0; /* tapping Home again: back to page 1 */
            }
            redraw(a);
            return;
        }
        if (kindle_rect_contains(kl_status_rect(ui->w, ui->h), ev->tap.x, ev->tap.y)) {
            statusbar_update(ui);
            return;
        }
    }
    switch (a->screen) {
    case SCREEN_HOME: {
        home_action_t act = home_handle_event(&a->home, ui, ev);
        switch (act.type) {
        case HOME_ACTION_OPEN_FILE:
            open_file(a, act.filepath);
            redraw(a);
            usb_check(a, 0); /* a computer may have closed the book */
            break;
        case HOME_ACTION_USB_CONNECT:
            log_msg("usbfiles: connect tapped");
            usb_check(a, 1);
            break;
        case HOME_ACTION_NEXT_PAGE:
        case HOME_ACTION_PREV_PAGE:
        case HOME_ACTION_REFRESH:
            redraw(a);
            break;
        case HOME_ACTION_NONE:
            break;
        }
        break;
    }
    case SCREEN_ORGANIZE: {
        kl_action_t act = organize_handle(&a->org, ui, ev);
        if (act.type == KL_ACT_RESCAN) {
            library_rescan(a);
            redraw(a);
        } else if (act.type == KL_ACT_REDRAW) {
            organize_load(&a->org); /* rows may have changed while a dialog waited */
            redraw(a);
        }
        break;
    }
    case SCREEN_SETTINGS: {
        kl_action_t act = settings_handle(&a->settings, ui, ev);
        if (act.type == KL_ACT_REDRAW || act.type == KL_ACT_BACK)
            redraw(a);
        break;
    }
    case SCREEN_GETBOOKS: {
        kl_action_t act = getbooks_handle(a->gb, ui, ev);
        switch (act.type) {
        case KL_ACT_OPEN_FILE:
            open_file(a, act.path);
            redraw(a);
            usb_check(a, 0); /* a computer may have closed the book */
            break;
        case KL_ACT_RESCAN:
            library_rescan(a);
            redraw(a);
            break;
        case KL_ACT_SETTINGS_NETWORK:
            settings_open_group(&a->settings, SET_G_NETWORK);
            a->screen = SCREEN_SETTINGS;
            redraw(a);
            break;
        case KL_ACT_REDRAW:
        case KL_ACT_BACK:
            redraw(a);
            break;
        case KL_ACT_NONE:
            break;
        }
        break;
    }
    default:
        break;
    }
}

/* Import kindling/wifi.txt at startup (if present) and tell the user. */
static void startup_wifi_import(app_t *a)
{
    if (access(wifi_import_path(), F_OK) != 0)
        return;
    char msg[600];
    int r = wifi_import(msg, sizeof msg);
    log_msg("wifi.txt import: %d", r);
    ui_message(&a->ui, r > 0 ? "WiFi import" : "WiFi import failed", msg, 15000);
    redraw(a);
}

/* ---- setup -------------------------------------------------------------------- */

static int load_fonts(kl_ui_t *ui)
{
    const char *cands[] = {getenv("KINDLING_FONT"), KL_DEFAULT_FONT, KL_FALLBACK_FONT};
    for (size_t i = 0; i < KL_ARRAY_LEN(cands); i++) {
        if (!cands[i] || !*cands[i])
            continue;
        ui->font_l = kindle_font_load(cands[i], 30);
        ui->font_m = kindle_font_load(cands[i], 24);
        ui->font_s = kindle_font_load(cands[i], 19);
        ui->font_xs = kindle_font_load(cands[i], 14); /* optional */
        if (ui->font_l && ui->font_m && ui->font_s)
            return 0;
        kindle_font_free(ui->font_l);
        kindle_font_free(ui->font_m);
        kindle_font_free(ui->font_s);
        kindle_font_free(ui->font_xs);
        ui->font_l = ui->font_m = ui->font_s = ui->font_xs = NULL;
        log_msg("cannot load font %s", cands[i]);
    }
    return -1;
}

static void free_fonts(kl_ui_t *ui)
{
    kindle_font_free(ui->font_l);
    kindle_font_free(ui->font_m);
    kindle_font_free(ui->font_s);
    kindle_font_free(ui->font_xs);
}

/* ---- --render-screens ------------------------------------------------------------ */

static int write_pgm(kindle_fb_t *fb, const char *dir, const char *name)
{
    char path[PATH_MAX];
    snprintf(path, sizeof path, "%s/%s.pgm", dir, name);
    FILE *f = fopen(path, "wb");
    if (!f) {
        log_msg("%s: %s", path, strerror(errno));
        return -1;
    }
    int w = kindle_fb_width(fb), h = kindle_fb_height(fb);
    fprintf(f, "P5\n%d %d\n255\n", w, h);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            fputc(kindle_fb_get_pixel(fb, x, y), f);
    int bad = ferror(f);
    if (fclose(f) != 0 || bad)
        return -1;
    printf("%s\n", path);
    return 0;
}

static kl_in_t render_wait(kl_ui_t *ui, kindle_event_t *ev, int timeout_ms)
{
    (void)ui;
    (void)timeout_ms;
    ev->type = KINDLE_EVENT_NONE;
    return KL_IN_TIMEOUT;
}

typedef struct {
    const char *dir;
    int *n, *rc;
} shot_ctx_t;

/* kl_shot_fn for the screens other modules render (same names as SHOT). */
static void render_shot(kl_ui_t *ui, const char *label, void *ctx)
{
    shot_ctx_t *c = ctx;
    char name[96];
    snprintf(name, sizeof name, "%02d-%s", ++*c->n, label);
    *c->rc |= write_pgm(ui->fb, c->dir, name);
}

static int render_screens(app_t *a, const char *dir)
{
    kl_ui_t *ui = &a->ui;
    int rc = 0, n = 0;
    char name[64];
#define SHOT(label)                                              \
    do {                                                         \
        snprintf(name, sizeof name, "%02d-%s", ++n, label);      \
        rc |= write_pgm(ui->fb, dir, name);                      \
    } while (0)

    a->screen = SCREEN_HOME;
    draw_screen(a);
    SHOT("home");
    if (a->home.view.n > KL_GRID_COLS * KL_GRID_ROWS) {
        a->home.page = 1;
        draw_screen(a);
        SHOT("home-page2");
        a->home.page = 0;
    }
    for (int i = 0; i < a->home.ntabs; i++) {
        if (strcmp(a->home.tabs[i], "One Piece") == 0) {
            a->home.tab = i + 1;
            home_refilter(&a->home);
            draw_screen(a);
            SHOT("home-shelf");
            a->home.tab = 0;
            home_refilter(&a->home);
        }
    }
    {
        /* more shelves than one tab page holds: the fixture's three plus
         * made-up names; "One Piece" selected, its tab page shown */
        static const char *const many[] = {"Comics", "Detective Stories", "Essays and Letters",
                                           "History", "Mythology", "One Piece", "Philosophy",
                                           "Poetry", "Science Fiction", "Travel Writing"};
        char *names[KL_ARRAY_LEN(many)];
        memcpy(names, many, sizeof names);
        char **real = a->home.tabs;
        int nreal = a->home.ntabs;
        a->home.tabs = names;
        a->home.ntabs = (int)KL_ARRAY_LEN(many);
        a->home.tab = 6; /* "One Piece" */
        a->home.tab_page = 0;
        a->home.tab_follow = 1;
        kl_view_free(&a->home.view);
        kl_library_filter(&a->home.books, "One Piece", 0, "", &a->home.view);
        draw_screen(a);
        SHOT("home-tabs-paged");
        a->home.tabs = real;
        a->home.ntabs = nreal;
        a->home.tab = 0;
        home_refilter(&a->home);
    }
    kl_strlcpy(a->home.query, "zzz", sizeof a->home.query);
    home_refilter(&a->home);
    draw_screen(a);
    SHOT("home-search-nomatch");
    {
        /* typing "one": the strip lists the One Piece books; then Done */
        kindle_kbd_t k;
        kl_strlcpy(a->home.query, "one", sizeof a->home.query);
        home_refilter(&a->home);
        kindle_kbd_init(&k, kl_typing_layout(ui->w, ui->h).kbd, ui->font_m, a->home.query,
                        sizeof a->home.query - 1, "Done");
        home_draw_typing(&a->home, ui, &k, 0);
        SHOT("home-typing");
        draw_screen(a);
        SHOT("home-search-results");
    }
    a->home.query[0] = '\0';
    home_refilter(&a->home);
    /* USB file transfer: the manual Connect button, the Connected screen and
     * a busy attach */
    a->home.usb_button = 1;
    draw_screen(a);
    SHOT("home-usb-connect");
    a->home.usb_button = 0;
    usbfiles_draw(ui);
    SHOT("usb-connected");
    {
        char m[256];
        usbfiles_busy_msg("812 kindling-reader", m, sizeof m);
        draw_screen(a);
        ui_dialog_draw(ui, "Can't connect", m, "OK", NULL);
        SHOT("usb-connect-busy");
    }
    usbfiles_draw(ui);
    ui_dialog_draw(ui, KL_USB_STOP_BUSY_TITLE, KL_USB_STOP_BUSY_MSG, "OK", NULL);
    SHOT("usb-stop-busy");
    draw_screen(a);
    show_unsupported(a, "/mnt/storage/documents/Example.mobi");
    SHOT("unsupported-format");
    draw_screen(a);
    show_open_error(a, "/mnt/storage/documents/Example.epub", -1);
    SHOT("reader-missing");
    draw_screen(a);
    show_open_error(a, "/mnt/storage/documents/Broken.epub", KL_READER_EXIT_OPEN);
    SHOT("reader-open-failed");
    a->screen = SCREEN_ORGANIZE;
    a->org.view = ORG_SHELVES;
    organize_load(&a->org);
    draw_screen(a);
    SHOT("organize-shelves");
    a->org.view = ORG_SHELF;
    kl_strlcpy(a->org.shelf, "Comics", sizeof a->org.shelf);
    organize_load(&a->org);
    draw_screen(a);
    SHOT("organize-shelf");
    {
        char m[512];
        snprintf(m, sizeof m, "Delete the shelf \xe2\x80\x9c%s\xe2\x80\x9d? Its %d %s to Unshelved. "
                 "No book is deleted.", a->org.shelf, a->org.rows.n,
                 a->org.rows.n == 1 ? "book moves" : "books move");
        ui_confirm(ui, "Delete shelf", m, "Cancel", "Delete");
        SHOT("organize-delete-shelf-confirm");
    }
    kl_strlcpy(a->org.shelf, "Science Fiction", sizeof a->org.shelf);
    organize_load(&a->org);
    a->org.selecting = 1;
    for (int i = 0; i < a->org.rows.n && i < 3; i += 2)
        a->org.sel[i] = 1; /* rows 1 and 3 checked */
    draw_screen(a);
    SHOT("organize-select");
    {
        /* Select -> Delete: three names (a long one cut), "and 2 more" */
        char *const sel[] = {
            "/mnt/storage/documents/Comics/Little Nemo in Slumberland, Volume 1 (1905-1907) - "
            "The Complete Sunday Pages, Restored Edition.cbz",
            "/mnt/storage/documents/Comics/Krazy Kat 1922.cbr",
            "/mnt/storage/documents/One Piece/One Piece 1.cbz",
            "/mnt/storage/documents/One Piece/One Piece 2.cbz",
            "/mnt/storage/documents/One Piece/One Piece 3.cbz"};
        char m[1024];
        organize_delete_msg(sel, 5, 75431234, m, sizeof m);
        draw_screen(a);
        ui_confirm(ui, "Delete books", m, "Cancel", "Delete");
        SHOT("organize-select-delete-confirm");
    }
    a->org.selecting = 0;
    a->org.view = ORG_SHELVES;
    a->org.shelf[0] = '\0';
    organize_load(&a->org);
    a->screen = SCREEN_GETBOOKS;
    kindle_fb_clear(ui->fb, KINDLE_WHITE);
    statusbar_draw(ui);
    ui_nav(ui, SCREEN_GETBOOKS);
    {
        shot_ctx_t sc = {dir, &n, &rc};
        getbooks_render_shots(a->gb, ui, render_shot, &sc);
    }
    a->screen = SCREEN_ORGANIZE;
    {
        /* typographic covers: cover box, no-author cover, thumbnail */
        kindle_fb_clear(ui->fb, KINDLE_WHITE);
        kindle_rect_t row = {0, 120, ui->w, KL_COVER_H + 40};
        kindle_rect_t c0 = kl_grid_cell(row, 3, 1, 0), c1 = kl_grid_cell(row, 3, 1, 1),
                      c2 = kl_grid_cell(row, 3, 1, 2);
        ui_typo_cover(ui, kl_tile_cover(c0),
                      "Little Nemo in Slumberland, Volume 1 - The Complete Sunday Pages",
                      "Winsor McCay", KL_FMT_EPUB);
        ui_typo_cover(ui, kl_tile_cover(c1), "The Time Machine", NULL, KL_FMT_MOBI);
        kindle_rect_t th = {c2.x + (c2.w - KL_THUMB_W) / 2, c2.y + 8, KL_THUMB_W, KL_THUMB_H};
        ui_typo_cover(ui, th, "Ulysses", "James Joyce", KL_FMT_TXT);
        th.x -= 60;
        ui_typo_cover(ui, th, "Dracula", NULL, KL_FMT_EPUB);
        th.x += 120;
        ui_typo_cover(ui, th, "Emma", NULL, KL_FMT_MOBI);
        SHOT("typo-covers");
    }
    draw_screen(a);
    {
        const char *const labels[] = {"Move to\xe2\x80\xa6", "Rename", "Delete", "Cancel"};
        ui_choose(ui, "Dracula", "Dracula.epub", labels, 4);
        SHOT("choose-book");
    }
    {
        const char *const shelves[] = {"Comics", "Science Fiction", "Poetry", "Unshelved"};
        ui_pick(ui, "Move to shelf", shelves, 4, 1);
        SHOT("pick-shelf");
    }
    {
        kindle_kbd_t k;
        kindle_kbd_init(&k, kindle_kbd_area(ui->w, ui->h), ui->font_m, "One Pie", 120, "OK");
        ui_text_entry_draw(ui, "New shelf", &k, "A shelf or file with that name already exists.");
        SHOT("entry-new-shelf");
    }
    a->screen = SCREEN_SETTINGS;
    {
        shot_ctx_t sc = {dir, &n, &rc};
        settings_render_shots(&a->settings, ui, render_shot, &sc);
    }
    {
        /* paged text view: 40 numbered paragraphs that wrap */
        char *t = malloc(40 * 200);
        if (t) {
            size_t o = 0;
            for (int i = 1; i <= 40; i++)
                o += (size_t)snprintf(t + o, 200,
                                      "line %d: The quick brown fox jumps over the lazy dog, "
                                      "then the lazy dog wakes up and chases the quick brown "
                                      "fox around the whole farm yard.\n", i);
            ui_text_view_render(ui, "Text view", "test.txt", t, o, 0);
            SHOT("textview-start");
            ui_text_view_render(ui, "Text view", "test.txt", t, o, INT_MAX);
            SHOT("textview-end");
            free(t);
        }
    }
    a->screen = SCREEN_HOME;
    ui_draw_sleep(ui);
    SHOT("sleep");
#undef SHOT
    return rc;
}

int main(int argc, char **argv)
{
    const char *render_dir = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--render-screens") && i + 1 < argc) {
            render_dir = argv[++i];
        } else if (!strcmp(argv[i], "--version")) {
            printf("kindling-launcher %s\n", kl_version());
            return 0;
        } else {
            fprintf(stderr, "usage: %s [--render-screens DIR | --version]\n", argv[0]);
            return 2;
        }
    }
    signal(SIGPIPE, SIG_IGN);

    static app_t app;
    app_t *a = &app;
    memset(a, 0, sizeof *a);
    a->fifo_fd = -1;
    a->ui.app = a;
    kl_usb_edge_init(&a->usb_edge);
    covers_init(&a->covers, kl_storage_root(), reader_bin(), render_dir == NULL);
    home_init(&a->home, &a->covers);
    organize_init(&a->org, &a->home.books, &a->covers);
    settings_init(&a->settings);
    a->gb = getbooks_new(&a->home.books);
    if (!a->gb) {
        log_msg("getbooks: out of memory");
        return 1;
    }

    if (load_fonts(&a->ui) < 0) {
        log_msg("no usable font (set KINDLING_FONT)");
        if (!render_dir)
            sleep(5); /* don't spin under runit */
        return 1;
    }

    if (render_dir) {
        a->ui.fb = kindle_fb_open_mem(KINDLE_MOCK_WIDTH, KINDLE_MOCK_HEIGHT, 0, NULL);
        if (!a->ui.fb)
            return 1;
        a->ui.w = kindle_fb_width(a->ui.fb);
        a->ui.h = kindle_fb_height(a->ui.fb);
        a->ui.render_only = 1;
        a->ui.wait = render_wait;
        int rc = render_screens(a, render_dir);
        getbooks_free(a->gb);
        covers_free(&a->covers);
        home_free(&a->home);
        organize_free(&a->org);
        kindle_fb_close(a->ui.fb);
        free_fonts(&a->ui);
        return rc ? 1 : 0;
    }

    a->ui.fb = kindle_fb_open();
    if (!a->ui.fb) {
        log_msg("cannot open framebuffer: %s", strerror(errno));
        sleep(5);
        return 1;
    }
    a->ui.w = kindle_fb_width(a->ui.fb);
    a->ui.h = kindle_fb_height(a->ui.fb);
    a->ui.wait = app_wait;
    a->ui.reboot = app_reboot;
    signals_init();
    log_msg("version %s, display %dx%d, storage %s", kl_version(), a->ui.w, a->ui.h,
            kl_storage_root());

    kl_bootgood_init(&a->boot, mono_ms());
    {
        /* Test hook: shorter boot-good delay (host loop test). */
        const char *ms = getenv("KINDLING_BOOTGOOD_MS");
        if (ms && *ms)
            a->boot.min_ms = atoll(ms);
    }
    fifo_open(a);
    touch_open(a);
    a->screen = SCREEN_HOME;
    redraw(a);
    startup_wifi_import(a);
    usb_check(a, 0); /* restarted while a computer had the drive */

    for (;;) {
        kindle_event_t ev;
        long long bg = kl_bootgood_wait_ms(&a->boot, mono_ms());
        int timeout = bg < 0 ? -1 : (int)(bg > 3600000 ? 3600000 : bg);
        a->ui.want_covers = 1;
        a->ui.want_usb = 1;
        kl_in_t in = a->ui.wait(&a->ui, &ev, timeout);
        a->ui.want_covers = 0;
        a->ui.want_usb = 0;
        if (kl_quit_requested)
            app_quit(a);
        kl_bootgood_check(&a->boot, mono_ms());
        switch (in) {
        case KL_IN_EVENT:
            handle_event(a, &ev);
            break;
        case KL_IN_TICK:
            statusbar_update(&a->ui);
            usb_check(a, 0); /* the charger may have come or gone (the button) */
            break;
        case KL_IN_WAKE:
            a->wake_pending = 0;
            library_rescan(a); /* books may have come in over USB/scp */
            redraw(a);
            usb_check(a, 0);
            break;
        case KL_IN_USB:
            log_msg("usbfiles: state changed");
            usb_check(a, 0);
            break;
        case KL_IN_COVERS: {
            int bits = a->covers_pending;
            a->covers_pending = 0;
            if (bits & KL_COVERS_RESORTED) {
                home_refilter(&a->home);
                organize_load(&a->org); /* row indices went stale */
                if (a->screen == SCREEN_HOME || a->screen == SCREEN_ORGANIZE)
                    redraw(a);
            } else if ((bits & KL_COVERS_TILES) && a->screen == SCREEN_HOME) {
                home_covers_changed(&a->home, &a->ui);
            } else if ((bits & KL_COVERS_TILES) && a->screen == SCREEN_ORGANIZE) {
                organize_covers_changed(&a->org, &a->ui);
            }
            break;
        }
        case KL_IN_FETCH: {
            int bits = a->gb_pending;
            a->gb_pending = 0;
            if (bits & GB_RESCAN) {
                library_rescan(a); /* the new book shows on Home and in Organize */
                if (a->screen == SCREEN_HOME || a->screen == SCREEN_ORGANIZE)
                    redraw(a);
            }
            if (a->screen == SCREEN_GETBOOKS)
                getbooks_changed(a->gb, &a->ui, bits);
            break;
        }
        case KL_IN_TIMEOUT:
            break;
        }
    }
}
