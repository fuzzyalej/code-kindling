/*
 * libkindle-eink: touch input (evdev) + gesture recognition.
 *
 * The recognizer (kindle_gesture_*) is pure: it consumes struct
 * input_event and produces kindle_event_t, so host tests can drive it
 * with synthetic streams. The IO layer (kindle_touch_*) finds the
 * touchscreen, reads events with poll() and feeds the recognizer, using
 * poll timeouts to emit long presses while the finger is still down.
 *
 * On the PW2 the panel is "cyttsp4_mt" (cyttsp4_mt_b.ko, MT protocol B);
 * protocol A and single-touch are handled too for robustness.
 *
 * Only POSIX / glibc <= 2.17-era APIs are used (device glibc is 2.20).
 */
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include "kindle-eink.h"

#ifdef input_event_sec
#define EV_SEC(e) ((long long)(e)->input_event_sec)
#define EV_USEC(e) ((long long)(e)->input_event_usec)
#else
#define EV_SEC(e) ((long long)(e)->time.tv_sec)
#define EV_USEC(e) ((long long)(e)->time.tv_usec)
#endif

/* ================================================================== */
/* Pure gesture recognizer                                             */
/* ================================================================== */

void kindle_gesture_init(kindle_gesture_t *g, int raw_min_x, int raw_max_x,
                         int raw_min_y, int raw_max_y, int disp_w, int disp_h,
                         unsigned flags)
{
    memset(g, 0, sizeof *g);
    if (disp_w < 1)
        disp_w = 1;
    if (disp_h < 1)
        disp_h = 1;
    g->disp_w = disp_w;
    g->disp_h = disp_h;
    g->flags = flags;
    /* Bogus range: fall back to identity for the display axis it feeds. */
    int w_for_x = (flags & KINDLE_TOUCH_SWAP_XY) ? disp_h : disp_w;
    int h_for_y = (flags & KINDLE_TOUCH_SWAP_XY) ? disp_w : disp_h;
    if (raw_max_x <= raw_min_x) {
        raw_min_x = 0;
        raw_max_x = w_for_x - 1;
    }
    if (raw_max_y <= raw_min_y) {
        raw_min_y = 0;
        raw_max_y = h_for_y - 1;
    }
    g->raw_min_x = raw_min_x;
    g->raw_max_x = raw_max_x;
    g->raw_min_y = raw_min_y;
    g->raw_max_y = raw_max_y;
    g->tap_max_ms = KINDLE_TAP_MAX_MS;
    g->tap_slop_px = KINDLE_TAP_SLOP_PX;
    g->swipe_min_px = KINDLE_SWIPE_MIN_PX;
    g->long_press_ms = KINDLE_LONG_PRESS_MS;
    g->primary_slot = -1;
}

static int scale(int v, int min, int max, int out)
{
    if (out <= 1 || max <= min)
        return 0;
    long long num = ((long long)v - min) * (out - 1);
    long long den = (long long)max - min;
    long long r = num >= 0 ? (num + den / 2) / den : -((-num + den / 2) / den);
    if (r < 0)
        r = 0;
    if (r > out - 1)
        r = out - 1;
    return (int)r;
}

void kindle_gesture_map(const kindle_gesture_t *g, int raw_x, int raw_y, int *x, int *y)
{
    int dx, dy;
    if (g->flags & KINDLE_TOUCH_SWAP_XY) {
        dx = scale(raw_y, g->raw_min_y, g->raw_max_y, g->disp_w);
        dy = scale(raw_x, g->raw_min_x, g->raw_max_x, g->disp_h);
    } else {
        dx = scale(raw_x, g->raw_min_x, g->raw_max_x, g->disp_w);
        dy = scale(raw_y, g->raw_min_y, g->raw_max_y, g->disp_h);
    }
    if (g->flags & KINDLE_TOUCH_INVERT_X)
        dx = g->disp_w - 1 - dx;
    if (g->flags & KINDLE_TOUCH_INVERT_Y)
        dy = g->disp_h - 1 - dy;
    if (x)
        *x = dx;
    if (y)
        *y = dy;
}

