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
Only old glibc APIs are used (the image has glibc 2.38, but the kernel is
3.0.35: nothing that needs a newer syscall; see docs/TOOLCHAIN.md).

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

## Controls' look

The keyboard's visual language for app UIs (the launcher and the reader use
it), in `kindle-eink.h`: `KINDLE_UI_RADIUS` (7), `KINDLE_UI_LINE` (1),
`KINDLE_UI_TRAY` (`0xDD`), `KINDLE_UI_EDGE` (hairline, `0x99`),
`KINDLE_UI_SECONDARY` (`0xBB`) and `KINDLE_UI_RULE` (list separators,
`0xCC`); `kindle_fb_key(fb, r, fill)` draws a key (rounded fill + 1 px black
outline, corners untouched), `kindle_fb_invert_round(fb, r, radius)` inverts
a rounded rect (touch feedback; twice restores it) and
`kindle_fb_fade(fb, r, hi_black, lo_white)` maps r's grays linearly into
`hi_black..lo_white` (a modal scrim). Gray needs GL16/GC16: DU is black and
white only. (`kindle-kbd.c` keeps its own copies of the same values.)

## Keyboard

`kindle-kbd.c` draws a QWERTY (ASCII) on-screen keyboard over the bottom 3/8
of the screen (`kindle_kbd_area(w, h)`: 384 px of 1024); the caller keeps the
rest for its text field. UTF-8 text out, in `kindle_kbd_t.text`.

```c
kindle_kbd_t k;
kindle_kbd_init(&k, kindle_kbd_area(w, h), font, "initial", 64, "Done");
kindle_kbd_draw(fb, &k);                      /* no refresh */
kindle_fb_refresh(fb, k.area, KINDLE_REFRESH_GL16);
/* per tap: */
switch (kindle_kbd_tap(&k, fb, x, y)) {
case KINDLE_KBD_TEXT:   /* k.text changed: update the text field (DU/GL16) */
case KINDLE_KBD_DONE:   /* done key */
case KINDLE_KBD_LAYOUT: /* layer/shift toggled; the keyboard is redrawn */
case KINDLE_KBD_NONE:   break;
}
```

Layout: a light-gray tray (`KINDLE_GRAY(13)`, a darker hairline on top) with
8 px side and 12 px top/bottom padding, 8 px between keys and 12 px between
rows: four rows of `(area.h - 24 + 12) / 4` px, keys 12 px shorter (81 px on
the PW2, >= 70 px on a 1024 px screen). Keys are white with a 1 px black
outline and 7 px rounded corners (`kindle_fb_round_rect` /
`kindle_fb_round_rect_outline`, hard-edged); shift, backspace, `?123`/`ABC`
and done are filled mid-gray (`KINDLE_GRAY(11)`), and shift turns dark gray
with a white arrow while it is on. A pressed key is filled black with a white
label. Letters: `qwertyuiop` / `asdfghjkl`
(indented half a key) / shift, `zxcvbnm`, backspace / `?123`, space, done.
Symbols (`?123` / `ABC` toggles): digits / `-/:;()&@"'` / `.,?!_+=%` and
backspace / `ABC`, space, done. Shift is one-shot (the next letter only; the
labels are drawn upper-case while it is on). Text is append-only; backspace
removes the last code point; a key that would push the text past `max` bytes
is ignored (`KINDLE_KBD_NONE`). `kindle_kbd_press` changes state only.

Labels: the caller's font picks the typeface only; the keyboard draws its
labels in sizes derived from the key height (81 px on the PW2), loaded once
from the same font file and owned by the caller's font object (internal
`kindle__font_sized`, freed with `kindle_font_free`; the caller's font keeps
its size): letters and symbols at 52% of the key height in px per em (42 px;
DejaVu Sans: cap height ~31 px, ~38% of the key, `w`/`m` keep a margin to the
key sides), the shift/backspace icons at 52%, the words (`?123`/`ABC`,
`space`, done) at 36%. Every label is centred on the band from its cap height
down to half the font's descender, so descender letters (`p`, `y`, `q`, `j`)
do not look low and all keys share one baseline per row.

