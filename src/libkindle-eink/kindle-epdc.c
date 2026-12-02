/*
 * libkindle-eink: EPDC refresh via MXCFB_SEND_UPDATE (Kindle mxc_epdc_fb).
 *
 * Ioctl numbers, struct layout and the hist_* / flags policy follow
 * koreader-base ffi/mxcfb_kindle_h.lua and ffi/framebuffer_mxcfb.lua
 * (refresh_k51, mxc_update, kindle_carta_mxc_wait_for_update_complete).
 * See kindle-mxcfb.h.
 *
 * Under -DKINDLE_FB_MOCK (or for memory framebuffers, fd < 0) no ioctl is
 * issued; the request is only recorded in fb->last_refresh.
 */
#include <errno.h>
#include <string.h>
#include <time.h>

#ifndef KINDLE_FB_MOCK
#include <sys/ioctl.h>
#endif

#include "kindle-eink.h"
#include "kindle-internal.h"
#include "kindle-mxcfb.h"

static long long mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static const struct {
    uint32_t waveform;
    int full; /* default update mode */
} mode_table[KINDLE_REFRESH_MODE_COUNT] = {
    [KINDLE_REFRESH_GC16] = {WAVEFORM_MODE_GC16, 1},
    [KINDLE_REFRESH_DU] = {WAVEFORM_MODE_DU, 0},
    [KINDLE_REFRESH_A2] = {WAVEFORM_MODE_A2, 0},
    [KINDLE_REFRESH_GL16] = {WAVEFORM_MODE_GL16, 0},
    [KINDLE_REFRESH_AUTO] = {WAVEFORM_MODE_AUTO, 0},
    [KINDLE_REFRESH_GC16_FAST] = {WAVEFORM_MODE_GC16_FAST, 0},
    /* koreader-base: "REAGL updates (almost) always need to be full" */
    [KINDLE_REFRESH_REAGL] = {WAVEFORM_MODE_REAGL, 1},
    [KINDLE_REFRESH_REAGLD] = {WAVEFORM_MODE_REAGLD, 1},
};

/* Grow a 1-px-thin dimension to 2 px, staying inside [0, limit). */
static void grow_axis(int *pos, int *len, int limit)
{
    if (*len >= 2 || limit < 2)
        return;
    *len = 2;
    if (*pos + 2 > limit)
        *pos = limit - 2;
}

uint32_t kindle_fb_refresh_ex(kindle_fb_t *fb, kindle_rect_t r,
                              kindle_refresh_mode_t mode, int full)
{
    if (!fb || (unsigned)mode >= KINDLE_REFRESH_MODE_COUNT)
        return 0;
    if (!kindle__clip(&r, kindle__fb_rect(fb)))
        return 0;
    /* 1x1 / 1px-thin updates have crashed the PW2 EPDC
     * (koreader/koreader#1299, #1486). */
    grow_axis(&r.x, &r.w, fb->width);
    grow_axis(&r.y, &r.h, fb->height);
    if (r.w < 2 || r.h < 2)
        return 0;

    uint32_t wf = mode_table[mode].waveform;
    struct mxcfb_update_data upd;
    memset(&upd, 0, sizeof upd);
    upd.update_region.left = (uint32_t)r.x;
    upd.update_region.top = (uint32_t)r.y;
    upd.update_region.width = (uint32_t)r.w;
    upd.update_region.height = (uint32_t)r.h;
    upd.waveform_mode = wf;
    upd.update_mode = full ? UPDATE_MODE_FULL : UPDATE_MODE_PARTIAL;
    /* refresh_k51: "try to mostly follow what the stock reader does" */
    if (wf == WAVEFORM_MODE_REAGL || wf == WAVEFORM_MODE_REAGLD) {
        upd.hist_bw_waveform_mode = wf;
        upd.hist_gray_waveform_mode = wf;
    } else {
        upd.hist_bw_waveform_mode = WAVEFORM_MODE_DU;
        upd.hist_gray_waveform_mode = WAVEFORM_MODE_GC16_FAST;
    }
    if (wf == WAVEFORM_MODE_GC16)
        upd.hist_gray_waveform_mode = wf;
    upd.temp = TEMP_USE_AUTO;
    upd.flags = (wf == WAVEFORM_MODE_DU) ? EPDC_FLAG_FORCE_MONOCHROME : 0;

    uint32_t marker = fb->next_marker + 1;
    if (marker == 0)
        marker = 1;
    fb->next_marker = marker;
    upd.update_marker = marker;

#ifndef KINDLE_FB_MOCK
    if (fb->fd >= 0) {
        int rc;
        do {
            rc = ioctl(fb->fd, MXCFB_SEND_UPDATE, &upd);
        } while (rc < 0 && errno == EINTR);
        if (rc < 0)
            return 0;
    }
#endif

    kindle_refresh_record_t *rec = &fb->last_refresh;
    rec->count++;
    rec->region = r;
    rec->mode = mode;
    rec->full = full ? 1 : 0;
    rec->waveform = wf;
    rec->flags = upd.flags;
    rec->marker = marker;
    unsigned slot = fb->recent_next++ % KINDLE_FB_RECENT;
    fb->recent_marker[slot] = marker;
    fb->recent_ms[slot] = mono_ms();
    return marker;
}

void kindle_fb_refresh(kindle_fb_t *fb, kindle_rect_t r, kindle_refresh_mode_t mode)
{
    if ((unsigned)mode >= KINDLE_REFRESH_MODE_COUNT)
        return;
    kindle_fb_refresh_ex(fb, r, mode, mode_table[mode].full);
}

int kindle_fb_wait_marker(kindle_fb_t *fb, uint32_t marker)
{
    if (!fb)
        return -1;
    if (marker == 0)
        return 0;
    fb->last_refresh.waited_marker = marker;
    fb->last_refresh.wait_count++;
#ifndef KINDLE_FB_MOCK
    if (fb->fd >= 0) {
        struct mxcfb_update_marker_data md = {marker, 0};
        int rc;
        do {
            rc = ioctl(fb->fd, MXCFB_WAIT_FOR_UPDATE_COMPLETE, &md);
        } while (rc < 0 && errno == EINTR);
        if (rc < 0 && errno == ENOTTY) {
            /* Pre-PW2 kernels: 4-byte marker variant. */
            uint32_t m = marker;
            do {
                rc = ioctl(fb->fd, MXCFB_WAIT_FOR_UPDATE_COMPLETE_PEARL, &m);
            } while (rc < 0 && errno == EINTR);
        }
        /* EINVAL: the driver no longer knows the marker, i.e. the update
         * already completed and was retired. Success returns >= 0. */
        if (rc < 0 && errno == EINVAL)
            return 0;
        return rc < 0 ? -1 : 0;
    }
#endif
    return 0;
}

int kindle_fb_wait(kindle_fb_t *fb)
{
    if (!fb)
        return -1;
    return kindle_fb_wait_marker(fb, fb->last_refresh.marker);
}

int kindle_fb_wait_recent(kindle_fb_t *fb, uint32_t marker, int max_age_ms)
{
    if (!fb)
        return -1;
    if (marker == 0)
        return 1;
    for (int i = 0; i < KINDLE_FB_RECENT; i++) {
        if (fb->recent_marker[i] != marker)
            continue;
        if (mono_ms() - fb->recent_ms[i] >= max_age_ms)
            return 1; /* long done: no ioctl */
        return kindle_fb_wait_marker(fb, marker) == 0 ? 0 : -1;
    }
    return 1;
}