static void set_none(kindle_event_t *out)
{
    if (out) {
        memset(out, 0, sizeof *out);
        out->type = KINDLE_EVENT_NONE;
    }
}

static int emit_long_press(kindle_gesture_t *g, kindle_event_t *out)
{
    g->long_fired = 1;
    if (out) {
        memset(out, 0, sizeof *out);
        out->type = KINDLE_EVENT_LONG_PRESS;
        out->long_press.x = g->start_x;
        out->long_press.y = g->start_y;
    }
    return 1;
}

static int long_press_due(const kindle_gesture_t *g, long long now)
{
    return g->down && !g->moved && !g->long_fired &&
           now - g->t_down >= g->long_press_ms;
}

/* Classify a finished touch. */
static int finish(kindle_gesture_t *g, long long now, kindle_event_t *out)
{
    g->down = 0;
    if (g->long_fired)
        return 0;
    int dx = g->last_x - g->start_x, dy = g->last_y - g->start_y;
    int adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
    int dist = adx > ady ? adx : ady;
    if (dist > g->swipe_min_px) {
        if (out) {
            memset(out, 0, sizeof *out);
            out->type = KINDLE_EVENT_SWIPE;
            if (adx >= ady)
                out->swipe.dir = dx > 0 ? KINDLE_SWIPE_RIGHT : KINDLE_SWIPE_LEFT;
            else
                out->swipe.dir = dy > 0 ? KINDLE_SWIPE_DOWN : KINDLE_SWIPE_UP;
            out->swipe.x1 = g->start_x;
            out->swipe.y1 = g->start_y;
            out->swipe.x2 = g->last_x;
            out->swipe.y2 = g->last_y;
        }
        return 1;
    }
    if (g->moved)
        return 0;
    long long held = now - g->t_down;
    if (held <= g->tap_max_ms) {
        if (out) {
            memset(out, 0, sizeof *out);
            out->type = KINDLE_EVENT_TAP;
            out->tap.x = g->start_x;
            out->tap.y = g->start_y;
        }
        return 1;
    }
    /* Held long enough but no tick/frame fired it while down. */
    if (held >= g->long_press_ms)
        return emit_long_press(g, out);
    return 0;
}

/* Process one complete frame (at SYN_REPORT). */
static int frame(kindle_gesture_t *g, long long now, kindle_event_t *out)
{
    int down, rx, ry;

    if (g->mode_a) {
        down = g->a_contacts > 0;
        rx = g->a_x;
        ry = g->a_y;
    } else if (g->mode_b) {
        if (g->btn_up) {
            for (int i = 0; i < KINDLE_GESTURE_MAX_SLOTS; i++)
                g->slots[i].active = 0;
            g->primary_slot = -1;
        }
        down = g->primary_slot >= 0 && g->slots[g->primary_slot].active;
        rx = down ? g->slots[g->primary_slot].x : g->raw_x;
        ry = down ? g->slots[g->primary_slot].y : g->raw_y;
    } else {
        down = g->btn_touch;
        if (g->st_has_abs) {
            rx = g->st_x;
            ry = g->st_y;
        } else {
            rx = g->slots[0].x;
            ry = g->slots[0].y;
        }
    }
    g->a_contacts = 0;
    g->a_has_pos = 0;
    g->btn_up = 0;

    if (down) {
        int x, y;
        g->raw_x = rx;
        g->raw_y = ry;
        kindle_gesture_map(g, rx, ry, &x, &y);
        if (!g->down) {
            g->down = 1;
            g->moved = 0;
            g->long_fired = 0;
            g->t_down = now;
            g->start_x = g->last_x = x;
            g->start_y = g->last_y = y;
            return 0;
        }
        g->last_x = x;
        g->last_y = y;
        long long ddx = x - g->start_x, ddy = y - g->start_y;
        if (ddx * ddx + ddy * ddy >= (long long)g->tap_slop_px * g->tap_slop_px)
            g->moved = 1;
        if (long_press_due(g, now))
            return emit_long_press(g, out);
        return 0;
    }
    if (g->down)
        return finish(g, now, out);
    return 0;
}

