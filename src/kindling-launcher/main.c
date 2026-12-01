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
 * a full GC16 refresh.
 *
 * Boot-loop guard (bootgood.h): once this process has run for 60 s, shown a
 * full refresh and seen a touch, it deletes kindling/boot.attempts and
 * kindling/update.trial so the boot switcher counts this boot as good.
 */
#define _GNU_SOURCE
#include "bootgood.h"
#include "koreader.h"
#include "reader.h"
#include "paths.h"
#include "ui.h"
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
    home_t home;
    filemgr_t files;
    settings_t settings;
    kl_bootgood_t boot;      /* boot-loop counter: "this boot is good" */
} app_t;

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

static void log_msg(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void log_msg(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fputs("kindling-launcher: ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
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
            size_t used = (size_t)(nl + 1 - a->fifo_buf);
            memmove(a->fifo_buf, nl + 1, a->fifo_len - used + 1);
            a->fifo_len -= used;
        }
        if (a->fifo_len >= sizeof a->fifo_buf - 1)
            a->fifo_len = 0; /* garbage line: drop */
    }
    return last;
}

/* Discard everything queued (e.g. events that arrived while KOReader ran). */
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

static kl_in_t app_wait(kl_ui_t *ui, kindle_event_t *ev, int timeout_ms)
{
    app_t *a = ui->app;
    long long deadline = timeout_ms < 0 ? -1 : mono_ms() + timeout_ms;
    ev->type = KINDLE_EVENT_NONE;
    for (;;) {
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
        long long now = mono_ms();
        int wait = ms_to_next_minute();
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

        struct pollfd pfd[2];
        int n = 0, ti = -1, fi = -1;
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
                continue;
            log_msg("poll: %s", strerror(errno));
            usleep(100000);
            continue;
        }
        if (fi >= 0 && (pfd[fi].revents & POLLIN)) {
            int f = fifo_read(a);
            if (f == 1) {
                log_msg("powerd: suspend");
                ui_draw_sleep(ui);
                /* Wait for the wake line (or any input) without a deadline. */
                for (;;) {
                    struct pollfd w = {a->fifo_fd, POLLIN, 0};
                    if (poll(&w, 1, 30000) > 0 && fifo_read(a) == 2)
                        break;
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
    case SCREEN_FILES:
        filemgr_draw(&a->files, ui);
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

/* KOReader may have changed the framebuffer (rotation, bpp, inversion):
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

static void show_open_error(app_t *a, const char *path, int rc, int native)
{
    const char *name = strrchr(path, '/');
    name = name ? name + 1 : path;
    char reason[512], msg[1024];
    if (native)
        reader_strerror(rc, reason, sizeof reason);
    else
        koreader_strerror(rc, reason, sizeof reason);
    snprintf(msg, sizeof msg, "%s:\n%s\n\n%s",
             native ? "kindling-reader could not open" : "KOReader failed to open", name, reason);
    log_msg("dialog: Cannot open book (%s)", name);
    draw_screen(a);
    ui_full_refresh(&a->ui);
    ui_message(&a->ui, "Cannot open book", msg, 10000);
}

/* Run the reader (or KOReader, per format / fallback) on path; the caller redraws afterwards. */
static void open_file(app_t *a, const char *path)
{
    log_msg("open: %s", path);
    const char *name = strrchr(path, '/');
    name = name ? name + 1 : path;
    int native = reader_handles(kl_format_of(name));
    if (native && !reader_available(reader_bin())) {
        log_msg("kindling-reader not found at %s, using KOReader", reader_bin());
        native = 0;
    }
    if (!native && !koreader_available(koreader_dir())) {
        log_msg("KOReader not found in %s", koreader_dir());
        show_open_error(a, path, -1, 0);
        return;
    }
    ui_notice(&a->ui, "Opening\xe2\x80\xa6", name);
    kindle_fb_wait(a->ui.fb);
    /* Hand the touchscreen to the reader and stop polling while it runs. */
    touch_close(a);
    int rc = native ? reader_launch(reader_bin(), path) : koreader_launch(path);
    log_msg("%s exited: %d", native ? "kindling-reader" : "KOReader", rc);
    reopen_display(a); /* a reader that failed early leaves our "Opening" screen */
    fifo_drain(a); /* suspend/wake while reading: we redraw anyway */
    touch_open(a);
    if (rc != 0)
        show_open_error(a, path, rc, native);
}

static void handle_event(app_t *a, const kindle_event_t *ev)
{
    kl_ui_t *ui = &a->ui;
    if (ev->type == KINDLE_EVENT_TAP) {
        int nav = kl_nav_hit(ui->w, ui->h, ev->tap.x, ev->tap.y);
        if (nav >= 0) {
            if ((screen_t)nav != a->screen) {
                a->screen = (screen_t)nav;
                if (a->screen == SCREEN_SETTINGS) {
                    a->settings.sub = SET_MAIN;
                    a->settings.loaded = 0;
                }
                if (a->screen == SCREEN_FILES)
                    filemgr_load(&a->files); /* pick up changes made over scp */
                if (a->screen == SCREEN_HOME && a->files.changed) {
                    a->files.changed = 0;
                    a->home.scanned = 0;
                }
                ui_flash(ui, kl_nav_button(ui->w, ui->h, nav));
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
    case SCREEN_FILES: {
        kl_action_t act = filemgr_handle(&a->files, ui, ev);
        if (act.type == KL_ACT_OPEN_FILE) {
            open_file(a, act.path);
            filemgr_load(&a->files); /* KOReader may have added .sdr folders */
            redraw(a);
        } else if (act.type == KL_ACT_REDRAW) {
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
        if (ui->font_l && ui->font_m && ui->font_s)
            return 0;
        kindle_font_free(ui->font_l);
        kindle_font_free(ui->font_m);
        kindle_font_free(ui->font_s);
        ui->font_l = ui->font_m = ui->font_s = NULL;
        log_msg("cannot load font %s", cands[i]);
    }
    return -1;
}

static void free_fonts(kl_ui_t *ui)
{
    kindle_font_free(ui->font_l);
    kindle_font_free(ui->font_m);
    kindle_font_free(ui->font_s);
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
    {
        kl_list_layout_t l = home_layout(ui);
        if (kl_page_count(a->home.books.n, kl_list_rows(&l)) > 1) {
            a->home.page = 1;
            draw_screen(a);
            SHOT("home-page2");
            a->home.page = 0;
        }
    }
    draw_screen(a);
    show_open_error(a, "/mnt/storage/documents/Example.epub", -1, 0);
    SHOT("koreader-missing");
    draw_screen(a);
    show_open_error(a, "/mnt/storage/documents/Example.epub", 127, 0);
    SHOT("koreader-exec-failed");
    draw_screen(a);
    show_open_error(a, "/mnt/storage/documents/Broken.epub", KL_READER_EXIT_OPEN, 1);
    SHOT("reader-open-failed");
    a->screen = SCREEN_FILES;
    draw_screen(a);
    SHOT("files-root");
    {
        char p[PATH_MAX];
        kl_snprintf(p, sizeof p, "%s/documents/Comics", kl_storage_root());
        kl_strlcpy(a->files.cwd, p, sizeof a->files.cwd);
        filemgr_load(&a->files);
        draw_screen(a);
        SHOT("files-subdir");
        ui_confirm(ui, "Delete",
                   "Delete \"Krazy Kat 1922.cbr\" (19.1 MB)? This cannot be undone.", "Cancel", "Delete");
        SHOT("files-delete-confirm");
        kl_strlcpy(a->files.cwd, kl_storage_root(), sizeof a->files.cwd);
        filemgr_load(&a->files);
    }
    a->screen = SCREEN_SETTINGS;
    a->settings.sub = SET_MAIN;
    draw_screen(a);
    SHOT("settings");
    settings_render_dialog(ui, 0);
    SHOT("settings-usb");
    draw_screen(a);
    settings_render_dialog(ui, 1);
    SHOT("settings-boot-to-stock");
    a->settings.sub = SET_SYSINFO;
    draw_screen(a);
    SHOT("settings-system");
    a->settings.sub = SET_WIFI;
    a->settings.wifi.loaded = 0;
    draw_screen(a);
    SHOT("wifi");
    {
        kl_wpa_scan_t sc;
        memset(&sc, 0, sizeof sc);
        strcpy(sc.ssid_text, "Neighbour 5G");
        strcpy(sc.security, "WPA2");
        wifiscreen_secured_help(ui, &sc);
        SHOT("wifi-secured-help");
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
    home_init(&a->home);
    filemgr_init(&a->files);
    settings_init(&a->settings);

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
        home_free(&a->home);
        filemgr_free(&a->files);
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

    for (;;) {
        kindle_event_t ev;
        long long bg = kl_bootgood_wait_ms(&a->boot, mono_ms());
        int timeout = bg < 0 ? -1 : (int)(bg > 3600000 ? 3600000 : bg);
        kl_in_t in = a->ui.wait(&a->ui, &ev, timeout);
        kl_bootgood_check(&a->boot, mono_ms());
        switch (in) {
        case KL_IN_EVENT:
            handle_event(a, &ev);
            break;
        case KL_IN_TICK:
            statusbar_update(&a->ui);
            break;
        case KL_IN_WAKE:
            redraw(a);
            break;
        case KL_IN_TIMEOUT:
            break;
        }
    }
}
