# libkindle-eink

Framebuffer, EPDC refresh, touch gestures and FreeType text for the Kindle
PaperWhite 2 (mxc_epdc_fb, 758x1024 8bpp, cyttsp4_mt touchscreen). The API
is documented in `include/kindle-eink.h`.

## Build

```sh
make -C src/libkindle-eink                                  # native
make -C src/libkindle-eink CROSS_COMPILE=arm-linux-gnueabihf-
make -C src/libkindle-eink FREETYPE_CFLAGS=-I/x/include/freetype2 FREETYPE_LIBS="-L/x/lib -lfreetype"
make -C src/libkindle-eink install DESTDIR=$TARGET PREFIX=/usr
```

Link consumers with `libkindle-eink.a $(FREETYPE_LIBS)` (`make print-libs`).
Only glibc 2.17-era APIs are used (device userspace: glibc 2.20).

## Tests

```sh
make -C tests test        # host tests, -DKINDLE_FB_MOCK
make -C tests sanitize    # same with ASan + UBSan
make -C tests on-device   # compile tests/on-device/*.c (run on the Kindle)
```

## Conventions

- Gray: logical `0 = KINDLE_BLACK`, `255 = KINDLE_WHITE` (native PW2 mxc_epdc_fb);
  inverted internally for legacy `eink_fb` or `GRAYSCALE_8BIT_INVERTED`.
- `kindle_fb_text(fb, x, y, ...)`: `(x, y)` is the top-left of the line box;
  the baseline is at `y + metrics.ascent`; line height is `metrics.height_px`.
- Drawing never shows up until `kindle_fb_refresh()`. GC16/REAGL flash
  (UPDATE_MODE_FULL); DU/A2/GL16/AUTO/GC16_FAST are partial.
- Touch env: `KINDLE_TOUCH_DEV`, `KINDLE_TOUCH_SWAP_XY`, `KINDLE_TOUCH_INVERT_X`,
  `KINDLE_TOUCH_INVERT_Y`; fb: `KINDLE_FB_DEV`.

## Typical loop

```c
kindle_fb_t *fb = kindle_fb_open();
kindle_touch_t *t = kindle_touch_open();
kindle_touch_set_display_size(t, kindle_fb_width(fb), kindle_fb_height(fb));
kindle_font_t *f = kindle_font_load("/usr/share/kindling/fonts/DejaVuSans.ttf", 28);
kindle_fb_clear(fb, KINDLE_WHITE);
kindle_fb_text(fb, 20, 20, "Hello", f, KINDLE_BLACK);
kindle_fb_refresh(fb, kindle_fb_bounds(fb), KINDLE_REFRESH_GC16);
for (;;) {
    kindle_event_t ev;
    int r = kindle_touch_read_timeout(t, 60000, &ev); /* 0 = timeout: redraw clock */
    if (r < 0) break;
    if (r == 1 && ev.type == KINDLE_EVENT_TAP) { /* ev.tap.x, ev.tap.y */ }
}
```
