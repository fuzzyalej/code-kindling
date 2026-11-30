/*
 * Host-side tests for the touch gesture recognizer (plan Task 6).
 * Synthetic struct input_event streams are fed to the pure state machine
 * kindle_gesture_feed()/kindle_gesture_tick(); no devices are opened.
 */
#define _DEFAULT_SOURCE
#include <linux/input.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "kindle-eink.h"
#include "test-harness.h"

#define DW 758
#define DH 1024
#define RAW_MAX 4095

/* ---- event stream helpers ---- */

static long long g_now; /* ms timestamp put on generated events */
static kindle_event_t g_last;
static int g_emitted;

static void ev(kindle_gesture_t *g, int type, int code, int value)
{
    struct input_event e;
    memset(&e, 0, sizeof e);
#ifdef input_event_sec
    e.input_event_sec = (long)(g_now / 1000);
    e.input_event_usec = (long)((g_now % 1000) * 1000);
#else
    e.time.tv_sec = (time_t)(g_now / 1000);
    e.time.tv_usec = (suseconds_t)((g_now % 1000) * 1000);
#endif
    e.type = (unsigned short)type;
    e.code = (unsigned short)code;
    e.value = value;
    kindle_event_t out;
    memset(&out, 0xAB, sizeof out);
    int r = kindle_gesture_feed(g, &e, &out);
    if (r) {
        g_emitted++;
        g_last = out;
    } else {
        CHECK_EQ_INT(out.type, KINDLE_EVENT_NONE);
    }
}

static void syn(kindle_gesture_t *g) { ev(g, EV_SYN, SYN_REPORT, 0); }

/* MT protocol B (slot 0) */
static void b_down(kindle_gesture_t *g, int id, int x, int y)
{
    ev(g, EV_ABS, ABS_MT_SLOT, 0);
    ev(g, EV_ABS, ABS_MT_TRACKING_ID, id);
    ev(g, EV_ABS, ABS_MT_POSITION_X, x);
    ev(g, EV_ABS, ABS_MT_POSITION_Y, y);
    ev(g, EV_KEY, BTN_TOUCH, 1);
    syn(g);
}
static void b_move(kindle_gesture_t *g, int x, int y)
{
    ev(g, EV_ABS, ABS_MT_POSITION_X, x);
    ev(g, EV_ABS, ABS_MT_POSITION_Y, y);
    syn(g);
}
static void b_up(kindle_gesture_t *g)
{
    ev(g, EV_ABS, ABS_MT_TRACKING_ID, -1);
    ev(g, EV_KEY, BTN_TOUCH, 0);
    syn(g);
}

/* Identity-mapped recognizer: raw range == display range. */
static void init_identity(kindle_gesture_t *g)
{
    kindle_gesture_init(g, 0, DW - 1, 0, DH - 1, DW, DH, 0);
    g_now = 100000;
    g_emitted = 0;
    memset(&g_last, 0, sizeof g_last);
}

/* ---- tests ---- */

static void test_tap(void)
{
    kindle_gesture_t g;
    init_identity(&g);
    b_down(&g, 7, 100, 200);
    CHECK_EQ_INT(g_emitted, 0);
    g_now += 120;
    b_up(&g);
    CHECK_EQ_INT(g_emitted, 1);
    CHECK_EQ_INT(g_last.type, KINDLE_EVENT_TAP);
    CHECK_EQ_INT(g_last.tap.x, 100);
    CHECK_EQ_INT(g_last.tap.y, 200);

    /* Small jitter (< 30px) is still a tap. */
    g_now += 1000;
    b_down(&g, 8, 300, 300);
    g_now += 50;
    b_move(&g, 310, 295);
    g_now += 50;
    b_move(&g, 305, 312);
    g_now += 50;
    b_up(&g);
    CHECK_EQ_INT(g_emitted, 2);
    CHECK_EQ_INT(g_last.type, KINDLE_EVENT_TAP);
    CHECK_EQ_INT(g_last.tap.x, 300);
    CHECK_EQ_INT(g_last.tap.y, 300);
}