Refresh rules (`kindle_kbd_tap`): the key is drawn inverted and refreshed
alone with DU, the state changes, then the key is redrawn normally and
refreshed alone: DU for the white keys (letters, symbols, space), GL16 for the
gray backspace and done keys. DU is 1-bit: it would turn their gray fill black
or white, while the white keys are black and white only (black outline and
label; the label's antialiasing snaps to 1 bit until the next full redraw).
The tray in a key's rounded corners is redrawn with the same gray, so those
pixels do not change and the partial update leaves them alone.

If the labels change (shift or `?123`/`ABC`, result `KINDLE_KBD_LAYOUT`; or a
letter typed while shift is on, result still `KINDLE_KBD_TEXT`) there is no
DU invert: the keyboard area is redrawn and refreshed with **one GC16
(UPDATE_MODE_FULL) of the keyboard area only**, a short flash of the bottom
3/8 while the rest of the screen stays still. Why GC16 here (the one
exception to "no GC16 for interaction"):

* The old sequence was a DU of the key, then a GL16 of the whole area over
  pixels the DU was still driving; the EPDC ran them one after the other, so
  the panel showed two stages, and GL16 (non-flashing, tuned for small
  gray-to-gray changes) over ~40 large glyphs changing at once left ghosts of
  the old labels and settled unevenly across the keys.
* GC16 drives every pixel of the region through black/white to its target,
  so all keys change in the same single pass and no trace of the old labels
  (or of earlier presses' DU-snapped antialiasing) remains. FULL rather than
  PARTIAL so the gray tray and special keys are refreshed too and the whole
  area flashes uniformly instead of only the changed glyph pixels.
* It costs about the same time as the GL16 it replaces (~490 ms vs ~485 ms
  measured for page turns, docs/DEVICE-FACTS.md) and layer/shift changes are
  rare compared with character presses, which stay DU of the key (fast, no
  flash). REAGL is full-screen only on the PW2 (would refresh the text field
  too); GC16_FAST/AUTO are partial and would ghost like GL16.

A press that changes the text always returns `KINDLE_KBD_TEXT`. Never a
full-screen refresh; the caller refreshes its own text field.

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
* **Other styles** (Settings > Display > Sleep screen; composed by
  `kl_sleep_draw` in `src/kindling-launcher/sleepscreen.c`):
  `kindle_sleep_draw_pgm(fb, path)` draws a full-screen P5 PGM of exactly
  the panel size 1:1 (the reader's saved `<key>-sleep.pgm` book cover); any
  other size, a bad header or short data returns -1 and draws nothing.
  `kindle_sleep_owner_band(fb, font, text)` paints a white
  `KINDLE_SLEEP_BAND_H` (72) px band at the bottom with a 2 px black rule
  and the text centred (clipped to w - 32 px). On the graffiti it covers
  the bottom rows (wake hint and footer). The band needs a FreeType font:
  `tests/test-sleep` links `kindle-font.c`.
* **Tests.** `tests/test-sleep.c`: every screen fits the panel with a 12 px
  white margin, is pure black/white, roughly centred and distinct; the
  rotation persists, wraps, survives garbage and an unwritable path; a
  PGM is drawn 1:1 or not at all; the band's rule, white and text.
  `make -C tests sleep-art-check` (part of `make test`) fails when
  `kindle-cellfont.h` differs from the splash's font or, with figlet
  installed, `kindle-sleep-art.h` is stale. `SLEEP_PREVIEW_DIR=dir
  tests/test-sleep` writes `dir/sleep-NN.pgm` for every slogan.

To change the slogans: edit `assets/sleep-slogans.txt`, `make -C
src/libkindle-eink art`, check the previews, commit both files.
