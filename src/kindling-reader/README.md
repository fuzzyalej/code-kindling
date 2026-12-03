# kindling-reader

`kindling-reader` is the Code Kindling e-book reader for the Kindle
Paperwhite 2 (758x1024, 8bpp e-ink, touch). It opens EPUB, PDF, CBZ, FB2 and XPS with
MuPDF 1.22 and draws pages straight to the framebuffer with libkindle-eink.
EPUB text is set in Literata or Inter, ragged-right, in six sizes.

The launcher runs it in the foreground with the book as its only argument:
it shares the touchscreen (never grabs it) and logs to stdout/stderr. Other
formats (MOBI/AZW/AZW3/PRC, TXT, CBR, DJVU) can't be opened yet; see
`docs/BACKLOG.md`.

## Build and test

```sh
make                                      # host build
make CROSS_COMPILE=arm-linux-gnueabihf-   # cross build (or CC=... AR=...)
make test                                 # host unit tests (tests/reader)
make sanitize                             # same, under ASan + UBSan
make render                               # reader-mock --render of the fixtures -> tests/reader/out
make install DESTDIR=$TARGET_DIR          # -> /usr/bin/kindling-reader
```

From the top of the repository, `make test-reader` builds MuPDF for the
host (`output/host-mupdf`) and runs the reader tests with it, including the
MuPDF document layer (`test_doc`) and the page view (`test_view`).
`make -C tests/reader loop` runs the real event loop of `reader-mock` fed
through FIFOs.

- **MuPDF**: `MUPDF_CFLAGS` / `MUPDF_LIBS`. The image links the static
  kindling-mupdf from staging (`package/kindling-mupdf/README.md`):
  `MUPDF_LIBS="-Wl,--gc-sections -lkindle-eink -lmupdf -lmupdf-third -lm"`.
- **One FreeType.** libkindle-eink's text code links against the FreeType
  bundled in `libmupdf-third`. `FREETYPE_CFLAGS` is for headers only. Never
  add `-lfreetype` when `MUPDF_LIBS` is set: the binary must not need
  `libfreetype.so.6` or `libmupdf.so`.
- libkindle-eink is built in place by a sub-make, and `util.c` comes from
  `../kindling-launcher`. Run `make clean` when you switch between host and
  cross builds.
- The version string is compiled in from `git describe` (`KINDLING_VERSION=`
  overrides it).
- The code only uses APIs that exist in glibc 2.20 (the binary still carries
  newer symbol versions, GLIBC_2.29-2.38, from the Buildroot glibc it is
  built against; the real constraint is the kernel 3.0.35 syscall set). Avoid `getrandom`, `reallocarray`,
  `explicit_bzero`, `memfd_create`, `copy_file_range` and `statx`.

Buildroot: `package/kindling-reader` (binary) and
`package/kindling-reader-fonts` (Literata 3.103 + Inter 4.1 static TTFs,
installed as `/usr/share/kindling/fonts/reader/<Face>-<Style>.ttf` with
`OFL-Literata.txt` and `OFL-Inter.txt`).

## Command line

| command | |
|---|---|
| `kindling-reader BOOK` | read BOOK |
| `kindling-reader --version` | print `kindling-reader <version>` |
| `kindling-reader --paginate SIZE FACE BOOK` | the background page counter. The reader runs itself this way (`/proc/self/exe`). SIZE is the size index 0..5, FACE `literata` or `inter`. Exit 0: the counts are in BOOK's page-count cache |
| `kindling-reader --cover BOOK OUTDIR` | the launcher's cover helper (one book per process, nice 19, never touches the display). Writes `OUTDIR/<key>.pgm` (150x200 8-bit PGM, when a cover could be made) and then `OUTDIR/<key>.meta` (`v=1`, `title=`, `author=`, `cover=0\|1`; written last, it marks the book done). EPUB: the OPF cover image and dc:title/dc:creator; other formats, or an EPUB without a usable cover image: the first page with ink (up to 3 blank pages skipped) and `info:Title`/`info:Author`. MuPDF memory is capped (`KINDLING_READER_COVER_MB`); a run without a cover removes a stale `<key>.pgm`. Exit 0 done, 1 bad arguments or OUTDIR not writable, 2 the book can't be read or opened (nothing written) |
| `kindling-reader --sleep-cover BOOK OUTDIR` | the reader's own sleep-cover helper (started by the reader, see **Sleep cover** below): writes `OUTDIR/<key>-sleep.pgm`, the cover (EPUB cover image, else the first page with ink) fitted to 758x1024, centred on white, 8-bit PGM. Same nice 19 and memory cap as `--cover`; no cover: no file, exit 0. Exit codes as `--cover` |
| `kindling-reader --render DIR BOOK [SHOTS]` | host: render screens into a 758x1024 memory framebuffer and write `DIR/<stem>-NN-<name>.pgm`. SHOTS is a comma-separated list from `first`, `next`, `last`, `menu`, `menu-larger`, `menu-inter`, `contents`, `contents-p2`, `sleep`, `menu-light` (the menu after a tap on the light +). Settings and position live in a private temporary `KINDLING_STORAGE`; the real `settings.conf` is never written. The frontlight control file is a copy in that dir too (seeded with the current level): `--render` never changes the light |