static void test_not_a_tap(void)
{
    kindle_gesture_t g;
    init_identity(&g);
    /* Held 400ms: too long for a tap, too short for a long press. */
    b_down(&g, 1, 100, 100);
    g_now += 400;
    b_up(&g);
    CHECK_EQ_INT(g_emitted, 0);

    /* Moved 40px then released: beyond tap slop, below swipe threshold. */
    g_now += 1000;
    b_down(&g, 2, 100, 100);
    g_now += 50;
    b_move(&g, 140, 100);
    g_now += 50;
    b_up(&g);
    CHECK_EQ_INT(g_emitted, 0);

    /* Wandered past the slop and came back: not a tap. */
    g_now += 1000;
    b_down(&g, 3, 100, 100);
    g_now += 30;
    b_move(&g, 145, 100);
    g_now += 30;
    b_move(&g, 101, 100);
    g_now += 30;
    b_up(&g);
    CHECK_EQ_INT(g_emitted, 0);
}

static void check_swipe(int x1, int y1, int x2, int y2, kindle_swipe_dir_t dir)
{
    kindle_gesture_t g;
    init_identity(&g);
    b_down(&g, 1, x1, y1);
    g_now += 60;
    b_move(&g, (x1 + x2) / 2, (y1 + y2) / 2);
    g_now += 60;
    b_move(&g, x2, y2);
    g_now += 60;
    b_up(&g);
    CHECK_EQ_INT(g_emitted, 1);
    CHECK_EQ_INT(g_last.type, KINDLE_EVENT_SWIPE);
    CHECK_EQ_INT(g_last.swipe.dir, dir);
    CHECK_EQ_INT(g_last.swipe.x1, x1);
    CHECK_EQ_INT(g_last.swipe.y1, y1);
    CHECK_EQ_INT(g_last.swipe.x2, x2);
    CHECK_EQ_INT(g_last.swipe.y2, y2);
}

static void test_swipes(void)
{
    check_swipe(100, 500, 300, 510, KINDLE_SWIPE_RIGHT);
    check_swipe(600, 500, 400, 480, KINDLE_SWIPE_LEFT);
    check_swipe(300, 800, 310, 300, KINDLE_SWIPE_UP);
    check_swipe(300, 100, 290, 400, KINDLE_SWIPE_DOWN);
    /* diagonal: dominant axis wins */
    check_swipe(100, 100, 200, 40, KINDLE_SWIPE_RIGHT);
    check_swipe(100, 100, 40, 220, KINDLE_SWIPE_DOWN);
    /* just over threshold (51px), slow swipe is still a swipe */
    check_swipe(100, 100, 151, 100, KINDLE_SWIPE_RIGHT);
}

static void test_long_press_tick(void)
{
    kindle_gesture_t g;
    kindle_event_t out;
    init_identity(&g);
    b_down(&g, 1, 200, 300);
    long long t0 = g_now;
    CHECK_EQ_INT(kindle_gesture_timeout_ms(&g, t0), 500);
    CHECK_EQ_INT(kindle_gesture_timeout_ms(&g, t0 + 200), 300);
    CHECK_EQ_INT(kindle_gesture_tick(&g, t0 + 400, &out), 0);
    CHECK_EQ_INT(out.type, KINDLE_EVENT_NONE);
    CHECK_EQ_INT(kindle_gesture_tick(&g, t0 + 501, &out), 1);
    CHECK_EQ_INT(out.type, KINDLE_EVENT_LONG_PRESS);
    CHECK_EQ_INT(out.long_press.x, 200);
    CHECK_EQ_INT(out.long_press.y, 300);
    /* fires only once */
    CHECK_EQ_INT(kindle_gesture_tick(&g, t0 + 900, &out), 0);
    CHECK_EQ_INT(kindle_gesture_timeout_ms(&g, t0 + 900), -1);
    /* release afterwards: no tap, no swipe */
    g_now = t0 + 1000;
    b_up(&g);
    CHECK_EQ_INT(g_emitted, 0);
    /* idle: no timeout */
    CHECK_EQ_INT(kindle_gesture_timeout_ms(&g, g_now), -1);
    CHECK_EQ_INT(kindle_gesture_tick(&g, g_now + 5000, &out), 0);
}