int kindle_gesture_feed(kindle_gesture_t *g, const struct input_event *ev,
                        kindle_event_t *out)
{
    set_none(out);
    if (!g || !ev)
        return 0;

    if (ev->type == EV_SYN) {
        if (ev->code == SYN_DROPPED) {
            g->dropped = 1;
            return 0;
        }
        if (ev->code == SYN_MT_REPORT) {
            if (g->dropped)
                return 0;
            g->mode_a = 1;
            if (g->a_has_pos) {
                if (g->a_contacts == 0) {
                    g->a_x = g->a_cur_x;
                    g->a_y = g->a_cur_y;
                }
                g->a_contacts++;
            }
            g->a_has_pos = 0;
            return 0;
        }
        if (ev->code == SYN_REPORT) {
            if (g->dropped) {
                /* Discard the partial frame; state resyncs next frame. */
                g->dropped = 0;
                g->a_contacts = 0;
                g->a_has_pos = 0;
                g->btn_up = 0;
                return 0;
            }
            long long now = EV_SEC(ev) * 1000 + EV_USEC(ev) / 1000;
            int r = frame(g, now, out);
            if (!r)
                set_none(out);
            return r;
        }
        return 0;
    }
    if (g->dropped)
        return 0;

    if (ev->type == EV_KEY && ev->code == BTN_TOUCH) {
        g->btn_touch = ev->value != 0;
        if (ev->value == 0)
            g->btn_up = 1;
        return 0;
    }
    if (ev->type != EV_ABS)
        return 0;

    switch (ev->code) {
    case ABS_X:
        g->st_x = ev->value;
        g->st_has_abs = 1;
        break;
    case ABS_Y:
        g->st_y = ev->value;
        g->st_has_abs = 1;
        break;
    case ABS_MT_SLOT:
        g->mode_b = 1;
        g->slot = ev->value;
        break;
    case ABS_MT_TRACKING_ID:
        if (g->mode_a)
            break; /* protocol A with ids: lift is the empty frame */
        g->mode_b = 1;
        if (g->slot < 0 || g->slot >= KINDLE_GESTURE_MAX_SLOTS)
            break;
        if (ev->value >= 0) {
            g->slots[g->slot].active = 1;
            if (g->primary_slot < 0)
                g->primary_slot = g->slot;
        } else {
            g->slots[g->slot].active = 0;
            if (g->primary_slot == g->slot)
                g->primary_slot = -1;
        }
        break;
    case ABS_MT_POSITION_X:
    case ABS_MT_POSITION_Y: {
        int isx = ev->code == ABS_MT_POSITION_X;
        if (isx)
            g->a_cur_x = ev->value;
        else
            g->a_cur_y = ev->value;
        g->a_has_pos = 1;
        if (g->slot >= 0 && g->slot < KINDLE_GESTURE_MAX_SLOTS) {
            if (isx)
                g->slots[g->slot].x = ev->value;
            else
                g->slots[g->slot].y = ev->value;
        }
        break;
    }
    default:
        break;
    }
    return 0;
}

int kindle_gesture_tick(kindle_gesture_t *g, long long now_ms, kindle_event_t *out)
{
    set_none(out);
    if (g && long_press_due(g, now_ms))
        return emit_long_press(g, out);
    return 0;
}

int kindle_gesture_timeout_ms(const kindle_gesture_t *g, long long now_ms)
{
    if (!g || !g->down || g->moved || g->long_fired)
        return -1;
    long long left = g->t_down + g->long_press_ms - now_ms;
    if (left < 0)
        left = 0;
    if (left > 0x7fffffff)
        left = 0x7fffffff;
    return (int)left;
}

static int env_flag(const char *name)
{
    const char *v = getenv(name);
    return v && *v && strcmp(v, "0") != 0;
}

unsigned kindle_touch_flags_from_env(void)
{
    unsigned f = 0;
    if (env_flag("KINDLE_TOUCH_SWAP_XY"))
        f |= KINDLE_TOUCH_SWAP_XY;
    if (env_flag("KINDLE_TOUCH_INVERT_X"))
        f |= KINDLE_TOUCH_INVERT_X;
    if (env_flag("KINDLE_TOUCH_INVERT_Y"))
        f |= KINDLE_TOUCH_INVERT_Y;
    return f;
}

