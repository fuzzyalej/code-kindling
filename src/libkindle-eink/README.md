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
- `kindle_fb_wait_marker()` blocks until an update completes;
  `kindle_fb_wait_recent(fb, marker, max_age_ms)` only waits when that
  marker was submitted less than `max_age_ms` ago (else returns at once
  without the ioctl), for "don't start a new update over a running one".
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

## Sleep screen

`kindle-sleep.c`, used by the launcher and the reader on powerd's
`suspend`: punk graffiti, one slogan of
[`assets/sleep-slogans.txt`](../../assets/sleep-slogans.txt) per screen, a
different one on every suspend.

```c
kindle_sleep_draw(fb, kindle_sleep_next(NULL)); /* then a GC16 refresh */
```

* **Art.** `tools/gen-sleep-art.py` lays every slogan out as one full
  63x42 screen of text: big figlet lettering (`big`, else `slant`,
  `standard`, `small`, the first that fits; long slogans wrap over several
  banner lines, the most balanced split), paint drips hanging from the
  letters' baselines, spray dots around them, a `z Z z` tag, the caption
  (`-=[ slogan ]=-`, or the text after `|` in the asset), the wake hint and
  the footer. Drips and spray are seeded from the slogan text, so the
  output is reproducible. It fails when a slogan cannot fit.
  `make art` regenerates `kindle-sleep-art.h` (needs figlet, dev time
  only); the header is committed because Buildroot builds this directory
  without `assets/` or figlet.
* **Font.** `kindle-cellfont.h`, the boot splash's 1-bit 12x24 DejaVu Sans
  Mono Bold cell font (a copy of `src/kindling-splash/font.h`, `make
  cellfont`; licence in `LICENSE.DejaVu`). The 63x42 grid is 756x1008 px,
  centred on the 758x1024 panel. Pure black and white, no FreeType. The
  lettering rows are drawn with a "fat marker" stroke (every glyph pixel
  grown 2 px right and 1 px down: 4-5 px strokes instead of 2-3 px), the
  caption, hint and footer with the plain font.
* **Rotation.** `kindle_sleep_next(path)` returns the index after the one in
  the state file and writes it back (temp file + rename). Default path:
  `$KINDLING_SLEEP_STATE`, else `${KINDLING_STORAGE:-/mnt/storage}/kindling/sleep-slogan`
  (one decimal line), so the launcher and the reader share one rotation.
  The directory is never created (storage not mounted: nothing is written
  to the rootfs mount point). A missing or unreadable file continues from
  the index this process showed last, so the rotation still advances in a
  running launcher when the storage is read-only.
* **Tests.** `tests/test-sleep.c`: every screen fits the panel with a 12 px
  white margin, is pure black/white, roughly centred and distinct; the
  rotation persists, wraps, survives garbage and an unwritable path.
  `make -C tests sleep-art-check` (part of `make test`) fails when
  `kindle-cellfont.h` differs from the splash's font or, with figlet
  installed, `kindle-sleep-art.h` is stale. `SLEEP_PREVIEW_DIR=dir
  tests/test-sleep` writes `dir/sleep-NN.pgm` for every slogan.

To change the slogans: edit `assets/sleep-slogans.txt`, `make -C
src/libkindle-eink art`, check the previews, commit both files.