static void test_long_press_cancelled_by_move(void)
{
    kindle_gesture_t g;
    kindle_event_t out;
    init_identity(&g);
    b_down(&g, 1, 200, 300);
    long long t0 = g_now;
    g_now += 100;
    b_move(&g, 260, 300); /* past slop */
    CHECK_EQ_INT(kindle_gesture_timeout_ms(&g, g_now), -1);
    CHECK_EQ_INT(kindle_gesture_tick(&g, t0 + 700, &out), 0);
    g_now = t0 + 800;
    b_up(&g);
    /* 60px horizontal: a (slow) swipe */
    CHECK_EQ_INT(g_emitted, 1);
    CHECK_EQ_INT(g_last.type, KINDLE_EVENT_SWIPE);
}

static void test_long_press_via_events(void)
{
    kindle_gesture_t g;
    init_identity(&g);
    /* Device streams position frames while held: the long press fires
     * from feed() once 500ms have elapsed, without tick(). */
    b_down(&g, 1, 50, 60);
    for (int i = 0; i < 6; i++) {
        g_now += 100;
        b_move(&g, 50 + (i & 1), 60);
    }
    CHECK_EQ_INT(g_emitted, 1);
    CHECK_EQ_INT(g_last.type, KINDLE_EVENT_LONG_PRESS);
    g_now += 100;
    b_up(&g);
    CHECK_EQ_INT(g_emitted, 1);

    /* No events and no tick while held: emitted on release instead. */
    init_identity(&g);
    b_down(&g, 2, 70, 80);
    g_now += 800;
    b_up(&g);
    CHECK_EQ_INT(g_emitted, 1);
    CHECK_EQ_INT(g_last.type, KINDLE_EVENT_LONG_PRESS);
    CHECK_EQ_INT(g_last.long_press.x, 70);
}

static void test_scaling(void)
{
    kindle_gesture_t g;
    int x, y;
    kindle_gesture_init(&g, 0, RAW_MAX, 0, RAW_MAX, DW, DH, 0);
    kindle_gesture_map(&g, 0, 0, &x, &y);
    CHECK_EQ_INT(x, 0);
    CHECK_EQ_INT(y, 0);
    kindle_gesture_map(&g, RAW_MAX, RAW_MAX, &x, &y);
    CHECK_EQ_INT(x, DW - 1);
    CHECK_EQ_INT(y, DH - 1);
    kindle_gesture_map(&g, 2048, 2048, &x, &y);
    CHECK(x >= 378 && x <= 380);
    CHECK(y >= 511 && y <= 513);
    /* out-of-range raw values clamp to the screen */
    kindle_gesture_map(&g, -50, 99999, &x, &y);
    CHECK_EQ_INT(x, 0);
    CHECK_EQ_INT(y, DH - 1);

    /* non-zero minimum */
    kindle_gesture_init(&g, 100, 1100, 200, 2200, 501, 1001, 0);
    kindle_gesture_map(&g, 600, 1200, &x, &y);
    CHECK_EQ_INT(x, 250);
    CHECK_EQ_INT(y, 500);

    /* inverted axes */
    kindle_gesture_init(&g, 0, RAW_MAX, 0, RAW_MAX, DW, DH,
                        KINDLE_TOUCH_INVERT_X | KINDLE_TOUCH_INVERT_Y);
    kindle_gesture_map(&g, 0, 0, &x, &y);
    CHECK_EQ_INT(x, DW - 1);
    CHECK_EQ_INT(y, DH - 1);

    /* swapped axes: raw X (range 0..4095) drives display Y */
    kindle_gesture_init(&g, 0, RAW_MAX, 0, 1023, DW, DH, KINDLE_TOUCH_SWAP_XY);
    kindle_gesture_map(&g, RAW_MAX, 0, &x, &y);
    CHECK_EQ_INT(x, 0);
    CHECK_EQ_INT(y, DH - 1);
    kindle_gesture_map(&g, 0, 1023, &x, &y);
    CHECK_EQ_INT(x, DW - 1);
    CHECK_EQ_INT(y, 0);

    /* bogus range (max <= min): identity, clamped */
    kindle_gesture_init(&g, 5, 5, 0, -1, DW, DH, 0);
    kindle_gesture_map(&g, 100, 2000, &x, &y);
    CHECK_EQ_INT(x, 100);
    CHECK_EQ_INT(y, DH - 1);
}