/* ================================================================== */
/* evdev IO                                                            */
/* ================================================================== */

#define BITS_PER_LONG (sizeof(long) * 8)
#define NLONGS(n) (((n) + BITS_PER_LONG - 1) / BITS_PER_LONG)
#define TEST_BIT(bit, arr) (((arr)[(bit) / BITS_PER_LONG] >> ((bit) % BITS_PER_LONG)) & 1UL)

#define EVBUF 64

struct kindle_touch {
    int fd;
    char name[128];
    int axis_x, axis_y; /* ABS codes used for the ranges */
    struct input_absinfo ax, ay;
    kindle_gesture_t g;
    struct input_event buf[EVBUF];
    int buf_pos, buf_len;
};

static long long mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* Score an open evdev fd as a touchscreen (0 = not one). */
static int touch_score(int fd, char *name, size_t name_len, int *has_mt)
{
    unsigned long absbits[NLONGS(ABS_CNT)];
    memset(absbits, 0, sizeof absbits);
    if (ioctl(fd, EVIOCGBIT(EV_ABS, sizeof absbits), absbits) < 0)
        return 0;
    int mt = TEST_BIT(ABS_MT_POSITION_X, absbits) && TEST_BIT(ABS_MT_POSITION_Y, absbits);
    int st = TEST_BIT(ABS_X, absbits) && TEST_BIT(ABS_Y, absbits);
    if (!mt && !st)
        return 0;
    name[0] = 0;
    if (ioctl(fd, EVIOCGNAME(name_len - 1), name) < 0)
        name[0] = 0;
    name[name_len - 1] = 0;
    int score = mt ? 20 : 10;
    char lower[128];
    size_t i;
    for (i = 0; name[i] && i < sizeof lower - 1; i++)
        lower[i] = (char)tolower((unsigned char)name[i]);
    lower[i] = 0;
    if (strstr(lower, "cyttsp"))
        score += 100;
    if (strstr(lower, "touch"))
        score += 10;
    if (has_mt)
        *has_mt = mt;
    return score;
}

kindle_touch_t *kindle_touch_open_dev(const char *path)
{
    if (!path) {
        errno = EINVAL;
        return NULL;
    }
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
        return NULL;
    kindle_touch_t *t = calloc(1, sizeof *t);
    if (!t) {
        close(fd);
        return NULL;
    }
    t->fd = fd;
    int mt = 0;
    if (!touch_score(fd, t->name, sizeof t->name, &mt)) {
        /* Explicitly requested: accept anyway, ranges may fail below. */
        ioctl(fd, EVIOCGNAME(sizeof t->name - 1), t->name);
    }
    t->axis_x = mt ? ABS_MT_POSITION_X : ABS_X;
    t->axis_y = mt ? ABS_MT_POSITION_Y : ABS_Y;
    if (ioctl(fd, EVIOCGABS(t->axis_x), &t->ax) < 0)
        memset(&t->ax, 0, sizeof t->ax);
    if (ioctl(fd, EVIOCGABS(t->axis_y), &t->ay) < 0)
        memset(&t->ay, 0, sizeof t->ay);
    kindle_touch_set_display_size(t, KINDLE_MOCK_WIDTH, KINDLE_MOCK_HEIGHT);
    return t;
}