Exit codes:

| code | meaning |
|---|---|
| 0 | Library tapped, or SIGTERM/SIGINT (position saved) |
| 1 | bad arguments; `--render`: a PGM could not be written; `--cover`: OUTDIR not writable |
| 2 | the document can't be opened (or reopened after a restyle) |
| 3 | framebuffer, touchscreen or UI font (`Inter-Regular.ttf`) missing, or the touchscreen keeps failing |

## Reading

- **Tap zones**: left third = previous page, the centre cell = menu,
  everything else = next page. Swipe left for next, right for previous.
- **Links**: a tap on an internal link of the page (e.g. the hyperlinked
  contents page of a Gutenberg book; PDF link annotations too), within 8 px
  of its box, follows it before any tap zone or the menu cell: the reader
  jumps there like a Contents entry (GC16, position saved). External links
  (`http:`, `mailto:`, ...) and internal links that don't resolve (a
  `#fragment` that isn't there, a file outside the spine) are ignored: the
  tap acts as usual (turn, menu), also for fast-tap netting. There is no
  "back". The page's links are loaded with the next-page prerender; a link
  is resolved the first time a tap hits it.
- **Menu**: a top bar (Library · title · Contents) and a bottom sheet
  (Light, text size A−/A+, typeface Literata/Inter, position) over the page. Fixed-layout
  books (PDF, CBZ, XPS) get the bar with Library and, when
  the file has an outline, Contents, plus Light and the position in the sheet. Tap outside to close.
  Drawn in the on-screen keyboard's look (white keys with a 1 px outline and
  rounded corners, the typeface a segmented key with the active half black),
  black and white only since the menu is pushed with DU.
- **Light**: the sheet's first row, `Light 40%` [−] ten-segment bar [+],
  like the launcher's Settings frontlight row (same rules, `kl_fl_*` in the
  launcher's util.c). − / + step by 5 % (37 % moves to 35 % / 40 %). Each
  segment is 10 %; the odd 5 % shows as a half-filled segment. A tap on the
  left half of a segment sets its 5 % value, the right half its 10 % value
  (segment 3: 35 % / 40 %); a tap on the current level takes it one step
  down, so the left half of the first segment at 5 % turns the light off. Each tap applies at once: the reader writes the level
  to kindling-powerd's control file, exactly as Settings does (see below),
  and redraws only that row (DU). The level is read when the menu opens
  (`Light` without a number and an empty bar if no source knows it).
- **Contents**: the book's table of contents, paged, with the current entry
  marked (a black pill; Back is a mid-gray key, the page is pushed GC16).
- **Progress**: a faint gray line (3 px, `KINDLE_GRAY(9)`) in the bottom
  margin, its top 24 px above the bottom edge (the PW2 bezel hides the
  outermost pixels), as long as the position in the book; also on
  fixed-layout pages. No text. The position text
  is always `Chapter 4 · 12%` (chapter from the outline, percentage of the
  book: 0% on the first page, 100% and a full-width mark on the last); once the page counter has finished for the current size and face it
  continues ` · page 50 of 6386`. Fixed-layout books show `Page N of M`.
- **Margins**: 32 px left and right, 40 px top, 56 px bottom (the progress
  mark sits in the bottom margin). They are the only page margins: the user
  CSS zeroes margin and padding on `html` and `body`; the book's own
  indentation of inner blocks (blockquotes, poems) is kept.
- Gutenberg-style blank chapter openings are skipped (up to 2 in a row).
- The next page is prerendered while no input is queued, so a turn is a
  blit plus a refresh.
- **Fast taps**: turn gestures already queued when a turn is handled are
  netted into one page delta (`next, next, prev, next` = 2 pages forward):
  only the final page is rendered and refreshed. A non-turn gesture in the
  queue ends the netting and is handled right after. Blank pages are only
  skipped after the last step: a blank page crossed on the way counts as a
  page, so a burst over a blank chapter opening lands one page short of the
  same taps made one by one (skipping per step would render every page
  crossed). Reaching the book's end during a burst shows its last page, even
  if it is blank.