static void test_scaled_corner_taps(void)
{
    /* Review focus #3: tapping raw corners lands on display corners. */
    static const int corners[4][4] = {
        {0, 0, 0, 0},
        {RAW_MAX, 0, DW - 1, 0},
        {0, RAW_MAX, 0, DH - 1},
        {RAW_MAX, RAW_MAX, DW - 1, DH - 1},
    };
    kindle_gesture_t g;
    kindle_gesture_init(&g, 0, RAW_MAX, 0, RAW_MAX, DW, DH, 0);
    g_now = 5000;
    for (int i = 0; i < 4; i++) {
        g_emitted = 0;
        b_down(&g, 10 + i, corners[i][0], corners[i][1]);
        g_now += 80;
        b_up(&g);
        g_now += 500;
        CHECK_EQ_INT(g_emitted, 1);
        CHECK_EQ_INT(g_last.type, KINDLE_EVENT_TAP);
        CHECK_EQ_INT(g_last.tap.x, corners[i][2]);
        CHECK_EQ_INT(g_last.tap.y, corners[i][3]);
    }
    CHECK_EQ_INT(g.raw_x, RAW_MAX);
    CHECK_EQ_INT(g.raw_y, RAW_MAX);
}

static void test_protocol_a(void)
{
    kindle_gesture_t g;
    init_identity(&g);
    /* down */
    ev(&g, EV_ABS, ABS_MT_POSITION_X, 400);
    ev(&g, EV_ABS, ABS_MT_POSITION_Y, 500);
    ev(&g, EV_ABS, ABS_MT_TOUCH_MAJOR, 5);
    ev(&g, EV_SYN, SYN_MT_REPORT, 0);
    syn(&g);
    g_now += 30;
    ev(&g, EV_ABS, ABS_MT_POSITION_X, 402);
    ev(&g, EV_ABS, ABS_MT_POSITION_Y, 501);
    ev(&g, EV_SYN, SYN_MT_REPORT, 0);
    /* a second contact in the same frame is ignored */
    ev(&g, EV_ABS, ABS_MT_POSITION_X, 10);
    ev(&g, EV_ABS, ABS_MT_POSITION_Y, 10);
    ev(&g, EV_SYN, SYN_MT_REPORT, 0);
    syn(&g);
    CHECK_EQ_INT(g_emitted, 0);
    g_now += 30;
    /* empty report = all fingers up */
    ev(&g, EV_SYN, SYN_MT_REPORT, 0);
    syn(&g);
    CHECK_EQ_INT(g_emitted, 1);
    CHECK_EQ_INT(g_last.type, KINDLE_EVENT_TAP);
    CHECK_EQ_INT(g_last.tap.x, 400);
    CHECK_EQ_INT(g_last.tap.y, 500);

    /* swipe, and a lift frame that is a bare SYN_REPORT */
    g_now += 1000;
    for (int i = 0; i <= 4; i++) {
        ev(&g, EV_ABS, ABS_MT_POSITION_X, 100 + i * 50);
        ev(&g, EV_ABS, ABS_MT_POSITION_Y, 700);
        ev(&g, EV_SYN, SYN_MT_REPORT, 0);
        syn(&g);
        g_now += 20;
    }
    syn(&g);
    CHECK_EQ_INT(g_emitted, 2);
    CHECK_EQ_INT(g_last.type, KINDLE_EVENT_SWIPE);
    CHECK_EQ_INT(g_last.swipe.dir, KINDLE_SWIPE_RIGHT);
    CHECK_EQ_INT(g_last.swipe.x2, 300);
}