static int cmp_str(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

kindle_touch_t *kindle_touch_open(void)
{
    const char *env = getenv("KINDLE_TOUCH_DEV");
    if (env && *env)
        return kindle_touch_open_dev(env);

    DIR *d = opendir("/dev/input");
    if (!d)
        return NULL;
    char *names[64];
    int n = 0;
    struct dirent *de;
    while ((de = readdir(d)) && n < 64) {
        if (strncmp(de->d_name, "event", 5) == 0)
            names[n++] = strdup(de->d_name);
    }
    closedir(d);
    qsort(names, (size_t)n, sizeof names[0], cmp_str);

    char best[300] = "";
    int best_score = 0;
    for (int i = 0; i < n; i++) {
        char path[300];
        if (names[i]) {
            snprintf(path, sizeof path, "/dev/input/%s", names[i]);
            int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
            if (fd >= 0) {
                char name[128];
                int s = touch_score(fd, name, sizeof name, NULL);
                if (s > best_score) {
                    best_score = s;
                    snprintf(best, sizeof best, "%s", path);
                }
                close(fd);
            }
        }
        free(names[i]);
    }
    if (!best_score) {
        errno = ENODEV;
        return NULL;
    }
    return kindle_touch_open_dev(best);
}

void kindle_touch_close(kindle_touch_t *t)
{
    if (!t)
        return;
    if (t->fd >= 0)
        close(t->fd);
    free(t);
}

void kindle_touch_set_display_size(kindle_touch_t *t, int w, int h)
{
    if (!t)
        return;
    kindle_gesture_t old = t->g;
    int had = old.disp_w > 0;
    kindle_gesture_init(&t->g, t->ax.minimum, t->ax.maximum, t->ay.minimum,
                        t->ay.maximum, w, h, kindle_touch_flags_from_env());
    if (had) { /* keep tuned thresholds */
        t->g.tap_max_ms = old.tap_max_ms;
        t->g.tap_slop_px = old.tap_slop_px;
        t->g.swipe_min_px = old.swipe_min_px;
        t->g.long_press_ms = old.long_press_ms;
    }
}

int kindle_touch_fd(const kindle_touch_t *t) { return t ? t->fd : -1; }
const char *kindle_touch_name(const kindle_touch_t *t) { return t ? t->name : ""; }
kindle_gesture_t *kindle_touch_gesture(kindle_touch_t *t) { return t ? &t->g : NULL; }

int kindle_touch_read_timeout(kindle_touch_t *t, int timeout_ms, kindle_event_t *out)
{
    kindle_event_t tmp;
    if (!out)
        out = &tmp;
    set_none(out);
    if (!t)
        return -1;
    long long deadline = timeout_ms < 0 ? -1 : mono_ms() + timeout_ms;

    for (;;) {
        /* Drain buffered events first. */
        while (t->buf_pos < t->buf_len) {
            if (kindle_gesture_feed(&t->g, &t->buf[t->buf_pos++], out))
                return 1;
        }
        long long now = mono_ms();
        if (kindle_gesture_tick(&t->g, now, out))
            return 1;

        int wait = -1;
        if (deadline >= 0) {
            long long left = deadline - now;
            if (left <= 0)
                return 0;
            wait = left > 0x7fffffff ? 0x7fffffff : (int)left;
        }
        int lp = kindle_gesture_timeout_ms(&t->g, now);
        if (lp >= 0 && (wait < 0 || lp < wait))
            wait = lp;

        struct pollfd pfd = {t->fd, POLLIN, 0};
        int rc = poll(&pfd, 1, wait);
        if (rc < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        if (rc == 0)
            continue; /* re-evaluate long press / overall timeout */
        if (!(pfd.revents & POLLIN))
            return -1; /* POLLERR/POLLHUP/POLLNVAL without data */

        ssize_t r = read(t->fd, t->buf, sizeof t->buf);
        if (r < 0) {
            if (errno == EINTR || errno == EAGAIN)
                continue;
            return -1;
        }
        if (r == 0)
            return -1;
        t->buf_len = (int)(r / (ssize_t)sizeof t->buf[0]);
        t->buf_pos = 0;
        /* Restamp with CLOCK_MONOTONIC: 3.0 evdev uses wall-clock time
         * (EVIOCSCLOCKID needs >= 3.4), which can jump. */
        long long stamp = mono_ms();
        for (int i = 0; i < t->buf_len; i++) {
#ifdef input_event_sec
            t->buf[i].input_event_sec = (long)(stamp / 1000);
            t->buf[i].input_event_usec = (long)((stamp % 1000) * 1000);
#else
            t->buf[i].time.tv_sec = (time_t)(stamp / 1000);
            t->buf[i].time.tv_usec = (suseconds_t)((stamp % 1000) * 1000);
#endif
        }
    }
}

kindle_event_t kindle_touch_read(kindle_touch_t *t)
{
    kindle_event_t ev;
    if (kindle_touch_read_timeout(t, -1, &ev) != 1)
        set_none(&ev);
    return ev;
}