## Refresh policy

| what | mode |
|---|---|
| page turn (reflowable) | GL16 (`KINDLING_READER_TURN_MODE=reagl` for REAGL); every 6th turn GC16 (`FULL_EVERY` in `settings.conf`, then `KINDLING_READER_FULL_EVERY`) |
| first page, chapter start, jump (contents, in-book link), redraw after wake, any PDF/CBZ page | GC16, full |
| menu open | DU on the bar and the sheet |
| menu close, position text update | GL16 / DU on those rows only |
| light −/+/bar tap | DU on the light row only |
| sleep screen | GC16, full |

A turn's refresh waits for the last update the view submitted while that
may still be running (a page, but also the rows a menu close or a position
text update refreshed): only if it was submitted less than 700 ms ago
(`RD_TURN_WAIT_MS`), via libkindle-eink's `kindle_fb_wait_recent`
(`MXCFB_WAIT_FOR_UPDATE_COMPLETE`, which returns at once for an update that
has already completed). The page is rendered before the wait. Without it a
GL16 partial submitted over a running one (~490 ms) is merged by the EPDC and
the text of both pages overlaps. A turn more than 700 ms after the last
update never waits; menus, contents and jumps never wait themselves (but a
turn right after closing the menu waits for the menu-close update).

GL16 was chosen on the device (docs/DEVICE-FACTS.md, reader spike): it
completes ~40 ms sooner than REAGL with no visible difference.

## Environment

All paths can be overridden, which is how the host tests run the reader.
Variable names shared with the launcher and kindling-powerd have the same
meaning there.

| variable | default | |
|---|---|---|
| `KINDLING_STORAGE` | `/mnt/storage` | user storage root; state goes to `<storage>/kindling/reader` |
| `KINDLING_EVENTS` | `/run/kindling-events` | powerd events FIFO |
| `KINDLING_ACTIVITY` | `/run/kindling-activity` | touched on every gesture |
| `KINDLING_SLEEP_STATE` | `<storage>/kindling/sleep-slogan` | sleep-screen slogan rotation, shared with the launcher (libkindle-eink) |
| `KINDLING_READER_FONTS` | `/usr/share/kindling/fonts/reader` | book and UI fonts (`<Face>-<Style>.ttf`) |
| `KINDLING_READER_STORE_MB` | `24` | MuPDF store budget, 4..128 MB (the helper uses the same) |
| `KINDLING_READER_COVER_MB` | `96` | `--cover` only: cap on the helper's MuPDF memory, 16..1024 MB. A page or cover image that needs more gets no cover (`cover=0`, exit 0) |
| `KINDLING_READER_FULL_EVERY` | `6` | GC16 every N page turns, 1..100; overrides `FULL_EVERY` of `settings.conf` |
| `KINDLING_READER_TURN_MODE` | `gl16` | `gl16` or `reagl` |
| `KINDLING_FRONTLIGHT` | `/tmp/kindling-frontlight` | powerd's frontlight control file: the menu's Light writes `<0..100>\n` here (tmp + rename) |
| `KINDLING_STATUS` | `/tmp/kindling-status` | powerd's status file: the menu reads the light level from `frontlight=` (then the control file, then sysfs) |
| `KINDLING_SYSROOT` | empty | prefix for `/sys/class/backlight/max77696-bl/{brightness,max_brightness}` (last light source) |
| `KINDLING_TOUCH_RANGE` | unset | `minx,maxx,miny,maxy` raw touch range override (calibration aid) |
| `KINDLING_DEBUG` | unset | log events, pages, refreshes and MuPDF warnings (`1`; `0` = off) |
| `KINDLING_READER_PAGINATE_DELAY_MS` | `0` | **test only**: the page-count helper sleeps this long (0..60000) before counting |
| `KINDLING_READER_SLEEP_DUMP` | unset | **test only, mock builds**: the sleep screen is also written to this PGM |
| `TMPDIR` | `/tmp` | `--render` only: where the private state dir is created |
| `KINDLE_TOUCH_DEV`, `KINDLE_FB_DEV`, `KINDLE_TOUCH_SWAP_XY`/`INVERT_X`/`INVERT_Y` | | libkindle-eink (see its header) |

## State files

Everything lives in `<storage>/kindling/reader/` (created if missing) and is
written atomically (tmp + rename). A book's key is the FNV-1a 64 hash of
`"<size>:"` plus its first 64 KiB, in hex: it follows the content, not the
path, so renaming or moving a book keeps its position.