static void test_single_touch(void)
{
    kindle_gesture_t g;
    init_identity(&g);
    ev(&g, EV_ABS, ABS_X, 30);
    ev(&g, EV_ABS, ABS_Y, 40);
    ev(&g, EV_KEY, BTN_TOUCH, 1);
    syn(&g);
    g_now += 100;
    ev(&g, EV_ABS, ABS_X, 33);
    syn(&g);
    g_now += 100;
    ev(&g, EV_KEY, BTN_TOUCH, 0);
    syn(&g);
    CHECK_EQ_INT(g_emitted, 1);
    CHECK_EQ_INT(g_last.type, KINDLE_EVENT_TAP);
    CHECK_EQ_INT(g_last.tap.x, 30);
    CHECK_EQ_INT(g_last.tap.y, 40);

    /* swipe up */
    g_now += 1000;
    ev(&g, EV_ABS, ABS_X, 300);
    ev(&g, EV_ABS, ABS_Y, 900);
    ev(&g, EV_KEY, BTN_TOUCH, 1);
    syn(&g);
    g_now += 100;
    ev(&g, EV_ABS, ABS_Y, 600);
    syn(&g);
    g_now += 100;
    ev(&g, EV_KEY, BTN_TOUCH, 0);
    syn(&g);
    CHECK_EQ_INT(g_emitted, 2);
    CHECK_EQ_INT(g_last.type, KINDLE_EVENT_SWIPE);
    CHECK_EQ_INT(g_last.swipe.dir, KINDLE_SWIPE_UP);
}

static void test_protocol_b_quirks(void)
{
    kindle_gesture_t g;
    init_identity(&g);
    /* Positions before tracking id within the frame, no ABS_MT_SLOT. */
    ev(&g, EV_ABS, ABS_MT_POSITION_X, 120);
    ev(&g, EV_ABS, ABS_MT_POSITION_Y, 130);
    ev(&g, EV_ABS, ABS_MT_TRACKING_ID, 3);
    syn(&g);
    g_now += 50;
    /* lift reported only via BTN_TOUCH 0 (no TRACKING_ID -1) */
    ev(&g, EV_KEY, BTN_TOUCH, 0);
    syn(&g);
    CHECK_EQ_INT(g_emitted, 1);
    CHECK_EQ_INT(g_last.type, KINDLE_EVENT_TAP);
    CHECK_EQ_INT(g_last.tap.x, 120);
    CHECK_EQ_INT(g_last.tap.y, 130);

    /* next touch on the same slot works after that */
    g_now += 500;
    ev(&g, EV_ABS, ABS_MT_TRACKING_ID, 4);
    ev(&g, EV_ABS, ABS_MT_POSITION_X, 500);
    ev(&g, EV_ABS, ABS_MT_POSITION_Y, 600);
    syn(&g);
    g_now += 50;
    ev(&g, EV_ABS, ABS_MT_TRACKING_ID, -1);
    syn(&g);
    CHECK_EQ_INT(g_emitted, 2);
    CHECK_EQ_INT(g_last.tap.x, 500);
}

