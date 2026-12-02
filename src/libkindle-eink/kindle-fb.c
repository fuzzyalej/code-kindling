/*
 * libkindle-eink: framebuffer core (open/close, clipped drawing).
 *
 * Real device: /dev/fb0 from mxc_epdc_fb. Geometry comes from
 * FBIOGET_VSCREENINFO / FBIOGET_FSCREENINFO: line_length is the stride
 * (it may be larger than xres), the visible frame starts at
 * (xoffset, yoffset) inside the virtual screen, and the whole smem_len is
 * mapped. Only 8bpp grayscale is supported.
 *
 * -DKINDLE_FB_MOCK: kindle_fb_open() returns a malloc'd 758x1024 buffer.
 */
#define _DEFAULT_SOURCE
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#ifndef KINDLE_FB_MOCK
#include <fcntl.h>
#include <linux/fb.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

#include "kindle-eink.h"
#include "kindle-internal.h"
#include "kindle-mxcfb.h"

/* ---- rect helpers ---- */

kindle_rect_t kindle_rect_intersect(kindle_rect_t a, kindle_rect_t b)
{
    kindle_rect_t r = a;
    if (!kindle__clip(&r, b)) {
        r.x = r.y = r.w = r.h = 0;
    }
    return r;
}

int kindle_rect_contains(kindle_rect_t r, int x, int y)
{
    if (r.w <= 0 || r.h <= 0)
        return 0;
    return (long long)x >= r.x && (long long)x < (long long)r.x + r.w &&
           (long long)y >= r.y && (long long)y < (long long)r.y + r.h;
}

/* ---- open / close ---- */

kindle_fb_t *kindle_fb_open_mem(int width, int height, int stride, uint8_t *buf)
{
    if (stride == 0)
        stride = width;
    if (width <= 0 || height <= 0 || stride < width) {
        errno = EINVAL;
        return NULL;
    }
    kindle_fb_t *fb = calloc(1, sizeof *fb);
    if (!fb)
        return NULL;
    fb->fd = -1;
    fb->width = width;
    fb->height = height;
    fb->stride = stride;
    fb->bpp = 8;
    fb->mem_len = (size_t)stride * (size_t)height;
    if (buf) {
        fb->mem = buf;
    } else {
        fb->mem = malloc(fb->mem_len);
        if (!fb->mem) {
            free(fb);
            return NULL;
        }
        memset(fb->mem, KINDLE_WHITE, fb->mem_len);
        fb->owns_mem = 1;
    }
    fb->pixels = fb->mem;
    return fb;
}

#ifdef KINDLE_FB_MOCK

kindle_fb_t *kindle_fb_open_dev(const char *path)
{
    (void)path;
    return kindle_fb_open_mem(KINDLE_MOCK_WIDTH, KINDLE_MOCK_HEIGHT, 0, NULL);
}

#else

