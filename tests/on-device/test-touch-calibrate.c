/*
 * On-device touch calibration: draws crosshair targets near the four
 * corners (and the centre), then prints raw + mapped coordinates for
 * every gesture and marks the mapped tap position on screen.
 *
 *   ./test-touch-calibrate [font.ttf]     (Ctrl-C to quit)
 *
 * Tap each target. Expected (no env flags): top-left target maps near
 * (40,40), bottom-right near (717,983). If X/Y are swapped or mirrored,
 * rerun with KINDLE_TOUCH_SWAP_XY=1 / KINDLE_TOUCH_INVERT_X=1 /
 * KINDLE_TOUCH_INVERT_Y=1 until they match, and record the result.
 */
#include <signal.h>
#include <stdio.h>

#include "kindle-eink.h"

#define INSET 40
#define ARM 25

static volatile sig_atomic_t quit;
static void on_sig(int s) { (void)s; quit = 1; }

static void target(kindle_fb_t *fb, int x, int y)
{
    kindle_fb_hline(fb, x - ARM, y, 2 * ARM + 1, KINDLE_BLACK);
    kindle_fb_vline(fb, x, y - ARM, 2 * ARM + 1, KINDLE_BLACK);
    kindle_fb_rect_outline(fb, (kindle_rect_t){x - 10, y - 10, 21, 21}, 2, KINDLE_BLACK);
}

int main(int argc, char **argv)
{
    kindle_fb_t *fb = kindle_fb_open();
    if (!fb) {
        perror("kindle_fb_open");
        return 1;
    }
    kindle_touch_t *t = kindle_touch_open();
    if (!t) {
        perror("kindle_touch_open");
        kindle_fb_close(fb);
        return 1;
    }
    kindle_touch_set_display_size(t, fb->width, fb->height);
    kindle_gesture_t *g = kindle_touch_gesture(t);
    printf("touch: '%s' raw x %d..%d, y %d..%d, flags 0x%x, display %dx%d\n",
           kindle_touch_name(t), g->raw_min_x, g->raw_max_x, g->raw_min_y,
           g->raw_max_y, g->flags, g->disp_w, g->disp_h);

    kindle_font_t *font = kindle_font_load(argc > 1 ? argv[1]
                                           : "/usr/share/kindling/fonts/DejaVuSans.ttf", 24);
    int W = fb->width, H = fb->height;
    int pts[5][2] = {{INSET, INSET}, {W - 1 - INSET, INSET}, {INSET, H - 1 - INSET},
                     {W - 1 - INSET, H - 1 - INSET}, {W / 2, H / 2}};

    kindle_fb_clear(fb, KINDLE_WHITE);
    for (int i = 0; i < 5; i++) {
        target(fb, pts[i][0], pts[i][1]);
        printf("target %d at (%d,%d)\n", i, pts[i][0], pts[i][1]);
    }
    if (font)
        kindle_fb_text(fb, 80, H / 2 - 120, "Tap each target", font, KINDLE_BLACK);
    kindle_fb_refresh(fb, kindle_fb_bounds(fb), KINDLE_REFRESH_GC16);
    kindle_fb_wait(fb);

    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    while (!quit) {
        kindle_event_t ev;
        int r = kindle_touch_read_timeout(t, 1000, &ev);
        if (r < 0) {
            perror("kindle_touch_read_timeout");
            break;
        }
        if (r == 0)
            continue;
        int mx = 0, my = 0;
        switch (ev.type) {
        case KINDLE_EVENT_TAP:
            mx = ev.tap.x;
            my = ev.tap.y;
            printf("TAP        raw=(%d,%d) mapped=(%d,%d)\n", g->raw_x, g->raw_y, mx, my);
            break;
        case KINDLE_EVENT_LONG_PRESS:
            mx = ev.long_press.x;
            my = ev.long_press.y;
            printf("LONG_PRESS raw=(%d,%d) mapped=(%d,%d)\n", g->raw_x, g->raw_y, mx, my);
            break;
        case KINDLE_EVENT_SWIPE: {
            static const char *dirs[] = {"UP", "DOWN", "LEFT", "RIGHT"};
            printf("SWIPE %-5s (%d,%d)->(%d,%d) last raw=(%d,%d)\n", dirs[ev.swipe.dir],
                   ev.swipe.x1, ev.swipe.y1, ev.swipe.x2, ev.swipe.y2, g->raw_x, g->raw_y);
            mx = ev.swipe.x2;
            my = ev.swipe.y2;
            break;
        }
        default:
            continue;
        }
        fflush(stdout);
        kindle_rect_t dot = {mx - 4, my - 4, 9, 9};
        kindle_fb_rect(fb, dot, KINDLE_BLACK);
        kindle_fb_refresh(fb, dot, KINDLE_REFRESH_DU);
    }

    kindle_font_free(font);
    kindle_touch_close(t);
    kindle_fb_close(fb);
    return 0;
}