static void test_multitouch_secondary_ignored(void)
{
    kindle_gesture_t g;
    init_identity(&g);
    b_down(&g, 1, 100, 100);
    g_now += 30;
    /* second finger in slot 1 moves a lot */
    ev(&g, EV_ABS, ABS_MT_SLOT, 1);
    ev(&g, EV_ABS, ABS_MT_TRACKING_ID, 2);
    ev(&g, EV_ABS, ABS_MT_POSITION_X, 600);
    ev(&g, EV_ABS, ABS_MT_POSITION_Y, 900);
    syn(&g);
    g_now += 30;
    ev(&g, EV_ABS, ABS_MT_POSITION_X, 100);
    syn(&g);
    g_now += 30;
    ev(&g, EV_ABS, ABS_MT_TRACKING_ID, -1);
    syn(&g);
    CHECK_EQ_INT(g_emitted, 0);
    /* primary (slot 0) lifts: tap at the primary position */
    g_now += 30;
    ev(&g, EV_ABS, ABS_MT_SLOT, 0);
    ev(&g, EV_ABS, ABS_MT_TRACKING_ID, -1);
    syn(&g);
    CHECK_EQ_INT(g_emitted, 1);
    CHECK_EQ_INT(g_last.type, KINDLE_EVENT_TAP);
    CHECK_EQ_INT(g_last.tap.x, 100);
    CHECK_EQ_INT(g_last.tap.y, 100);

    /* out-of-range slot numbers must not crash */
    ev(&g, EV_ABS, ABS_MT_SLOT, 9999);
    ev(&g, EV_ABS, ABS_MT_TRACKING_ID, 5);
    ev(&g, EV_ABS, ABS_MT_POSITION_X, 1);
    syn(&g);
    ev(&g, EV_ABS, ABS_MT_SLOT, -3);
    ev(&g, EV_ABS, ABS_MT_TRACKING_ID, 6);
    syn(&g);
    CHECK_EQ_INT(g_emitted, 1);
}

static void test_scaled_swipe(void)
{
    /* raw 0..4095 panel, swipe across half the raw width */
    kindle_gesture_t g;
    kindle_gesture_init(&g, 0, RAW_MAX, 0, RAW_MAX, DW, DH, KINDLE_TOUCH_INVERT_X);
    g_now = 1000;
    g_emitted = 0;
    b_down(&g, 1, 1000, 2000);
    g_now += 100;
    b_move(&g, 3000, 2000);
    g_now += 100;
    b_up(&g);
    CHECK_EQ_INT(g_emitted, 1);
    CHECK_EQ_INT(g_last.type, KINDLE_EVENT_SWIPE);
    /* raw x increases, but X is inverted => moves left on screen */
    CHECK_EQ_INT(g_last.swipe.dir, KINDLE_SWIPE_LEFT);
    CHECK(g_last.swipe.x1 > g_last.swipe.x2);
}

static void test_env_flags(void)
{
    unsetenv("KINDLE_TOUCH_SWAP_XY");
    unsetenv("KINDLE_TOUCH_INVERT_X");
    unsetenv("KINDLE_TOUCH_INVERT_Y");
    CHECK_EQ_INT(kindle_touch_flags_from_env(), 0);
    setenv("KINDLE_TOUCH_SWAP_XY", "1", 1);
    setenv("KINDLE_TOUCH_INVERT_Y", "yes", 1);
    CHECK_EQ_INT(kindle_touch_flags_from_env(), KINDLE_TOUCH_SWAP_XY | KINDLE_TOUCH_INVERT_Y);
    setenv("KINDLE_TOUCH_SWAP_XY", "0", 1);
    setenv("KINDLE_TOUCH_INVERT_X", "1", 1);
    CHECK_EQ_INT(kindle_touch_flags_from_env(), KINDLE_TOUCH_INVERT_X | KINDLE_TOUCH_INVERT_Y);
    unsetenv("KINDLE_TOUCH_SWAP_XY");
    unsetenv("KINDLE_TOUCH_INVERT_X");
    unsetenv("KINDLE_TOUCH_INVERT_Y");
}

static void test_ignores_unrelated(void)
{
    kindle_gesture_t g;
    init_identity(&g);
    ev(&g, EV_MSC, MSC_SCAN, 1);
    ev(&g, EV_KEY, KEY_POWER, 1);
    ev(&g, EV_ABS, ABS_PRESSURE, 30);
    syn(&g);
    ev(&g, EV_SYN, SYN_DROPPED, 0);
    syn(&g);
    CHECK_EQ_INT(g_emitted, 0);
    /* NULL safety */
    kindle_event_t out;
    CHECK_EQ_INT(kindle_gesture_feed(&g, NULL, &out), 0);
}


/* IO layer through a pipe: EVIOCG* fail on a pipe, so the raw ranges
 * default to identity over the 758x1024 display. */