kindle_fb_t *kindle_fb_open_dev(const char *path)
{
    struct fb_var_screeninfo vinfo;
    struct fb_fix_screeninfo finfo;
    int saved;

    if (!path)
        path = "/dev/fb0";
    int fd = open(path, O_RDWR | O_CLOEXEC);
    if (fd < 0)
        return NULL;
    if (ioctl(fd, FBIOGET_VSCREENINFO, &vinfo) < 0 ||
        ioctl(fd, FBIOGET_FSCREENINFO, &finfo) < 0)
        goto fail;
    if (vinfo.bits_per_pixel != 8 || vinfo.xres == 0 || vinfo.yres == 0 ||
        finfo.line_length < vinfo.xres || finfo.smem_len == 0) {
        errno = ENOTSUP;
        goto fail;
    }

    size_t stride = finfo.line_length;
    size_t frame = stride * vinfo.yres;
    size_t xoff = vinfo.xoffset, yoff = vinfo.yoffset;
    /* Use the panned frame if it fits in smem, else fall back to the top. */
    if (xoff + vinfo.xres > stride || (yoff + vinfo.yres) * stride > finfo.smem_len)
        xoff = yoff = 0;
    if (frame > finfo.smem_len) {
        errno = ENOTSUP;
        goto fail;
    }

    void *mem = mmap(NULL, finfo.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (mem == MAP_FAILED)
        goto fail;

    kindle_fb_t *fb = calloc(1, sizeof *fb);
    if (!fb) {
        munmap(mem, finfo.smem_len);
        goto fail;
    }
    fb->fd = fd;
    fb->mem = mem;
    fb->mem_len = finfo.smem_len;
    fb->is_mmap = 1;
    fb->owns_mem = 1;
    fb->width = (int)vinfo.xres;
    fb->height = (int)vinfo.yres;
    fb->stride = (int)stride;
    fb->bpp = 8;
    fb->pixels = fb->mem + yoff * stride + xoff;
    /* Legacy eink_fb (K3/K4) stores 0 = white; mxc_epdc_fb in hardware
     * night mode (GRAYSCALE_8BIT_INVERTED) displays inverted. Compensate
     * so logical 0 is always black on the panel. */
    fb->invert = strncmp(finfo.id, "eink_fb", 7) == 0 ||
                 vinfo.grayscale == GRAYSCALE_8BIT_INVERTED;
    return fb;

fail:
    saved = errno;
    close(fd);
    errno = saved;
    return NULL;
}

#endif /* KINDLE_FB_MOCK */

kindle_fb_t *kindle_fb_open(void)
{
#ifdef KINDLE_FB_MOCK
    return kindle_fb_open_dev(NULL);
#else
    const char *dev = getenv("KINDLE_FB_DEV");
    return kindle_fb_open_dev(dev && *dev ? dev : "/dev/fb0");
#endif
}

void kindle_fb_close(kindle_fb_t *fb)
{
    if (!fb)
        return;
#ifndef KINDLE_FB_MOCK
    if (fb->is_mmap)
        munmap(fb->mem, fb->mem_len);
    if (fb->fd >= 0)
        close(fb->fd);
#endif
    if (fb->owns_mem && !fb->is_mmap)
        free(fb->mem);
    free(fb);
}

/* ---- accessors ---- */

int kindle_fb_width(const kindle_fb_t *fb) { return fb ? fb->width : 0; }
int kindle_fb_height(const kindle_fb_t *fb) { return fb ? fb->height : 0; }

kindle_rect_t kindle_fb_bounds(const kindle_fb_t *fb)
{
    kindle_rect_t r = {0, 0, 0, 0};
    if (fb)
        r = kindle__fb_rect(fb);
    return r;
}

/* ---- drawing ---- */

void kindle_fb_pixel(kindle_fb_t *fb, int x, int y, uint8_t gray)
{
    if (!fb || x < 0 || y < 0 || x >= fb->width || y >= fb->height)
        return;
    *kindle__px(fb, x, y) = kindle__enc(fb, gray);
}

uint8_t kindle_fb_get_pixel(const kindle_fb_t *fb, int x, int y)
{
    if (!fb || x < 0 || y < 0 || x >= fb->width || y >= fb->height)
        return KINDLE_WHITE;
    return kindle__enc(fb, *kindle__px(fb, x, y));
}

void kindle_fb_rect(kindle_fb_t *fb, kindle_rect_t r, uint8_t gray)
{
    if (!fb || !kindle__clip(&r, kindle__fb_rect(fb)))
        return;
    uint8_t v = kindle__enc(fb, gray);
    for (int y = r.y; y < r.y + r.h; y++)
        memset(kindle__px(fb, r.x, y), v, (size_t)r.w);
}

void kindle_fb_hline(kindle_fb_t *fb, int x, int y, int w, uint8_t gray)
{
    kindle_rect_t r = {x, y, w, 1};
    kindle_fb_rect(fb, r, gray);
}

void kindle_fb_vline(kindle_fb_t *fb, int x, int y, int h, uint8_t gray)
{
    kindle_rect_t r = {x, y, 1, h};
    kindle_fb_rect(fb, r, gray);
}

void kindle_fb_rect_outline(kindle_fb_t *fb, kindle_rect_t r, int t, uint8_t gray)
{
    if (!fb || t <= 0 || r.w <= 0 || r.h <= 0)
        return;
    if ((long long)t * 2 >= r.w || (long long)t * 2 >= r.h) {
        kindle_fb_rect(fb, r, gray);
        return;
    }
    /* r.w/r.h > 2t here, so none of these sums can overflow beyond r. */
    kindle_rect_t top = {r.x, r.y, r.w, t};
    kindle_rect_t bot = {r.x, (int)((long long)r.y + r.h - t), r.w, t};
    kindle_rect_t lft = {r.x, (int)((long long)r.y + t), t, r.h - 2 * t};
    kindle_rect_t rgt = {(int)((long long)r.x + r.w - t), (int)((long long)r.y + t), t, r.h - 2 * t};
    kindle_fb_rect(fb, top, gray);
    kindle_fb_rect(fb, bot, gray);
    kindle_fb_rect(fb, lft, gray);
    kindle_fb_rect(fb, rgt, gray);
}

/* Inset of row `row` (0 = top) of an h px tall box with corner radius rad:
 * how many px at each end of the row lie outside the rounded corners. A pixel
 * is inside when its centre is within rad of the corner circle's centre. */
static int round_inset(int row, int h, int rad)
{
    int d = row < h - 1 - row ? row : h - 1 - row;
    if (d >= rad)
        return 0;
    /* centre distances in half pixels: dy = 2*rad - (2*d + 1) */
    long long dy = 2LL * rad - (2LL * d + 1), r2 = 4LL * rad * rad;
    int in = 0;
    while (in < rad) {
        long long dx = 2LL * rad - (2LL * in + 1);
        if (dx * dx + dy * dy <= r2)
            break;
        in++;
    }
    return in;
}

static int clamp_radius(kindle_rect_t r, int rad)
{
    if (rad < 0)
        rad = 0;
    if (rad > r.w / 2)
        rad = r.w / 2;
    if (rad > r.h / 2)
        rad = r.h / 2;
    return rad;
}

void kindle_fb_round_rect(kindle_fb_t *fb, kindle_rect_t r, int rad, uint8_t gray)
{
    if (!fb || r.w <= 0 || r.h <= 0)
        return;
    rad = clamp_radius(r, rad);
    for (int row = 0; row < r.h; row++) {
        int in = round_inset(row, r.h, rad);
        kindle_fb_hline(fb, r.x + in, r.y + row, r.w - 2 * in, gray);
    }
}

void kindle_fb_round_rect_outline(kindle_fb_t *fb, kindle_rect_t r, int rad, int t, uint8_t gray)
{
    if (!fb || t <= 0 || r.w <= 0 || r.h <= 0)
        return;
    rad = clamp_radius(r, rad);
    if ((long long)t * 2 >= r.w || (long long)t * 2 >= r.h) {
        kindle_fb_round_rect(fb, r, rad, gray);
        return;
    }
    /* the hole: r inset by t, with the radius shrunk by t */
    kindle_rect_t h = {r.x + t, r.y + t, r.w - 2 * t, r.h - 2 * t};
    int hrad = clamp_radius(h, rad - t);
    for (int row = 0; row < r.h; row++) {
        int in = round_inset(row, r.h, rad);
        int x0 = r.x + in, x1 = r.x + r.w - in;
        int hrow = row - t;
        if (hrow < 0 || hrow >= h.h) {
            kindle_fb_hline(fb, x0, r.y + row, x1 - x0, gray);
            continue;
        }
        int hin = round_inset(hrow, h.h, hrad);
        int h0 = h.x + hin, h1 = h.x + h.w - hin;
        kindle_fb_hline(fb, x0, r.y + row, h0 - x0, gray);
        kindle_fb_hline(fb, h1, r.y + row, x1 - h1, gray);
    }
}

void kindle_fb_key(kindle_fb_t *fb, kindle_rect_t r, uint8_t fill)
{
    kindle_fb_round_rect(fb, r, KINDLE_UI_RADIUS, fill);
    kindle_fb_round_rect_outline(fb, r, KINDLE_UI_RADIUS, KINDLE_UI_LINE, KINDLE_BLACK);
}

void kindle_fb_invert_round(kindle_fb_t *fb, kindle_rect_t r, int rad)
{
    if (!fb || r.w <= 0 || r.h <= 0)
        return;
    rad = clamp_radius(r, rad);
    for (int row = 0; row < r.h; row++) {
        int in = round_inset(row, r.h, rad), y = r.y + row;
        for (int x = r.x + in; x < r.x + r.w - in; x++)
            kindle_fb_pixel(fb, x, y, (uint8_t)(255 - kindle_fb_get_pixel(fb, x, y)));
    }
}

void kindle_fb_fade(kindle_fb_t *fb, kindle_rect_t r, uint8_t hi_black, uint8_t lo_white)
{
    if (!fb || !kindle__clip(&r, kindle__fb_rect(fb)))
        return;
    int span = (int)lo_white - (int)hi_black;
    for (int y = r.y; y < r.y + r.h; y++)
        for (int x = r.x; x < r.x + r.w; x++) {
            int g = kindle_fb_get_pixel(fb, x, y);
            kindle_fb_pixel(fb, x, y, (uint8_t)(hi_black + (g * span + 127) / 255));
        }
}

void kindle_fb_blit(kindle_fb_t *fb, kindle_rect_t r, const uint8_t *data)
{
    if (!fb || !data)
        return;
    kindle_rect_t c = r;
    if (!kindle__clip(&c, kindle__fb_rect(fb)))
        return;
    size_t sx = (size_t)((long long)c.x - r.x);
    size_t sy = (size_t)((long long)c.y - r.y);
    size_t sstride = (size_t)r.w;
    for (int row = 0; row < c.h; row++) {
        const uint8_t *src = data + (sy + (size_t)row) * sstride + sx;
        uint8_t *dst = kindle__px(fb, c.x, c.y + row);
        if (fb->invert) {
            for (int i = 0; i < c.w; i++)
                dst[i] = (uint8_t)(255 - src[i]);
        } else {
            memcpy(dst, src, (size_t)c.w);
        }
    }
}

void kindle_fb_clear(kindle_fb_t *fb, uint8_t gray)
{
    if (!fb)
        return;
    kindle_fb_rect(fb, kindle__fb_rect(fb), gray);
}