| file | format |
|---|---|
| `settings.conf` | `SIZE=<0..5>`, `FACE=literata\|inter` and `FULL_EVERY=<0..100>` (GC16 every N turns, `0` never; only Settings > Reading in the launcher sets it). Missing or broken: size 2 (36 px), Literata, every 6 turns. Two writers: the reader rewrites the file with the three values it loaded (a size or face change keeps `FULL_EVERY`), the launcher changes one key in place (`kl_conf_file_set`, keeps the rest); the two never run at once |
| `<key>.pos` | `VERSION=1`, `CHAPTER=`, `PAGE=`, `CHFRAC=` (position in the chapter, parts per million), `SIZE=`, `FACE=`, `LAYOUT=`. PAGE is used when size, face and layout version all match; otherwise the reader reopens at CHFRAC |
| `<key>.pages` | `kindling-reader-pages 1`, then one line per layout: `L<layout> <size_px> <face> <w>x<h> <nchapters> <pages per chapter...>`. The newest 12 layouts are kept |

Sizes are 28, 32, 36, 40, 46 and 52 px. `LAYOUT` is bumped whenever the CSS
or the margins change, which invalidates stored page numbers and counts.

**Page counter.** Counting every chapter takes ~24 s for War and Peace on
the device, so after the first page is up and prerendered the reader
fork+execs itself as `--paginate` (nice 19, its own MuPDF context, no
inherited fds, killed with the reader via `PR_SET_PDEATHSIG`). The result
goes to `<key>.pages`; the reader reaps the helper on its 1 s tick and
reloads the cache. A restyle or exit cancels it (SIGTERM, then SIGKILL).

**Sleep cover.** Settings > Display > Sleep screen: Book cover shows a sharp
full-screen cover, saved ahead of time because powerd gives ~1 s before
suspend. Once per opened book, when no page counter is wanted or running any
more, the reader starts `--sleep-cover BOOK <storage>/kindling/covers` the
same way (`rd_helper_start`: same fork/exec hygiene, nice 19, the cover
memory cap) if `<storage>/kindling` exists and `covers/<key>-sleep.pgm` does
not; reaped on the 1 s tick ("sleep-cover: started" / "done" / "failed" in
the debug log), cancelled with the reader like the page counter. The
launcher deletes the file with the book's other cache files.

## Integration with kindling-powerd

- **Events FIFO.** Opened `O_RDWR|O_NONBLOCK` and polled with the
  touchscreen.
  - `suspend` draws the launcher's sleep screen (`kl_sleep_draw` of
    `kindling-launcher/sleepscreen.c`, compiled in: the style of
    `KINDLING_SLEEP_SCREEN` in `<storage>/kindling/settings.conf`, graffiti
    from the shared slogan rotation, the open book's `-sleep.pgm`, or
    blank, plus the owner band in Inter 22 px; GC16) and waits for
    `wake`, or a touch (checked every 30 s).
  - `wake` drops the touches that woke the device, closes the menu and
    redraws the page with GC16.
- **Activity file.** Touched on every gesture, before it is handled, so the
  idle timer keeps working.
- **Frontlight.** The menu's Light uses the launcher's backend
  (`sys_frontlight_get`/`_set` in `kindling-launcher/system.c`, mirrored in
  `light.c`: util.c is shared, system.c is not linked). powerd applies a new
  control file at once (inotify) and reports it as `frontlight=` in the
  status file. The last fallback, sysfs, is converted back along powerd's
  perceptual curve (`kindling-powerd/fl_curve.h`). Neither UI persists the
  level: powerd saves it on storage and restores it after a reboot, the same
  for both.

## On-device checks

- Light: open the menu over a page; `Light N%` matches Settings. Tap + / −
  and a bar segment: the light changes with each tap, only the light row
  flashes (no full-screen flash), the page between bar and sheet is
  untouched. −/+ move 5 %; an odd level shows a half segment; the left half
  of the first segment goes 5 % / 0 %. Close and reopen the menu,
  then open Settings in the launcher: both show the new level. Suspend and
  wake: the level is restored.

## Licence

The sources are MIT, like the rest of Code Kindling. The binary links MuPDF
statically, so `/usr/bin/kindling-reader` as shipped is under the
AGPL-3.0-or-later; MuPDF's sources are the 1.22.0 release tarball
(`package/kindling-mupdf`). Literata and Inter are under the SIL Open Font
License 1.1; the licence texts are installed next to the fonts.