static void pipe_ev(int fd, int type, int code, int value)
{
    struct input_event e;
    memset(&e, 0, sizeof e);
    e.type = (unsigned short)type;
    e.code = (unsigned short)code;
    e.value = value;
    CHECK(write(fd, &e, sizeof e) == (ssize_t)sizeof e);
}

static void test_touch_io_pipe(void)
{
    int p[2];
    CHECK(pipe(p) == 0);
    char path[64];
    snprintf(path, sizeof path, "/proc/self/fd/%d", p[0]);
    unsetenv("KINDLE_TOUCH_SWAP_XY");
    kindle_touch_t *t = kindle_touch_open_dev(path);
    CHECK(t != NULL);
    if (!t)
        return;
    CHECK(kindle_touch_fd(t) >= 0);
    CHECK(kindle_touch_gesture(t) != NULL);
    kindle_event_t ev;

    /* nothing pending: times out */
    CHECK_EQ_INT(kindle_touch_read_timeout(t, 20, &ev), 0);
    CHECK_EQ_INT(ev.type, KINDLE_EVENT_NONE);

    /* tap: down + up written at once (restamped => same instant) */
    pipe_ev(p[1], EV_ABS, ABS_MT_TRACKING_ID, 1);
    pipe_ev(p[1], EV_ABS, ABS_MT_POSITION_X, 123);
    pipe_ev(p[1], EV_ABS, ABS_MT_POSITION_Y, 456);
    pipe_ev(p[1], EV_SYN, SYN_REPORT, 0);
    pipe_ev(p[1], EV_ABS, ABS_MT_TRACKING_ID, -1);
    pipe_ev(p[1], EV_SYN, SYN_REPORT, 0);
    CHECK_EQ_INT(kindle_touch_read_timeout(t, 1000, &ev), 1);
    CHECK_EQ_INT(ev.type, KINDLE_EVENT_TAP);
    CHECK_EQ_INT(ev.tap.x, 123);
    CHECK_EQ_INT(ev.tap.y, 456);

    /* long press: finger stays down, the poll timeout fires it */
    pipe_ev(p[1], EV_ABS, ABS_MT_TRACKING_ID, 2);
    pipe_ev(p[1], EV_ABS, ABS_MT_POSITION_X, 10);
    pipe_ev(p[1], EV_ABS, ABS_MT_POSITION_Y, 20);
    pipe_ev(p[1], EV_SYN, SYN_REPORT, 0);
    CHECK_EQ_INT(kindle_touch_read_timeout(t, 3000, &ev), 1);
    CHECK_EQ_INT(ev.type, KINDLE_EVENT_LONG_PRESS);
    CHECK_EQ_INT(ev.long_press.x, 10);
    pipe_ev(p[1], EV_ABS, ABS_MT_TRACKING_ID, -1);
    pipe_ev(p[1], EV_SYN, SYN_REPORT, 0);
    CHECK_EQ_INT(kindle_touch_read_timeout(t, 30, &ev), 0); /* no tap after */

    /* writer closed: error */
    close(p[1]);
    CHECK_EQ_INT(kindle_touch_read_timeout(t, 100, &ev), -1);
    ev = kindle_touch_read(t);
    CHECK_EQ_INT(ev.type, KINDLE_EVENT_NONE);
    kindle_touch_close(t);
    close(p[0]);
    kindle_touch_close(NULL);
    CHECK(kindle_touch_open_dev("/nonexistent/event0") == NULL);
}

int main(void)
{
    printf("test-touch\n");
    RUN(test_tap);
    RUN(test_not_a_tap);
    RUN(test_swipes);
    RUN(test_long_press_tick);
    RUN(test_long_press_cancelled_by_move);
    RUN(test_long_press_via_events);
    RUN(test_scaling);
    RUN(test_scaled_corner_taps);
    RUN(test_protocol_a);
    RUN(test_single_touch);
    RUN(test_protocol_b_quirks);
    RUN(test_multitouch_secondary_ignored);
    RUN(test_scaled_swipe);
    RUN(test_env_flags);
    RUN(test_ignores_unrelated);
    RUN(test_touch_io_pipe);
    return TEST_SUMMARY("test-touch");
}
