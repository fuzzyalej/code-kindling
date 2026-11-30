/*
 * On-device EPDC test: draws one band per refresh mode (16-level gray
 * ramp + black frame), refreshes it with that mode, waits for completion
 * and prints timings to stdout. Run on the Kindle with the framework
 * stopped:  ./test-epdc [path/to/font.ttf]
 *
 * Expected: each band appears in turn; GC16/REAGL flash, DU/A2 show only
 * black & white (the ramp is crushed), GL16/AUTO/GC16_FAST show the ramp
 * without a full flash. Timings: DU/A2 ~120-250ms, GL16/GC16 ~450-700ms.
 */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <time.h>
#include <unistd.h>

#include "kindle-eink.h"

static const struct {
    kindle_refresh_mode_t mode;
    const char *name;
} modes[] = {
    {KINDLE_REFRESH_GC16, "GC16 (full)"},
    {KINDLE_REFRESH_GL16, "GL16"},
    {KINDLE_REFRESH_DU, "DU"},
    {KINDLE_REFRESH_A2, "A2"},
    {KINDLE_REFRESH_AUTO, "AUTO"},
    {KINDLE_REFRESH_GC16_FAST, "GC16_FAST"},
    {KINDLE_REFRESH_REAGL, "REAGL (full)"},
    {KINDLE_REFRESH_REAGLD, "REAGLD (full)"},
};

static double now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
}

int main(int argc, char **argv)
{
    kindle_fb_t *fb = kindle_fb_open();
    if (!fb) {
        perror("kindle_fb_open");
        return 1;
    }
    printf("fb: %dx%d stride=%d bpp=%d invert=%d\n", fb->width, fb->height,
           fb->stride, fb->bpp, fb->invert);

    const char *font_path = argc > 1 ? argv[1] : "/usr/share/kindling/fonts/DejaVuSans.ttf";
    kindle_font_t *font = kindle_font_load(font_path, 28);
    if (!font)
        fprintf(stderr, "warning: cannot load %s, drawing tick marks instead of labels\n",
                font_path);

    kindle_fb_clear(fb, KINDLE_WHITE);
    kindle_fb_refresh(fb, kindle_fb_bounds(fb), KINDLE_REFRESH_GC16);
    kindle_fb_wait(fb);

    int n = (int)(sizeof modes / sizeof modes[0]);
    int margin = 20;
    int band_h = (fb->height - margin * (n + 1)) / n;
    int band_w = fb->width - 2 * margin;

    for (int i = 0; i < n; i++) {
        kindle_rect_t band = {margin, margin + i * (band_h + margin), band_w, band_h};
        kindle_fb_rect_outline(fb, band, 3, KINDLE_BLACK);
        /* 16-step gray ramp inside the frame */
        int inner_w = band_w - 12;
        for (int g = 0; g < 16; g++) {
            kindle_rect_t cell = {band.x + 6 + g * inner_w / 16, band.y + 6,
                                  inner_w / 16 + 1, band_h / 2 - 6};
            kindle_fb_rect(fb, cell, KINDLE_GRAY(g));
        }
        if (font) {
            /* label in the lower half; also exercises UTF-8 + ellipsis */
            char label[96];
            snprintf(label, sizeof label, "%d. %s \xe2\x80\x94 \xc3\xa9\xc3\xb1 Code Kindling",
                     i + 1, modes[i].name);
            kindle_fb_text_clip(fb, band.x + 10, band.y + band_h / 2 + 4, label, font,
                                KINDLE_BLACK, band_w - 20);
        } else {
            /* label substitute: i+1 tick marks in the lower half */
            for (int t = 0; t <= i; t++)
                kindle_fb_rect(fb, (kindle_rect_t){band.x + 10 + t * 16, band.y + band_h / 2 + 8,
                                                  8, band_h / 2 - 16}, KINDLE_BLACK);
        }

        double t0 = now_ms();
        uint32_t marker = kindle_fb_refresh_ex(fb, band, modes[i].mode,
                                               modes[i].mode == KINDLE_REFRESH_GC16 ||
                                               modes[i].mode == KINDLE_REFRESH_REAGL ||
                                               modes[i].mode == KINDLE_REFRESH_REAGLD);
        double t1 = now_ms();
        int rc = kindle_fb_wait(fb);
        double t2 = now_ms();
        printf("%-14s marker=%u submit=%.1fms wait=%.1fms rc=%d wf=%u full=%d\n",
               modes[i].name, marker, t1 - t0, t2 - t1, rc,
               fb->last_refresh.waveform, fb->last_refresh.full);
        sleep(1);
    }

    /* Bounds safety on real hardware: none of these may crash. */
    kindle_fb_pixel(fb, 800, 1100, KINDLE_BLACK);
    kindle_fb_rect(fb, (kindle_rect_t){700, 1000, 500, 500}, KINDLE_GRAY(4));
    kindle_fb_refresh(fb, (kindle_rect_t){700, 1000, 500, 500}, KINDLE_REFRESH_GL16);
    kindle_fb_wait(fb);
    printf("out-of-bounds draw: ok\n");

    kindle_font_free(font);
    kindle_fb_close(fb);
    return 0;
}
