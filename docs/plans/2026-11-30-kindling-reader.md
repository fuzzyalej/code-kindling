# kindling-reader Implementation Plan

> **2026-12-02:** KOReader was removed from Code Kindling; formats only it opened are in [the backlog](../BACKLOG.md). Kept as history.

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Ship `kindling-reader`, a small C reader on MuPDF that opens EPUB/PDF/CBZ/FB2/XPS from the launcher in place of KOReader: justified Literata, instant page turns, a one-tap menu, and a saved position for every book.

**Architecture:** A separate binary (`/usr/bin/kindling-reader <file>`) started by kindling-launcher the way `koreader.c` starts KOReader. It lays out and renders pages with libmupdf into 8-bit gray buffers, shows them and reads touch through libkindle-eink, owns the powerd events FIFO while it runs, and keeps its state under `<storage>/kindling/reader/`. Exact page counts come from a forked, `nice 19` copy of itself (`--paginate`) and are cached. Everything that does not need MuPDF or the display (style, store, policies, hit testing) is a pure module with host unit tests. MuPDF code lives in `doc.c` only.

**Tech Stack:** C (gnu11, glibc ≤ 2.20 APIs), MuPDF 1.22.0 (Buildroot `package/mupdf`, tuned from br2-external), libkindle-eink, FreeType, Buildroot 2024.02 br2-external packages, POSIX sh + python3 for host tests.

**Spec:** `docs/specs/2026-11-30-kindling-reader-design.md` (parent design: `docs/specs/2026-11-29-kindle-custom-os-design.md`; device facts: `docs/DEVICE-FACTS.md`)

## Global Constraints

- Device: Kindle PW2, i.MX6 SoloLite Cortex-A9 ~1 GHz single core, 256 MB RAM (~33 MB used at idle), 758×1024 8 bpp e-ink, 16 grays, 212 PPI, capacitive touch, power key only.
- Kernel 3.0.35-lab126; code uses glibc ≤ 2.20 APIs only: no `getrandom`, `reallocarray`, `explicit_bzero`, `memfd_create`, `copy_file_range`, `statx`.
- Toolchain: Buildroot glibc with C++ (`configs/kindle_pw2_defconfig`), soft-float EABI; build with `-Wall -Wextra -Werror -std=gnu11` like the other `src/*` programs.
- MuPDF: Buildroot `package/mupdf` 1.22.0 is the starting point; override or patch it from the br2-external tree when Task 1's measurements call for it. Build it without the CJK and Noto fallback fonts unless measuring shows we can afford them; don't install `mutool`/viewer apps.
- Display and touch go through `src/libkindle-eink`; extend it rather than bypass it.
- MuPDF store capped with `fz_new_context(NULL, NULL, store)`: start at **24 MB**; keep at most current + next page rendered.
- Page turn target: **≤ 300 ms** tap-to-glass for the next page of an already laid-out EPUB; never more than one second; a page turn never waits on background work.
- Opening a book returns to the saved position with no whole-book layout.
- Refresh: page turns partial grayscale (GL16 or REAGL, chosen on the device), full **GC16 every 6** page turns (starting value) and on chapter starts and jumps; menu open/close DU/partial on its regions only; image documents (PDF, CBZ, XPS) GC16.
- Settings are two, global: text size (fixed ladder of 6) and typeface (Literata, Inter). Margins, line spacing, hyphenation and justification are fixed.
- State on the user partition: `<storage>/kindling/reader/` (`<storage>` = `$KINDLING_STORAGE`, default `/mnt/storage`); every write is atomic (temp + fsync + rename, `kl_write_file_atomic`).
- No KOReader position import; every book starts at page 1 the first time.
- powerd contract (`src/kindling-powerd/README.md`): touch `$KINDLING_ACTIVITY` on every gesture; open `$KINDLING_EVENTS` `O_RDWR|O_NONBLOCK`; ignore unknown lines; `suspend` → sleep screen, `wake` → GC16 redraw. The power key stays with kindling-powerd.
- No chrome while reading except the faint progress mark; no animations, no scrolling lists, no settings screen.
- Licences: Literata and Inter are OFL-1.1; MuPDF is AGPL-3.0+, so the `kindling-reader` binary is a combined AGPL-3.0+ work (its own sources stay MIT).
- Local `src/*` packages rebuild only on a new `git describe`: commit before every `make kindle-build`.
- Device builds: in the build worktree `~/Code/code-kindling-wt/buildroot` (`git merge --ff-only <implementation branch>` first), `make kindle-build`, then `KINDLE_IP=192.168.1.126 scripts/deploy.sh --no-build --no-reboot` (WiFi) or `KINDLE_IP=192.168.15.244 …` (USB), then `ssh root@$KINDLE_IP /sbin/reboot`. Every device step is done in a human-supervised session.
- Host tests: on this host borrow the build worktree's FreeType and host MuPDF. Shorthands used below: `FT=~/Code/code-kindling-wt/buildroot/output/host`, `MU=~/Code/code-kindling-wt/buildroot/output/host-mupdf` (built by `make -C ~/Code/code-kindling-wt/buildroot host-mupdf`, Task 2), `$FTFLAGS` = `FREETYPE_CFLAGS="-I$FT/include/freetype2" FREETYPE_LIBS="-L$FT/lib -lfreetype" TEST_LD_LIBRARY_PATH=$FT/lib`, `$MUFLAGS` = `MUPDF_CFLAGS="-I$MU/include" MUPDF_LIBS="-L$MU/lib -lmupdf -lmupdf-third -lm"`. Use `gcc`, not the `cc` shell alias.

## Review Focus

1. **Damaged state files** (a `.pos`, `settings.conf` or `.pages` truncated by a power cut, hand-edited, or from an older layout version): the book still opens, at the saved place if the bookmark resolves, else at page 1; settings fall back to defaults. Tests: Task 5 `test_pos_parse_garbage`, `test_settings_garbage_defaults`, `test_pages_other_layout_ignored`; Task 10 loop check "garbage .pos opens at the start".
2. **Storage not writable** (`kindling/reader/` missing and not creatable, read-only remount, full vfat): reading works, saves fail with one log line each, no exit. Tests: Task 5 `test_pos_save_unwritable_dir`; Task 10 loop check "read-only state dir: turns still work".
3. **A page MuPDF can't render** (corrupt image in a CBZ, broken XHTML chapter): that page shows "This page could not be shown." and turning continues. Tests: Task 7 `test_render_broken_page`; Task 8 render shot `brokenpage-02-next`.
4. **Book edges**: next on the last page, prev on the first, an empty chapter, a book without an outline: no-op without a refresh; Contents hidden when there is no outline. Tests: Task 7 `test_walk_edges`, `test_empty_chapter_walk`, `test_toc_none`; Task 9 `test_menu_layout_no_contents`; Task 10 loop check "prev on page 1 submits no refresh".
5. **powerd events while not on the page** (menu or contents open, pagination helper running): the sleep screen shows; on wake the page is redrawn with GC16 and the menu is closed; the helper keeps running. Test: Task 10 loop check "suspend with the menu open → wake redraws the page".

---

## File Structure

```
src/libkindle-eink/
  kindle-sleep.c              NEW  shared "Sleeping" screen (moved from the launcher's ui_draw_sleep)
  include/kindle-eink.h       MOD  kindle_sleep_draw()
src/kindling-launcher/
  ui.c                        MOD  ui_draw_sleep() -> kindle_sleep_draw()
  reader.c / reader.h         NEW  launch kindling-reader, format routing, error text
  main.c                      MOD  open_file(): reader vs KOReader
  util.c / util.h             MOD  KL_FMT_XPS
src/kindling-reader/
  Makefile, README.md         NEW
  main.c                      CLI (<file> | --render DIR <file> | --paginate SIZE FACE <file> | --version), exit codes, SIGTERM
  style.c / style.h           text-size ladder, typefaces, margins, user CSS (pure)
  store.c / store.h           book key, position, settings, pagination cache files (pure + file I/O)
  policy.c / policy.h         tap zones, refresh policy, progress maths and labels (pure)
  fonts.c / fonts.h           reader font paths; UI fonts (Inter + DejaVu for the sleep screen)
  doc.c / doc.h               the only MuPDF user: open, layout, walk, bookmarks, render, outline
  view.c / view.h             page/menu/contents state, page cache (current + next), drawing, refresh calls
  menu.c / menu.h             menu overlay layout, hit testing, drawing
  toc.c / toc.h               paged contents screen: layout, hit testing, drawing
  events.c / events.h         powerd events FIFO + activity file
  paginate.c / paginate.h     background page counter (fork/exec --paginate), cancel, poll
package/mupdf-tuning/         NEW  br2-external overrides of Buildroot's mupdf (fonts, JS, libs-only install)
package/kindling-reader/      NEW  Buildroot package
package/kindling-reader-fonts/ NEW Literata + Inter (OFL) -> /usr/share/kindling/fonts/reader/
tests/reader/
  make-fixtures.py            NEW  deterministic EPUB/PDF/CBZ fixtures
  Makefile                    NEW  unit tests, doc tests, mock binary, loop, render
  test_reader.c               NEW  pure modules
  test_doc.c                  NEW  doc.c against host MuPDF
  test_loop.sh                NEW  event loop through FIFOs
  render.sh                   NEW  --render screens -> PGM/PNG
tests/on-device/reader-spike.c NEW Task 1 measurement program (not in the image)
tests/test-sleep.c            NEW  libkindle-eink sleep screen
Makefile                      MOD  host-mupdf, test-reader
Config.in, configs/kindle_pw2_defconfig  MOD
docs/DEVICE-FACTS.md, docs/BUILD.md, src/kindling-launcher/README.md  MOD
```

---

### Task 1: Device spike — MuPDF 1.22 on the Kindle (GATE)

Throwaway measurement program plus Buildroot's mupdf enabled as is. The numbers decide Task 2 and the defaults of Tasks 6–8. Device steps (5–8) run in a human-supervised session.

**Files:**
- Create: `tests/reader/make-fixtures.py`
- Create: `tests/on-device/reader-spike.c`
- Modify: `configs/kindle_pw2_defconfig` (add `BR2_PACKAGE_MUPDF=y` after `BR2_PACKAGE_KINDLING_KOREADER_COMPAT=y`)
- Modify: `docs/DEVICE-FACTS.md` (new section "kindling-reader spike (MuPDF 1.22)")

**Interfaces:**
- Consumes: Buildroot `package/mupdf` 1.22.0; `libkindle-eink.a` + `kindle-eink.h` in staging.
- Produces: `tests/reader/make-fixtures.py OUTDIR` writing `small.epub`, `long.epub`, `notoc.epub`, `broken.epub`, `doc.pdf`, `comic.cbz`, `big.cbz`, `brokenpage.cbz` (used by Tasks 7–11); a recorded GATE result and these decisions in DEVICE-FACTS: turn refresh mode (GL16 or REAGL), font loading mechanism, justification/hyphenation setting, MuPDF version, Noto kept or dropped.

- [ ] **Step 1: Write the fixture generator**

`python3 -I tests/reader/make-fixtures.py OUTDIR` (stdlib + PIL only, deterministic: fixed word list, no timestamps in zips):
- `small.epub`: EPUB 3, title "Small Test Book", spine of 3 XHTML chapters: `ch1` ("Chapter One", 1 200 words), `ch2` (empty `<body/>`), `ch3` ("Chapter Three", 1 200 words); nav + NCX with 2 entries → ch1, ch3. Words include long hyphenatable ones ("extraordinarily", "incomprehensibility").
- `long.epub`: title "Long Test Book", 40 chapters × 4 000 words, 40 toc entries.
- `notoc.epub`: 2 chapters, no nav, no NCX.
- `broken.epub`: the first 3 000 bytes of `small.epub`.
- `doc.pdf`: hand-written PDF 1.4, 3 Letter pages (612×792 pt) with "Page N" in Helvetica 48 pt, outline entries "First" → page 1 and "Third" → page 3.
- `comic.cbz`: `01.png`–`03.png`, 600×900 gray, a black block with the page number.
- `big.cbz`: one 4000×6000 PNG.
- `brokenpage.cbz`: like `comic.cbz` but `02.png` truncated to 200 bytes.

Run: `python3 -I tests/reader/make-fixtures.py /tmp/rf && ls /tmp/rf && unzip -tq /tmp/rf/small.epub`
Expected: 8 files; `No errors detected`.

- [ ] **Step 2: Write `tests/on-device/reader-spike.c`**

`reader-spike [--show] [--store-mb N] [--size PX] [--font-dir DIR] [--css FILE] [--turns N] [--pgm DIR] BOOK`. Prints one `key=value` per line, times from `CLOCK_MONOTONIC` in ms:
`open_ms` (`fz_open_document`), `layout_ms` (`fz_layout_document(758, 1024, size)`), `chapters`, `first_page_ms` (load + render page {0,0} into a 758×1024 `fz_device_gray` pixmap), `turn_ms_min/median/max` over `--turns` (default 20) `fz_next_page` + render, `refresh_ms_median` (with `--show`: `kindle_fb_blit` + `kindle_fb_refresh` in the mode given by `--mode gl16|reagl|gc16` + `kindle_fb_wait`), `chapter_layout_ms_max` and its chapter (time `fz_count_chapter_pages` for every chapter), `paginate_ms` and `total_pages`, `bookmark_roundtrip` (`fz_make_bookmark` at size, relayout at size+16, `fz_lookup_bookmark` gives the same chapter), `vmhwm_kb` (VmHWM from `/proc/self/status`). `--css` passes the file to `fz_set_user_css`. `--font-dir` installs a `fz_install_load_system_font_funcs` callback that maps family "Literata"/"Inter" (+bold/italic) to `DIR/<Family>-<Style>.ttf` and logs every family MuPDF asks for. `--pgm` writes the first 3 pages as PGM. Fixed-layout docs: fit page to 758×1024.

- [ ] **Step 3: Enable mupdf, build, measure the rootfs delta**

Before the change record `du -sk output/target` in the build worktree. Add `BR2_PACKAGE_MUPDF=y`, commit, merge into the worktree, `make kindle-build`.
Expected: build OK; record `du -sk output/target` (delta = rootfs size added), `ls -l output/target/usr/lib/libmupdf.so*`, `ls output/target/usr/bin | grep -i mu`.

- [ ] **Step 4: Cross-compile the spike**

```sh
BR=~/Code/code-kindling-wt/buildroot/output
$BR/host/bin/arm-buildroot-linux-gnueabi-gcc -O2 -Wall -o /tmp/reader-spike \
  tests/on-device/reader-spike.c -lmupdf -lkindle-eink -lfreetype -lm
```
Expected: an ARM ELF (`file /tmp/reader-spike`).

- [ ] **Step 5 (device, supervised): deploy and copy test material**

Deploy + reboot (Global Constraints). `scp` the spike, the fixtures, a real long novel EPUB (≥ 300 000 words, e.g. a Project Gutenberg EPUB 3 of *War and Peace*) and, if the owner has them, a real PDF and CBZ to `/mnt/storage/kindling/spike/`; also the Literata/Inter static TTFs (from the releases Task 12 pins) into `/mnt/storage/kindling/spike/fonts/`.

- [ ] **Step 6 (device, supervised): measure**

`sv down kindling-launcher`, then for each book run `reader-spike --show --mode gl16` and `--mode reagl` with `--font-dir`, sizes 36 and 52, plus `--css` variants `justify-hyphens.css` (`text-align: justify; hyphens: auto`) and `ragged.css` (`text-align: left`). Look at the panel for each variant. `sv up kindling-launcher` afterwards. Copy the PGMs back.

- [ ] **Step 7: Apply the GATE**

Pass when all hold, for the long novel at size 36:
- G1 open: `open_ms + layout_ms + first_page_ms` ≤ 2 000 ms, and the long novel is within 1 000 ms of `small.epub` (no whole-book layout on open).
- G2 turn: `turn_ms_median + refresh_ms_median` ≤ 300 ms, `max` ≤ 1 000 ms.
- G3 chapter crossing: `chapter_layout_ms_max` ≤ 1 000 ms.
- G4 memory: `vmhwm_kb` ≤ 65 536 with `--store-mb 24`.
- G5 text: Literata loads through the callback (log shows the family; glyphs are Literata by eye), and justified text is either hyphenated or acceptable ragged-right.
- G6 size: the image keeps ≥ 40 MB free (`df` of the mounted rootfs) with the reader's fonts added.

If a check fails, the later tasks change as follows (record which applied):
- G1 or G3 fail, or G5 hyphenation is bad: bump MuPDF. Task 2 adds `package/mupdf-kindling/` (copy of Buildroot's `mupdf` at the newest 1.2x release, its hash, `BR2_PACKAGE_MUPDF` off, `KINDLING_READER_MUPDF = mupdf-kindling` in Task 12), then repeat Steps 3–7 on it.
- G2 fails on render time: try `fz_set_aa_level(ctx, 4)` and `fz_set_text_aa_level` in the spike; failing that, bump as above. Fails on refresh time: try the other turn mode.
- G4 fails: halve the store (12 MB) and re-measure; Task 7's `RD_STORE_MB_DEFAULT` takes the value that passes.
- G6 fails: Task 2 trims fonts further (`-DTOFU_BASE14` is **not** allowed, PDFs need it; drop `TOFU_SIL`-guarded fonts if the callback replaces them).
- Font callback not consulted by the EPUB engine: Task 7 loads the faces through `@font-face` rules with absolute file paths in the user CSS instead; if neither works, stop and ask the owner.

- [ ] **Step 8: Record and commit**

Add a section to `docs/DEVICE-FACTS.md`: a table of every number above per book and mode, the GATE verdict line per check, and the decisions (turn mode, justify/hyphenate or ragged, font mechanism, MuPDF version, store MB, Noto kept or dropped, size added).

```bash
git add tests/reader/make-fixtures.py tests/on-device/reader-spike.c configs/kindle_pw2_defconfig docs/DEVICE-FACTS.md
git commit -m "reader spike: MuPDF 1.22 measured on the PW2 (GATE)"
```

---

### Task 2: MuPDF tuning in br2-external + host MuPDF for tests

**Files:**
- Create: `package/mupdf-tuning/xcflags.mk`, `package/mupdf-tuning/mupdf-tuning.mk`
- Modify: `Makefile` (targets `host-mupdf`, `test-reader`; `test` depends on `test-reader`)
- Modify: `docs/BUILD.md` (host-mupdf and `make test-reader` in "1. Build and test")

**Interfaces:**
- Consumes: Task 1 decisions (Noto kept or dropped; MuPDF version).
- Produces: `KINDLING_MUPDF_XCFLAGS` (make variable); target `libmupdf.so*` only on the image; `$(OUTPUT_DIR)/host-mupdf/{include,lib/libmupdf.a,lib/libmupdf-third.a}` and the variables `HOST_MUPDF_CFLAGS` / `HOST_MUPDF_LIBS` in the top Makefile, consumed by Tasks 7–11 as `MUPDF_CFLAGS` / `MUPDF_LIBS`.

- [ ] **Step 1: Check the macro names in the source**

Run: `make -C ~/Code/code-kindling-wt/buildroot mupdf-extract` (or the worktree's `BR_MAKE`), then `grep -n "TOFU_CJK\|ifndef TOFU\b\|FZ_ENABLE_JS" output/build/mupdf-*/source/fitz/noto.c output/build/mupdf-*/include/mupdf/fitz/config.h`
Expected: all three names present. If not, use the names this version has and note them in `xcflags.mk`.

- [ ] **Step 2: Write `package/mupdf-tuning/xcflags.mk`**

```make
# Shared by mupdf-tuning.mk (target) and the top Makefile (host-mupdf).
KINDLING_MUPDF_XCFLAGS = -DTOFU -DTOFU_CJK -DFZ_ENABLE_JS=0
```
(`-DTOFU` only if Task 1 decided to drop Noto.)

- [ ] **Step 3: Write `package/mupdf-tuning/mupdf-tuning.mk`**

Guarded by `ifeq ($(BR2_PACKAGE_MUPDF),y)`; included after Buildroot's `mupdf.mk`, and the commands are expanded lazily, so plain reassignment works:
- `MUPDF_MAKE_ENV` = Buildroot's value with `XCFLAGS="$(TARGET_CFLAGS) $(KINDLING_MUPDF_XCFLAGS)"`.
- `MUPDF_BUILD_CMDS` runs the `libs` target instead of `all` (no `mutool`/`muraster`).
- `MUPDF_INSTALL_TARGET_CMDS` installs only `build/*/libmupdf.so*` into `$(TARGET_DIR)/usr/lib` (keep symlinks: `cp -a`).
No `Config.in` (no option): the file is a pure override.

- [ ] **Step 4: Build and verify the image**

Commit, merge into the worktree, `make mupdf-dirclean kindle-build`.
Run: `ls output/target/usr/bin | grep -c -i 'mutool\|muraster'; du -sk output/target/usr/lib/libmupdf.so*; nm -D output/target/usr/lib/libmupdf.so* | grep -c fz_open_document`
Expected: `0`; size smaller than Task 1's (record both); `1`.

- [ ] **Step 5: Add `host-mupdf` to the top Makefile**

`$(OUTPUT_DIR)/host-mupdf/lib/libmupdf.a`: `$(BR_MAKE) O=$(OUTPUT_DIR) mupdf-source host-lzip`, extract `$(BUILDROOT_DIR)/dl/mupdf/mupdf-$(MUPDF_HOST_VERSION)-source.tar.lz` (with `$(OUTPUT_DIR)/host/bin/lzip -dc | tar x`) into `$(OUTPUT_DIR)/host-mupdf-src`, then `make -C … build=release HAVE_X11=no HAVE_GLUT=no USE_SYSTEM_LIBS=no XCFLAGS="$(KINDLING_MUPDF_XCFLAGS)" libs` and `install-libs prefix=$(OUTPUT_DIR)/host-mupdf`. `MUPDF_HOST_VERSION = 1.22.0` (or the bumped version). `HOST_MUPDF_CFLAGS = -I$(OUTPUT_DIR)/host-mupdf/include`, `HOST_MUPDF_LIBS = -L$(OUTPUT_DIR)/host-mupdf/lib -lmupdf -lmupdf-third -lm`. Include `package/mupdf-tuning/xcflags.mk`.

- [ ] **Step 6: Add `test-reader`**

`test-reader: $(TEST_FT_DEP) $(OUTPUT_DIR)/host-mupdf/lib/libmupdf.a` → `$(TEST_ENV) $(MAKE) -C $(TOPDIR)/src/kindling-reader test $(TEST_FT) MUPDF_CFLAGS="$(HOST_MUPDF_CFLAGS)" MUPDF_LIBS="$(HOST_MUPDF_LIBS)"`. Until Task 4 creates the reader Makefile, leave `test-reader` out of `test`'s prerequisites (Task 4 adds it).

Run: `make host-mupdf && ls output/host-mupdf/lib`
Expected: `libmupdf.a libmupdf-third.a`.

- [ ] **Step 7: Commit**

```bash
git add package/mupdf-tuning Makefile docs/BUILD.md
git commit -m "mupdf: trimmed fonts, no JS, libs-only install; host-mupdf for tests"
```

---

### Task 3: Shared sleep screen in libkindle-eink

**Files:**
- Create: `src/libkindle-eink/kindle-sleep.c`, `tests/test-sleep.c`
- Modify: `src/libkindle-eink/include/kindle-eink.h`, `src/libkindle-eink/Makefile` (`SRCS += kindle-sleep.c`), `tests/Makefile` (`test-sleep`), `src/kindling-launcher/ui.c:302-314`

**Interfaces:**
- Consumes: `kindle_fb_*`, `kindle_font_measure`, `kindle_fb_text`.
- Produces: `void kindle_sleep_draw(kindle_fb_t *fb, kindle_font_t *title, kindle_font_t *body, kindle_font_t *small);` — draws the "Sleeping" screen into fb (no refresh; the caller refreshes GC16). The launcher passes its 30/24/19 px DejaVu fonts; the reader (Task 10) loads the same.

- [ ] **Step 1: Record the launcher's current sleep screen**

Run: `make -C src/kindling-launcher render $FTFLAGS && md5sum tests/launcher/out/*sleep*.pgm > /tmp/sleep.md5`
Expected: one line.

- [ ] **Step 2: Write `tests/test-sleep.c`**

`test_sleep_box`: 758×1024 mem fb, DejaVu at 30/24/19 (`TEST_FONT`), `kindle_sleep_draw` → pixel (80, 372) and (677, 372) are `KINDLE_BLACK` (box `{80, h/2-140, w-160, 280}`, 4 px outline), (40, 40) is `KINDLE_WHITE`, some pixel in rows 422–482 between x 80..678 is black ("Sleeping"). `test_sleep_null_fonts`: NULL fonts draw the box only, no crash. Run: `make -C tests test` → FAIL (undefined `kindle_sleep_draw`).

- [ ] **Step 3: Move the drawing**

Implement `kindle_sleep_draw` in `kindle-sleep.c` with exactly `ui_draw_sleep`'s geometry and grays, including `ui_text_in`'s centring maths for a single line with pad 16 (copy it as a static helper). `ui_draw_sleep(ui)` becomes `kindle_sleep_draw(ui->fb, ui->font_l, ui->font_m, ui->font_s); ui_full_refresh(ui);`.

- [ ] **Step 4: Verify**

Run: `make -C tests test $FTFLAGS && make -C src/kindling-launcher render $FTFLAGS && md5sum -c /tmp/sleep.md5 && make test-launcher $FTFLAGS`
Expected: all pass; the sleep PGM is byte-identical.

- [ ] **Step 5: Commit**

```bash
git add src/libkindle-eink tests/test-sleep.c tests/Makefile src/kindling-launcher/ui.c
git commit -m "libkindle-eink: shared sleep screen (kindle_sleep_draw)"
```

---

### Task 4: kindling-reader skeleton + style

**Files:**
- Create: `src/kindling-reader/Makefile`, `src/kindling-reader/main.c`, `src/kindling-reader/style.c`, `src/kindling-reader/style.h`
- Create: `tests/reader/Makefile`, `tests/reader/test_reader.c`
- Modify: `Makefile` (`test: … test-reader`)

**Interfaces:**
- Consumes: `../kindling-launcher/util.c` (`kl_strlcpy`, `kl_snprintf`, `kl_conf_get`, `kl_write_file_atomic`, `kl_read_file`) compiled into the reader; `../libkindle-eink` sub-make like the launcher's Makefile.
- Produces (`style.h`):
  ```c
  #define RD_SIZE_COUNT 6
  #define RD_SIZE_DEFAULT 2
  extern const int rd_size_px[RD_SIZE_COUNT];     /* {28, 32, 36, 40, 46, 52} */
  typedef enum { RD_FACE_LITERATA = 0, RD_FACE_INTER, RD_FACE_COUNT } rd_face_t;
  #define RD_LAYOUT_VERSION 1        /* bump whenever CSS or margins change */
  #define RD_MARGIN_X 56
  #define RD_MARGIN_TOP 64
  #define RD_MARGIN_BOTTOM 80
  const char *rd_face_name(rd_face_t f);           /* "Literata", "Inter" */
  const char *rd_face_key(rd_face_t f);            /* "literata", "inter" */
  int rd_face_from_key(const char *s, rd_face_t *out); /* 0 / -1 */
  int rd_size_clamp(int idx);                      /* into [0, RD_SIZE_COUNT-1] */
  int rd_user_css(rd_face_t face, int justify, char *buf, size_t n); /* 0 / -1 too small */
  ```
  Makefile targets `all`, `test`, `sanitize`, `render`, `install` (→ `/usr/bin/kindling-reader`), variables `MUPDF_CFLAGS ?=`, `MUPDF_LIBS ?= -lmupdf`, `test` = `$(MAKE) -C ../../tests/reader test loop` (as the launcher's), `KINDLING_VERSION` from `git describe` like the launcher.

- [ ] **Step 1: Write failing tests in `tests/reader/test_reader.c`**

Using `tests/test-harness.h`:
- `test_size_ladder`: `rd_size_px[RD_SIZE_DEFAULT] == 36`, strictly increasing, `rd_size_clamp(-1) == 0`, `rd_size_clamp(9) == 5`.
- `test_faces`: `rd_face_name(RD_FACE_INTER)` is `"Inter"`; `rd_face_from_key("literata", &f) == 0 && f == RD_FACE_LITERATA`; `rd_face_from_key("Comic", &f) == -1`.
- `test_user_css`: for `(RD_FACE_INTER, 1)` the CSS contains `font-family: "Inter" !important`, `text-align: justify`, `hyphens: auto`, `@page { margin: 64px 56px 80px 56px }`; for `justify = 0` it contains `text-align: left` and no `hyphens: auto`; a 16-byte buffer returns -1.

Run: `make -C tests/reader test` → FAIL (no `style.h`).

- [ ] **Step 2: Implement `style.c`**

The CSS (exact text; `%s` is the face name, `ALIGN` is `justify` + `hyphens: auto;` or `left`):
```css
@page { margin: 64px 56px 80px 56px }
body, p, div, span, li, blockquote, dd, dt, td { font-family: "%s" !important; font-size: 1em !important; }
body { line-height: 1.4 !important; margin: 0 !important; }
p { text-align: ALIGN; margin: 0 !important; text-indent: 1.3em; }
h1, h2, h3, h4 { font-family: "%s" !important; text-align: center; hyphens: none; }
```
Font size is not in the CSS: it is the `em` given to `fz_layout_document` (Task 7).

- [ ] **Step 3: Skeleton `main.c` + Makefiles**

`main.c`: `--version` prints `kindling-reader <KINDLING_VERSION>` and exits 0; anything else prints usage and exits 1 (`RD_EXIT_USAGE`). `tests/reader/Makefile` mirrors `tests/launcher/Makefile`: `test_reader` built from the pure modules (`style.c` now, more later) + `util.c`; `test`, `sanitize`, `clean`.

- [ ] **Step 4: Verify**

Run: `make -C tests/reader test && make -C src/kindling-reader $FTFLAGS MUPDF_LIBS= && ./src/kindling-reader/kindling-reader --version`
Expected: `ALL READER TESTS PASSED`, version line.

- [ ] **Step 5: Commit**

```bash
git add src/kindling-reader tests/reader/Makefile tests/reader/test_reader.c Makefile
git commit -m "kindling-reader: skeleton, text-size ladder, typefaces, user CSS"
```

---

### Task 5: State store — book key, position, settings, pagination cache

**Files:**
- Create: `src/kindling-reader/store.c`, `src/kindling-reader/store.h`
- Modify: `tests/reader/test_reader.c`, `tests/reader/Makefile`

**Interfaces:**
- Consumes: `rd_face_t`, `rd_face_key`, `rd_face_from_key`, `rd_size_clamp`, `RD_LAYOUT_VERSION`; `kl_conf_get`, `kl_write_file_atomic`, `kl_read_file`.
- Produces (`store.h`):
  ```c
  typedef struct { char hex[17]; } rd_key_t;
  uint64_t rd_fnv1a64(uint64_t h, const void *p, size_t n);  /* h0 = 0xcbf29ce484222325 */
  int rd_book_key(const char *path, rd_key_t *out);  /* FNV-1a 64 of "<size>:" + first 65536 bytes; 0 / -1 */
  int rd_state_dir(char *buf, size_t n);             /* "$KINDLING_STORAGE/kindling/reader" */
  int rd_state_mkdir(void);                          /* mkdir -p; 0 / -1 */
  typedef struct { int64_t bookmark; int chapter, page, size_idx; rd_face_t face; int layout; } rd_pos_t;
  int rd_pos_format(const rd_pos_t *p, char *buf, size_t n);
  int rd_pos_parse(const char *text, rd_pos_t *p);   /* 0 / -1: missing or invalid key */
  int rd_pos_load(const rd_key_t *k, rd_pos_t *p);   /* <dir>/<hex>.pos */
  int rd_pos_save(const rd_key_t *k, const rd_pos_t *p);
  typedef struct { int size_idx; rd_face_t face; } rd_settings_t;
  void rd_settings_load(rd_settings_t *s);           /* <dir>/settings.conf; defaults on any error */
  int rd_settings_save(const rd_settings_t *s);
  typedef struct { int layout, size_px; rd_face_t face; int w, h, nchapters; int *pages; int total; } rd_pages_t;
  int rd_pages_find(const char *text, int layout, int size_px, rd_face_t face, int w, int h, rd_pages_t *out);
  int rd_pages_put(const char *text, const rd_pages_t *e, char *out, size_t n); /* replace same key, keep ≤ 12 */
  int rd_pages_load(const rd_key_t *k, int layout, int size_px, rd_face_t face, int w, int h, rd_pages_t *out);
  int rd_pages_save(const rd_key_t *k, const rd_pages_t *e);  /* <dir>/<hex>.pages */
  void rd_pages_free(rd_pages_t *p);
  ```
  File formats. `.pos`: `VERSION=1`, `BOOKMARK=<int64>`, `CHAPTER=`, `PAGE=`, `SIZE=<idx>`, `FACE=<key>`, `LAYOUT=`. `settings.conf`: `SIZE=<idx>`, `FACE=<key>`. `.pages`: first line `kindling-reader-pages 1`, then one line per entry `L<layout> <size_px> <face> <w>x<h> <nchapters> <p0> <p1> …`.

The key hashes content, not the path: it survives a rename or a copy, and two different files with the same first 64 KiB and size collide (accepted).

- [ ] **Step 1: Write failing tests**

- `test_fnv1a64`: `rd_fnv1a64(0xcbf29ce484222325, "a", 1) == 0xaf63dc4c8601ec8cULL`.
- `test_book_key`: two files with equal content and different names → equal keys; one byte changed in the first 64 KiB → different; a 100 KiB file and a copy with a different byte at offset 80 000 → equal (documented limit); missing file → -1; `hex` is 16 lowercase hex chars.
- `test_pos_roundtrip`: format then parse gives the same struct (bookmark `-5` and `1LL<<40` included).
- `test_pos_parse_garbage`: `""`, `"BOOKMARK=x"`, `"VERSION=2\n…"`, `CHAPTER=-1`, a file cut mid-line → -1.
- `test_pos_save_load`: with `KINDLING_STORAGE` = temp dir, `rd_state_mkdir` creates `kindling/reader`, save then load equals; no `.tmp` left.
- `test_pos_save_unwritable_dir`: `KINDLING_STORAGE` = a dir with mode 0555 (skip when euid 0) → `rd_state_mkdir` -1, `rd_pos_save` -1, no crash.
- `test_settings_defaults`: no file → `{RD_SIZE_DEFAULT, RD_FACE_LITERATA}`; save `{4, INTER}` then load equals.
- `test_settings_garbage_defaults`: `SIZE=99` → clamped 5; `FACE=comic` → Literata; binary junk → defaults.
- `test_pages_put_find`: put entries for sizes 36 and 40 → both found with their arrays and `total` = sum; putting 36 again replaces it (2 entries); putting 14 distinct entries keeps the 12 newest.
- `test_pages_other_layout_ignored`: entry with `L0` or other `w x h` → `rd_pages_find` returns -1; a line with fewer page numbers than `nchapters` → -1.

Run: `make -C tests/reader test` → FAIL.

- [ ] **Step 2: Implement `store.c`**

All writes through `kl_write_file_atomic`. Parsing by `kl_conf_get` + `strtoll`/`strtol` with end-pointer checks.

- [ ] **Step 3: Verify**

Run: `make -C tests/reader test sanitize`
Expected: pass, no sanitizer reports.

- [ ] **Step 4: Commit**

```bash
git add src/kindling-reader/store.[ch] tests/reader
git commit -m "kindling-reader: book key, position, settings and page-count cache files"
```

---

### Task 6: Pure policies — tap zones, refresh policy, progress

**Files:**
- Create: `src/kindling-reader/policy.c`, `src/kindling-reader/policy.h`
- Modify: `tests/reader/test_reader.c`, `tests/reader/Makefile`

**Interfaces:**
- Consumes: `kindle_event_t`, `kindle_refresh_mode_t` (`kindle-eink.h`); `rd_pages_t`.
- Produces (`policy.h`):
  ```c
  typedef enum { RD_ACT_NONE = 0, RD_ACT_PREV, RD_ACT_NEXT, RD_ACT_MENU } rd_action_t;
  rd_action_t rd_page_action(const kindle_event_t *ev, int w, int h);

  typedef enum { RD_SHOW_TURN, RD_SHOW_CHAPTER_START, RD_SHOW_JUMP, RD_SHOW_REDRAW } rd_show_t;
  typedef struct { int since_full, full_every; kindle_refresh_mode_t turn_mode; } rd_refresh_t;
  #define RD_FULL_EVERY_DEFAULT 6
  #define RD_TURN_MODE_DEFAULT KINDLE_REFRESH_GL16   /* or REAGL: Task 1's decision */
  void rd_refresh_init(rd_refresh_t *r);             /* defaults, then $KINDLING_READER_FULL_EVERY (1..100), $KINDLING_READER_TURN_MODE (gl16|reagl) */
  kindle_refresh_mode_t rd_refresh_pick(rd_refresh_t *r, rd_show_t why, int reflowable);

  double rd_progress_estimate(int chapter, int nchapters, int page, int chapter_pages); /* [0,1] */
  double rd_progress_exact(const rd_pages_t *pg, int chapter, int page);              /* [0,1] */
  int rd_progress_page_no(const rd_pages_t *pg, int chapter, int page);              /* 1-based */
  void rd_progress_label(char *buf, size_t n, int chapter_no, double frac, int page_no, int total);
  void rd_progress_fixed_label(char *buf, size_t n, int page_no, int total);
  int rd_progress_mark_len(double frac, int width);
  #define RD_MARK_H 2
  #define RD_MARK_GRAY KINDLE_GRAY(11)
  ```

Tap zones on 758×1024: left third `x < w/3` (x < 252) → PREV; centre cell `w/3 ≤ x < 2w/3 && h/3 ≤ y < 2h/3` (252 ≤ x < 505, 341 ≤ y < 682) → MENU; everything else → NEXT. Swipe LEFT → NEXT, RIGHT → PREV, UP/DOWN and long press → NONE.

Refresh: not reflowable → GC16 (counter reset). JUMP, CHAPTER_START, REDRAW → GC16 (reset). TURN → `since_full + 1`; when it reaches `full_every` → GC16 and reset, else `turn_mode`.

Progress: estimate = `(chapter + page / chapter_pages) / nchapters` (0 when `nchapters ≤ 0`, page term 0 when `chapter_pages ≤ 0`); exact = `(pages before chapter + page) / total`. Labels: `"Chapter %d · %d %%"` with `floor(frac*100)` clamped to 0..100 when `total ≤ 0`, else `"Chapter %d · page %d of %d"`; fixed layout `"Page %d of %d"`. Mark length `lround(frac * width)` clamped to `[0, width]`.

- [ ] **Step 1: Write failing tests**

- `test_tap_zones`: (100,500) PREV; (251,500) PREV; (252,500) MENU; (379,512) MENU; (504,681) MENU; (505,512) NEXT; (379,100) NEXT; (379,900) NEXT; (700,100) NEXT.
- `test_swipes`: LEFT NEXT, RIGHT PREV, UP NONE, long press NONE.
- `test_refresh_every_6`: init with defaults; 12 TURNs on reflowable → modes `T,T,T,T,T,GC16,T,T,T,T,T,GC16` (T = `RD_TURN_MODE_DEFAULT`).
- `test_refresh_resets`: 3 TURNs, CHAPTER_START → GC16, then 5 TURNs T and the 6th GC16; JUMP and REDRAW → GC16; non-reflowable TURN → GC16 every time.
- `test_refresh_env`: `KINDLING_READER_FULL_EVERY=2` → `T,GC16`; `KINDLING_READER_TURN_MODE=reagl` → `KINDLE_REFRESH_REAGL`; `=bogus` and `FULL_EVERY=0` → defaults.
- `test_progress`: estimate(0,10,0,5) == 0; estimate(4,10,2,4) == 0.45; estimate(9,10,4,5) < 1; exact with pages {10,20,10} at (1,5) == 15/40.0; page_no same → 16.
- `test_progress_labels`: (1, 0.047, 0, 0) → `"Chapter 1 · 4 %"`; (3, 0.5, 57, 412) → `"Chapter 3 · page 57 of 412"`; fixed (12, 240) → `"Page 12 of 240"`; frac 1.7 → `"… 100 %"`.
- `test_mark_len`: (0.5, 758) == 379; (-1, 758) == 0; (2, 758) == 758.

Run → FAIL.

- [ ] **Step 2: Implement `policy.c`**

- [ ] **Step 3: Verify**: `make -C tests/reader test sanitize` → pass.

- [ ] **Step 4: Commit**

```bash
git add src/kindling-reader/policy.[ch] tests/reader
git commit -m "kindling-reader: tap zones, refresh policy, progress"
```

---

### Task 7: Document layer over MuPDF

**Files:**
- Create: `src/kindling-reader/doc.c`, `doc.h`, `fonts.c`, `fonts.h`, `tests/reader/test_doc.c`
- Modify: `tests/reader/Makefile` (`test_doc` linked with `$(MUPDF_CFLAGS)`/`$(MUPDF_LIBS)`; fixtures built into `$(BUILD)/fixtures` by `make-fixtures.py`; `READER_FIXTURES` and `KINDLING_READER_FONTS` passed to the test)

**Interfaces:**
- Consumes: `rd_face_t`, `rd_user_css`, `rd_size_px`, `RD_MARGIN_*`; Task 1's font mechanism, justify decision, store size.
- Produces (`fonts.h`):
  ```c
  const char *rd_fonts_dir(void);  /* $KINDLING_READER_FONTS or /usr/share/kindling/fonts/reader */
  int rd_font_path(rd_face_t f, int bold, int italic, char *buf, size_t n); /* "<dir>/Literata-BoldItalic.ttf"; styles Regular|Bold|Italic|BoldItalic */
  ```
  (`doc.h`):
  ```c
  typedef struct rd_doc rd_doc_t;
  typedef struct { int chapter, page; } rd_loc_t;
  typedef struct { char *title; int depth; rd_loc_t loc; } rd_toc_entry_t;
  typedef struct { rd_toc_entry_t *v; int n; } rd_toc_t;
  #define RD_TOC_MAX_DEPTH 1                   /* depth 0 and 1 are listed */
  #define RD_STORE_MB_DEFAULT 24               /* Task 1 may lower it */
  #define RD_JUSTIFY 1                         /* Task 1: 0 = ragged-right */
  size_t rd_doc_store_bytes(void);             /* $KINDLING_READER_STORE_MB (4..128) else default, in bytes */
  rd_doc_t *rd_doc_open(const char *path, char *err, size_t errn);  /* NULL + message on failure */
  void rd_doc_close(rd_doc_t *d);
  int rd_doc_reflowable(const rd_doc_t *d);
  int rd_doc_layout(rd_doc_t *d, int w, int h, int size_px, rd_face_t face); /* 0 / -1; fixed layout: no-op */
  int rd_doc_chapters(rd_doc_t *d);
  int rd_doc_chapter_pages(rd_doc_t *d, int chapter);   /* -1 on error */
  int rd_doc_next(rd_doc_t *d, rd_loc_t cur, rd_loc_t *out); /* 0 moved, 1 at end (out = cur) */
  int rd_doc_prev(rd_doc_t *d, rd_loc_t cur, rd_loc_t *out); /* 0 moved, 1 at start */
  int rd_doc_valid(rd_doc_t *d, rd_loc_t loc);
  int64_t rd_doc_bookmark(rd_doc_t *d, rd_loc_t loc);
  int rd_doc_lookup(rd_doc_t *d, int64_t mark, rd_loc_t *out); /* 0 / -1 */
  int rd_doc_render(rd_doc_t *d, rd_loc_t loc, uint8_t *gray, int w, int h); /* 0 / -1; buffer white-filled first */
  void rd_doc_title(rd_doc_t *d, const char *path, char *buf, size_t n); /* info:Title, else file name without extension */
  int rd_doc_toc(rd_doc_t *d, rd_toc_t *out);  /* flattened outline, resolved locations; n = 0 when none */
  void rd_toc_free(rd_toc_t *t);
  int rd_doc_count_all(rd_doc_t *d, int *pages, int max); /* per-chapter counts; returns nchapters or -1 */
  ```

`rd_doc_layout` sets the user CSS (`rd_user_css(face, RD_JUSTIFY)`), installs the font callback (or the `@font-face` variant from Task 1) once per context, and calls `fz_layout_document(ctx, doc, w, h, size_px)` so 1 CSS px = 1 screen pixel. A size or face change goes through `rd_doc_close` + `rd_doc_open` + `rd_doc_layout` (always correct with MuPDF's per-chapter caches; costs one open, measured in Task 1). Reflowable pages render 1:1; fixed-layout pages are scaled by `min(w/pw, h/ph)` and centred. Every MuPDF call is inside `fz_try`; errors log `fz_caught_message` and return -1. One `fz_context` per `rd_doc_t`.

- [ ] **Step 1: Write failing tests (`test_doc.c`)**

Fixtures from `READER_FIXTURES`; fonts dir = a temp dir with `tests/fonts/DejaVuSans.ttf` symlinked as each `Literata-*.ttf`/`Inter-*.ttf` (stand-ins).
- `test_open_small_epub`: open OK, reflowable 1, `rd_doc_layout(d, 758, 1024, 36, RD_FACE_LITERATA) == 0`, chapters 3, `rd_doc_chapter_pages(d, 0) >= 2`.
- `test_title`: small → `"Small Test Book"`; a renamed copy of `notoc.epub` without metadata title → its file name stem.
- `test_toc_small`: n 2, `v[0].title` `"Chapter One"`, `v[0].loc.chapter == 0`, `v[1].loc.chapter == 2`.
- `test_toc_none`: `notoc.epub` → n 0.
- `test_walk_edges`: from {0,0} `rd_doc_next` until it returns 1: steps == total pages − 1, chapters non-decreasing; then next again returns 1 with `out` equal to cur; `rd_doc_prev` at {0,0} returns 1.
- `test_empty_chapter_walk`: the walk of `small.epub` reaches chapter 2 and never yields an invalid location (`rd_doc_valid` 1 at each step).
- `test_bookmark_relayout`: at size 36 go to chapter 2, page 1; mark; close, reopen at size 52; lookup → `chapter == 2`.
- `test_render_epub_ink`: render {0,0} into 758×1024 → ≥ 1 000 pixels < 128; every pixel with x < 40 is 255.
- `test_render_pdf_fitted`: `doc.pdf` reflowable 0, chapters 1, pages 3; page 0 rendered: row 10 all 255 (fitted height 981 → 21 px band), some ink in rows 21..1002.
- `test_open_broken`: `broken.epub` → NULL, `err[0] != 0`; a missing path → NULL.
- `test_cbz_big`: `big.cbz` page 0 renders 0 with ink.
- `test_render_broken_page`: `brokenpage.cbz` page 1 → -1, pages 0 and 2 → 0.
- `test_store_env`: `KINDLING_READER_STORE_MB=8` → `8u << 20`; `=1` and `=abc` → `RD_STORE_MB_DEFAULT << 20`.

Run: `make -C tests/reader test $FTFLAGS $MUFLAGS` → FAIL.

- [ ] **Step 2: Implement `fonts.c` (paths) and `doc.c`**

- [ ] **Step 3: Verify**

Run: `make -C tests/reader test sanitize $FTFLAGS $MUFLAGS`
Expected: pass; ASan clean (`detect_leaks=1`).

- [ ] **Step 4: Commit**

```bash
git add src/kindling-reader/doc.[ch] src/kindling-reader/fonts.[ch] tests/reader
git commit -m "kindling-reader: MuPDF document layer (layout, walk, bookmarks, render, outline)"
```

---

### Task 8: Page view + `--render` mode

**Files:**
- Create: `src/kindling-reader/view.c`, `view.h`, `tests/reader/render.sh`
- Modify: `src/kindling-reader/main.c`, `src/kindling-reader/fonts.[ch]`, `tests/reader/Makefile` (`reader-mock` with `-DKINDLE_FB_MOCK` + libkindle-eink sources, target `render`)

**Interfaces:**
- Consumes: Tasks 4–7; `kindle_fb_blit`, `kindle_fb_refresh_ex`, `kindle_fb_hline`, `kindle_fb_text_clip`.
- Produces (`fonts.h`):
  ```c
  typedef struct { kindle_font_t *ui, *ui_small, *sleep_l, *sleep_m, *sleep_s; } rd_ui_fonts_t;
  int rd_ui_fonts_load(rd_ui_fonts_t *f);  /* Inter-Regular 26 / 22 px from rd_fonts_dir(); DejaVu 30/24/19 from $KINDLING_FONT
                                              (same candidates as the launcher); 0 / -1 if the UI font is missing */
  void rd_ui_fonts_free(rd_ui_fonts_t *f);
  ```
  (`view.h`):
  ```c
  typedef enum { RD_MODE_PAGE = 0, RD_MODE_MENU, RD_MODE_TOC } rd_mode_t;
  typedef enum { RD_VIEW_CONTINUE = 0, RD_VIEW_EXIT } rd_view_result_t;
  typedef struct { rd_loc_t loc; int valid; uint8_t *px; } rd_slot_t;
  typedef struct rd_view {
      kindle_fb_t *fb; rd_ui_fonts_t fonts; rd_doc_t *doc; const char *path; rd_key_t key;
      rd_settings_t set; rd_refresh_t refresh; rd_loc_t loc; rd_slot_t cur, next;
      rd_pages_t pages; int have_pages; rd_toc_t toc; char title[256];
      rd_mode_t mode; int toc_page; int render_only; pid_t helper; /* Task 11 */
  } rd_view_t;
  int rd_view_open(rd_view_t *v, kindle_fb_t *fb, const char *path, char *err, size_t n); /* settings, layout, restore position, show (GC16) */
  void rd_view_turn(rd_view_t *v, int dir);        /* +1 / -1; no-op at the edges */
  void rd_view_jump(rd_view_t *v, rd_loc_t loc);
  void rd_view_show(rd_view_t *v, rd_show_t why); /* draw current screen, pick refresh, save position */
  void rd_view_idle(rd_view_t *v);                 /* prerender next into v->next */
  void rd_view_close(rd_view_t *v);                /* save position, free */
  double rd_view_progress(const rd_view_t *v);
  ```
  Debug log (`KINDLING_DEBUG=1`, stdout): `page: C/P`, `refresh: <MODE> full=<0|1>`, `open at C/P`, `save failed: <reason>`. Tasks 10, 11 and 13 grep these lines.

Behaviour fixed here:
- `rd_view_show` blits `cur` (rendering it if the slot doesn't match `loc`), draws the progress mark (`RD_MARK_H` px at `y = h - 4`, length `rd_progress_mark_len`, `RD_MARK_GRAY`), refreshes the whole screen in the mode from `rd_refresh_pick` (`full = 1` for GC16), **then** saves the position (the fsync overlaps the panel update).
- Turn: `rd_doc_next`/`prev`; at an edge return without drawing or refreshing. `why` = `RD_SHOW_CHAPTER_START` when the chapter changed and page is 0, else `RD_SHOW_TURN`. If `next` holds the target, swap slots (no render).
- Render failure: white page with "This page could not be shown." centred in `ui` font, gray `KINDLE_GRAY(4)`.
- Restore order: `.pos` bookmark → `rd_doc_lookup`; else `CHAPTER`/`PAGE` if `rd_doc_valid`; else {0,0}. Log `open at C/P`.
- `--render DIR <file>`: mem fb 758×1024 (`render_only`: refreshes are recorded, nothing waits) writes `DIR/<prefix>-NN-name.pgm` where prefix is the file stem. Shots (this task): `01-first`, `02-next`, `03-last` (walk to end); Tasks 9/10 add more. PGM writer like the launcher's `write_pgm`.

- [ ] **Step 1: Write `tests/reader/render.sh`**

`render.sh <reader binary> <outdir>`: builds fixtures, fonts dir (real fonts if `$KINDLING_READER_FONTS` is set, else DejaVu stand-ins), temp `KINDLING_STORAGE`; runs `--render` for `small.epub`, `doc.pdf`, `comic.cbz`, `brokenpage.cbz`; converts to PNG when `convert`/`pnmtopng` exist; fails if any expected PGM is missing or the binary exits non-zero.
Expected shots now: `small-01-first`, `small-02-next`, `small-03-last`, `doc-01-first`, `comic-01-first`, `brokenpage-02-next` (the placeholder page).

Run: `make -C tests/reader render $FTFLAGS $MUFLAGS` → FAIL (no `--render`).

- [ ] **Step 2: Implement `view.c`, `rd_ui_fonts_load`, `--render` in `main.c`**

- [ ] **Step 3: Verify by test and by eye**

Run: `make -C tests/reader render $FTFLAGS $MUFLAGS && ls tests/reader/out`
Expected: all shots present; open the PNGs: justified text with 56 px side margins, a short gray mark bottom-left on `small-02-next`, PDF fitted and centred, broken page placeholder.

- [ ] **Step 4: Commit**

```bash
git add src/kindling-reader tests/reader
git commit -m "kindling-reader: page view, prerendered next page, progress mark, --render"
```

---

### Task 9: Menu overlay + Contents screen

**Files:**
- Create: `src/kindling-reader/menu.c`, `menu.h`, `toc.c`, `toc.h`
- Modify: `src/kindling-reader/view.c` (menu/toc modes, settings change), `main.c` (render shots), `tests/reader/test_reader.c`, `tests/reader/render.sh`, `tests/reader/Makefile`

**Interfaces:**
- Consumes: `rd_view_t`, `rd_ui_fonts_t`, `rd_settings_save`, `rd_doc_*`, `rd_progress_*`.
- Produces (`menu.h`):
  ```c
  typedef enum { RD_MENU_CLOSE = 0, RD_MENU_STAY, RD_MENU_LIBRARY, RD_MENU_CONTENTS,
                 RD_MENU_SMALLER, RD_MENU_LARGER, RD_MENU_LITERATA, RD_MENU_INTER } rd_menu_hit_t;
  typedef struct { kindle_rect_t bar, library, title, contents, sheet, smaller, larger, literata, inter, position;
                   int text_controls, has_contents; } rd_menu_layout_t;
  void rd_menu_layout(int w, int h, int reflowable, int has_contents, rd_menu_layout_t *m);
  rd_menu_hit_t rd_menu_hit(const rd_menu_layout_t *m, int x, int y);
  void rd_menu_draw(kindle_fb_t *fb, const rd_ui_fonts_t *f, const rd_menu_layout_t *m,
                    const char *title, const char *position, int size_idx, rd_face_t face);
  rd_view_result_t rd_view_menu_tap(rd_view_t *v, int x, int y);   /* in view.c */
  ```
  (`toc.h`):
  ```c
  #define RD_TOC_PER_PAGE 10
  typedef enum { RD_TOC_NONE = 0, RD_TOC_BACK, RD_TOC_PREV_PAGE, RD_TOC_NEXT_PAGE, RD_TOC_ENTRY } rd_toc_kind_t;
  typedef struct { rd_toc_kind_t kind; int entry; } rd_toc_hit_t;
  int rd_toc_page_count(int n);                                   /* ≥ 1 */
  int rd_toc_current(const rd_toc_t *t, rd_loc_t loc);           /* last entry at or before loc, -1 */
  int rd_toc_chapter_no(const rd_toc_t *t, rd_loc_t loc);        /* 1-based among depth-0 entries; no toc: loc.chapter + 1 */
  rd_toc_hit_t rd_toc_hit(int w, int h, int page, int n, int x, int y);
  void rd_toc_draw(kindle_fb_t *fb, const rd_ui_fonts_t *f, const rd_toc_t *t, int page, int current);
  ```

Metrics (758×1024; every target ≥ 60 px tall):
- Menu bar `{0,0,w,72}`, 2 px black rule at its bottom; `library {0,0,200,72}` "Library" left; `contents {w-200,0,200,72}` "Contents" right (zero rect when `!has_contents`); `title` between them, clipped with ellipsis.
- Reflowable sheet `{0,h-216,w,216}`, 2 px rule at its top: `smaller {56,h-200,150,64}` "A−", `larger {222,h-200,150,64}` "A+", `literata {w-356,h-200,150,64}`, `inter {w-206,h-200,150,64}` (the active face inverted), `position {56,h-112,w-112,64}`. Fixed layout: sheet `{0,h-96,w,96}`, `position {56,h-80,w-112,64}`, `text_controls = 0`, text rects zero.
- Hit: inside a control → that control; elsewhere in bar or sheet → STAY; anywhere else → CLOSE.
- Menu drawing is black/white only (white fill, black text and rules). Open: draw, DU partial on `bar` and `sheet`. Close: blit `cur` back into both rects, GL16 partial on them. LIBRARY → `RD_VIEW_EXIT`. SMALLER/LARGER at the ends of the ladder → no-op. A size/face change saves settings, reopens + relayouts, restores the bookmark, redraws page + menu, GC16. The position text is `rd_progress_label` (exact numbers once `have_pages`), or `rd_progress_fixed_label` for fixed layout.
- Log `position: <text>` each time the menu opens (Task 11's loop check reads it).
- Contents: header `{0,0,w,72}` "Back" `{0,0,200,72}` + "Contents" centred; rows `{0, 72 + i*80, w, 80}`, i < 10, title at x = 56 + 32·depth, current entry inverted; pager `{0,h-128,w,96}`: "‹" `{0,h-128,200,96}`, "N of M" centred, "›" `{w-200,h-128,200,96}`. Opens at the page holding the current entry. Swipe LEFT/RIGHT pages too. Entry → `rd_view_jump` (GC16), mode PAGE. Back → page, GC16. Every contents screen change: GC16.

- [ ] **Step 1: Write failing tests (`test_reader.c`)**

- `test_menu_layout_reflowable`: `library.h == 72`, `smaller.y == 824`, `inter.x + inter.w == 702`, every control `h >= 60`, no two controls overlap.
- `test_menu_hit`: (100,36) LIBRARY; (650,36) CONTENTS; (379,36) STAY; (130,856) SMALLER; (300,856) LARGER; (470,856) LITERATA; (620,856) INTER; (379,950) STAY; (379,500) CLOSE.
- `test_menu_layout_fixed`: `text_controls == 0`; (130,856) CLOSE; (379,980) STAY.
- `test_menu_layout_no_contents`: `has_contents = 0` → (650,36) STAY.
- `test_toc_paging`: `rd_toc_page_count(0) == 1`, `(10) == 1`, `(11) == 2`, `(40) == 4`.
- `test_toc_hit`: page 0, n 13: (100,36) BACK; (379, 72+5*80+40) ENTRY 5; page 1 row 2 → ENTRY 12; page 1 row 3 → NONE; (100,950) PREV_PAGE; (700,950) NEXT_PAGE.
- `test_toc_current`: entries at {0,0},{2,0},{5,3}: loc {3,1} → 1; {5,2} → 1; {5,3} → 2; {0,0} → 0; empty toc → -1. `rd_toc_chapter_no` for {5,4} with depth-0 entries 0 and 2 and a depth-1 entry 1 → 2.

Run → FAIL.

- [ ] **Step 2: Implement `menu.c`, `toc.c`, view integration**

- [ ] **Step 3: Extend `--render` and `render.sh`**

New shots: `small-04-menu`, `small-05-menu-larger` (size + 1), `small-06-menu-inter`, `small-07-contents`, `long-08-contents-p2` (render also runs `long.epub`), `doc-02-menu` (fixed layout menu: Library, Contents, "Page 1 of 3"), `notoc-01-menu` (no Contents).

- [ ] **Step 4: Verify**

Run: `make -C tests/reader test sanitize render $FTFLAGS $MUFLAGS`
Expected: pass; by eye, menu matches direction A (thin bar, bottom sheet, page text visible between them), contents shows "‹ 1 of 4 ›" on `long`.

- [ ] **Step 5: Commit**

```bash
git add src/kindling-reader tests/reader
git commit -m "kindling-reader: menu overlay (size, typeface, position) and paged contents"
```

---

### Task 10: Event loop — touch, powerd FIFO, activity, exit codes

**Files:**
- Create: `src/kindling-reader/events.c`, `events.h`, `tests/reader/test_loop.sh`
- Modify: `src/kindling-reader/main.c`, `view.c`, `tests/reader/test_reader.c`, `tests/reader/Makefile` (`loop`, `loop-sanitize`), `tests/reader/render.sh` (`small-09-sleep`)

**Interfaces:**
- Consumes: `kindle_touch_*`, `kindle_sleep_draw`, `rd_view_*`, `rd_page_action`.
- Produces (`events.h`):
  ```c
  typedef struct { char buf[256]; size_t len; } rd_linebuf_t;
  enum { RD_EV_NONE = 0, RD_EV_SUSPEND = 1, RD_EV_WAKE = 2 };
  int rd_events_feed(rd_linebuf_t *b, const char *data, size_t n); /* last of suspend/wake seen; unknown lines ignored; overlong line dropped */
  int rd_events_open(void);              /* $KINDLING_EVENTS (default /run/kindling-events), mkfifo 0666 if missing, O_RDWR|O_NONBLOCK|O_CLOEXEC; -1 if not a FIFO */
  int rd_events_read(int fd, rd_linebuf_t *b);
  void rd_activity_touch(void);          /* utimensat $KINDLING_ACTIVITY (default /run/kindling-activity), create if missing */
  ```
  (`main.c`):
  ```c
  #define RD_EXIT_OK 0       /* Library, SIGTERM */
  #define RD_EXIT_USAGE 1
  #define RD_EXIT_OPEN 2     /* the document can't be opened */
  #define RD_EXIT_DISPLAY 3  /* framebuffer, touchscreen or UI font missing */
  ```
  Log lines: `powerd: suspend`, `powerd: wake`, `menu: open`, `menu: close`, `exit: <code>`.

Loop (same shape as the launcher's): `poll` on touch fd + events fd, timeout 0 when a prerender is pending (then `rd_view_idle`), else the long-press deadline, else 1 000 ms while a helper runs (Task 11), else -1. Every gesture → `rd_activity_touch()` first. Suspend: `kindle_sleep_draw` with the DejaVu fonts + GC16, then wait for `wake` (or any touch, 30 s polls) like the launcher; wake: drop queued touches, mode PAGE, `rd_view_show(v, RD_SHOW_REDRAW)`. SIGTERM/SIGINT set a flag (`sigaction` without `SA_RESTART`); the loop saves and exits 0. The touchscreen is opened without grabbing. No touchscreen → `RD_EXIT_DISPLAY`. The document is opened before the framebuffer is touched, so a bad file exits 2 with the launcher's "Opening…" screen intact.

- [ ] **Step 1: Write failing unit tests**

- `test_events_feed`: `"suspend\n"` → 1; `"wake\n"` → 2; `"suspend\nwake\n"` → 2; `"sus"` then `"pend\n"` → 0 then 1; `"hello\n"` → 0; 300 bytes without newline then `"wake\n"` → 2.

- [ ] **Step 2: Write `tests/reader/test_loop.sh`**

Same harness as `tests/launcher/test_loop.sh` (python3 writer on a touch FIFO; commands `tap X Y`, `long X Y`, `swipe X1 Y1 X2 Y2`), env `KINDLING_DEBUG=1 KINDLING_STORAGE KINDLING_EVENTS KINDLING_ACTIVITY KINDLING_FONT KINDLING_READER_FONTS KINDLE_TOUCH_DEV`, binary `reader-mock small.epub`. Checks:
1. `open at 0/0` logged; activity file exists after the first tap.
2. tap (700,512) → `page: 0/1`; the `.pos` file has `PAGE=1`.
3. tap (100,512) → `page: 0/0`; tap (100,512) again → no new `refresh:` line ("prev on page 1 submits no refresh").
4. swipe (600,500)→(200,500) → `page: 0/1`.
5. a second reader instance on `long.epub` (chapters long enough that six turns stay in chapter 0): six NEXT taps → the sixth `refresh:` line is `GC16`, the first five are the turn mode.
6. tap (379,512) → `menu: open`; tap (300,856) → `settings.conf` has `SIZE=3`; tap (379,500) → `menu: close`.
7. tap (379,512), write `suspend` → `powerd: suspend`; write `wake` → `powerd: wake`, then `refresh: GC16 full=1` and mode page ("suspend with the menu open → wake redraws the page").
8. tap (379,512), tap (100,36) → `exit: 0`, process exits 0.
9. restart on the same book → `open at` equals the last `page:` line.
10. `KINDLING_STORAGE` with `kindling/reader` mode 0555 (skip as root) → two taps still give `page:` lines and one `save failed:` line per turn ("read-only state dir: turns still work").
11. garbage `.pos` (`BOOKMARK=zz`) → `open at 0/0` ("garbage .pos opens at the start").
12. `broken.epub` → exit 2, no `refresh:` line.
13. SIGTERM while reading → exit 0, `.pos` updated.

Run: `make -C tests/reader loop $FTFLAGS $MUFLAGS` → FAIL.

- [ ] **Step 3: Implement `events.c`, the loop and signal handling**

- [ ] **Step 4: Verify**

Run: `make -C tests/reader test loop loop-sanitize render $FTFLAGS $MUFLAGS`
Expected: all checks ok; `small-09-sleep` is byte-identical to the launcher's sleep PGM from Task 3 (same function, same fonts).

- [ ] **Step 5: Commit**

```bash
git add src/kindling-reader tests/reader
git commit -m "kindling-reader: event loop, powerd suspend/wake, activity file, exit codes"
```

---

### Task 11: Background pagination helper

**Files:**
- Create: `src/kindling-reader/paginate.c`, `paginate.h`
- Modify: `src/kindling-reader/main.c` (`--paginate`), `view.c`, `tests/reader/test_doc.c`, `tests/reader/test_loop.sh`

**Interfaces:**
- Consumes: `rd_doc_count_all`, `rd_pages_save`/`rd_pages_load`, `rd_book_key`.
- Produces (`paginate.h`):
  ```c
  int rd_paginate_run(const char *book, int size_idx, rd_face_t face); /* worker: setpriority(PRIO_PROCESS, 0, 19), open, layout 758x1024, count, save; exit code */
  pid_t rd_paginate_start(const char *book, int size_idx, rd_face_t face); /* fork + exec /proc/self/exe --paginate SIZE FACE BOOK; 0 on failure */
  int rd_paginate_poll(pid_t *pid);     /* waitpid WNOHANG: 1 finished OK (*pid = 0), 0 running, -1 failed (*pid = 0) */
  void rd_paginate_cancel(pid_t *pid);  /* SIGTERM, waitpid, *pid = 0; no-op when 0 */
  ```
  Log: `pages: started`, `pages: total N`, `pages: cancelled`.

Rules: start only for reflowable documents without a cached entry for the current (layout, size, face, 758×1024), after the first page is shown and the next page is prerendered. Cancel on a size/face change (then restart for the new key) and on exit. On completion reload the cache: menu position switches to "page X of Y" and the progress mark to the exact fraction. The helper has its own context and the same store budget; it never touches the framebuffer, touchscreen or FIFO (exec gives it a clean process; it closes nothing it didn't open).

- [ ] **Step 1: Write failing tests**

- `test_doc.c` `test_paginate_run`: `rd_paginate_run(small.epub, 2, LITERATA) == 0`; `rd_pages_load` finds an entry with `nchapters == 3` and per-chapter counts equal to `rd_doc_chapter_pages` of a fresh doc at the same settings.
- `test_loop.sh`: 14. within 30 s of opening `long.epub`, `pages: total N` with N > 100 and `<key>.pages` exists; menu then logs `position: Chapter 1 · page 1 of N`. 15. a size change while the helper runs → `pages: cancelled` then `pages: started`; no zombie (`ps -o stat= --ppid $LPID` has no `Z`). 16. exit while the helper runs → no helper process left.

Run → FAIL.

- [ ] **Step 2: Implement `paginate.c` and the view hooks**

- [ ] **Step 3: Verify**: `make -C tests/reader test loop $FTFLAGS $MUFLAGS` → pass.

- [ ] **Step 4: Commit**

```bash
git add src/kindling-reader tests/reader
git commit -m "kindling-reader: background page counter with cache and cancellation"
```

---

### Task 12: Buildroot packages — kindling-reader and fonts

**Files:**
- Create: `package/kindling-reader/Config.in`, `package/kindling-reader/kindling-reader.mk`
- Create: `package/kindling-reader-fonts/Config.in`, `.mk`, `.hash`
- Create: `src/kindling-reader/README.md`
- Modify: `Config.in`, `configs/kindle_pw2_defconfig`

**Interfaces:**
- Consumes: `KINDLING_GIT_VERSION`, `KINDLING_MAKE_ENV`, `KINDLING_FREETYPE_FLAGS` (`external.mk`); mupdf (or `mupdf-kindling` per Task 1) in staging.
- Produces: `/usr/bin/kindling-reader`; `/usr/share/kindling/fonts/reader/{Literata,Inter}-{Regular,Bold,Italic,BoldItalic}.ttf` + `OFL-Literata.txt`, `OFL-Inter.txt`.

- [ ] **Step 1: Fonts package**

Pin the newest releases at implementation time (Literata ≥ 3.103 from github.com/googlefonts/literata, Inter ≥ 4.0 from github.com/rsms/inter): Literata zip as the main source, Inter zip in `KINDLING_READER_FONTS_EXTRA_DOWNLOADS`, extracted in a post-extract hook. Install the **static** TTFs (Literata's default optical size, Inter's `extras/ttf`), not the variable fonts. `LICENSE = OFL-1.1`. `.hash` holds the sha256 of both zips (`sha256sum`).

- [ ] **Step 2: Reader package**

Like `kindling-launcher.mk`: `SITE = $(BR2_EXTERNAL_CODE_KINDLING_PATH)/src`, `SITE_METHOD = local`, `DEPENDENCIES = freetype libkindle-eink host-pkgconf $(KINDLING_READER_MUPDF)` with `KINDLING_READER_MUPDF ?= mupdf`; build `clean` then `all` in `kindling-reader/` with `$(KINDLING_FREETYPE_FLAGS) MUPDF_LIBS=-lmupdf KINDLING_VERSION=…`; install the binary 0755. `LICENSE = MIT (sources), AGPL-3.0+ (binary, links MuPDF)`. `Config.in`: selects `BR2_PACKAGE_MUPDF` (or the bumped package from Task 1), `BR2_PACKAGE_FREETYPE`, `BR2_PACKAGE_LIBKINDLE_EINK`, `BR2_PACKAGE_KINDLING_READER_FONTS`; `depends on BR2_INSTALL_LIBSTDCPP`. Add both `source` lines to `Config.in` and `BR2_PACKAGE_KINDLING_READER=y` + `BR2_PACKAGE_KINDLING_READER_FONTS=y` to the defconfig.

- [ ] **Step 3: README**

`src/kindling-reader/README.md` in the launcher README's style: what it does, build/test commands, CLI and exit codes, environment table (`KINDLING_STORAGE`, `KINDLING_EVENTS`, `KINDLING_ACTIVITY`, `KINDLING_FONT`, `KINDLING_READER_FONTS`, `KINDLING_READER_STORE_MB`, `KINDLING_READER_FULL_EVERY`, `KINDLING_READER_TURN_MODE`, `KINDLING_DEBUG`), state files and formats, refresh policy, powerd integration, licence note.

- [ ] **Step 4: Build**

Commit; merge into the worktree; `make kindle-build`.
Run: `ls -l output/target/usr/bin/kindling-reader output/target/usr/share/kindling/fonts/reader/; readelf -d output/target/usr/bin/kindling-reader | grep NEEDED`
Expected: binary, 8 TTFs + 2 licences; `libmupdf.so.*` among NEEDED; no `GLIBC_2.2[1-9]`/`GLIBC_2.3*` symbol versions from APIs on the forbidden list (`objdump -T … | grep -E 'getrandom|reallocarray|explicit_bzero|memfd_create|copy_file_range|statx'` prints nothing).

- [ ] **Step 5: Commit**

```bash
git add package/kindling-reader package/kindling-reader-fonts src/kindling-reader/README.md Config.in configs/kindle_pw2_defconfig
git commit -m "kindling-reader and Literata/Inter font packages"
```

---

### Task 13: Launcher integration

**Files:**
- Create: `src/kindling-launcher/reader.c`, `reader.h`
- Modify: `src/kindling-launcher/main.c` (`open_file`, `show_open_error`, render shot), `util.c`/`util.h` (`KL_FMT_XPS`: `xps`, `oxps`, label `XPS`), `Makefile` (`SRCS`), `tests/launcher/Makefile` (`MODS`, test binary), `tests/launcher/test_launcher.c`, `tests/launcher/test_reader_launch.c` (new), `tests/launcher/test_loop.sh`, `tests/launcher/render.sh`, `src/kindling-launcher/README.md`

**Interfaces:**
- Consumes: `kl_format_of`; the reader's exit codes (2 open, 3 display).
- Produces (`reader.h`):
  ```c
  #define KL_READER_EXIT_OPEN 2
  #define KL_READER_EXIT_DISPLAY 3
  const char *reader_bin(void);              /* $KINDLING_READER or /usr/bin/kindling-reader */
  int reader_available(const char *bin);     /* access(X_OK) */
  int reader_handles(kl_format_t f);         /* EPUB, PDF, CBZ, FB2, XPS */
  int reader_launch(const char *bin, const char *path); /* -1 / 0..125 / 127 / 128+n, like koreader_launch */
  void reader_strerror(int rc, char *buf, size_t n);
  ```
  `reader_strerror` texts: -1 "kindling-reader is not installed or could not be started."; 2 "The file is damaged or not a format the reader can open."; 3 "The reader could not open the display."; 127 "kindling-reader could not be started (missing program or library)."; 128+n "The reader stopped unexpectedly (signal n)."; other "The reader exited with error n.".

`open_file`: format handled and reader available → "Opening…" notice, `touch_close`, `reader_launch`, `reopen_display`, `fifo_drain`, `touch_open`, and on rc ≠ 0 the "Cannot open book" dialog with "kindling-reader could not open:\n<name>\n\n<reason>". Handled but reader missing → log and use KOReader. Not handled (CBR, DJVU, MOBI, AZW, AZW3, TXT) → KOReader as today. No "Open with KOReader" entry (optional in the spec; not added).

- [ ] **Step 1: Write failing tests**

- `test_launcher.c`: `kl_format_of("a.XPS") == KL_FMT_XPS`, `kl_format_of("a.oxps") == KL_FMT_XPS`, label `"XPS"`.
- `test_reader_launch.c`: `reader_handles` true for EPUB/PDF/CBZ/FB2/XPS, false for CBR/DJVU/MOBI/AZW/AZW3/TXT/NONE; fake reader scripts: writes `$1` to a file and exits 0 → rc 0 and the file has the path; `exit 2` → 2 and `reader_strerror` text above; `kill -SEGV $$` → 139; missing binary → `reader_available` 0; non-executable interpreter → 127.
- `test_loop.sh`: `KINDLING_READER=$T/reader` (fake script logging its argument); tapping `Alpha.epub` runs the reader with its path; add `Beta.mobi` and check it still opens in fake KOReader; a fake reader exiting 2 → log `kindling-reader exited: 2` and the dialog is drawn.

Run: `make test-launcher $FTFLAGS` → FAIL.

- [ ] **Step 2: Implement `reader.c`, routing, XPS**

- [ ] **Step 3: Render shot + README**

`render.sh` adds `reader-open-failed` (rc 2 dialog). Launcher README: "Tapping a book" now describes the routing table and the reader dialog; formats list gains xps.

- [ ] **Step 4: Verify**

Run: `make test-launcher $FTFLAGS && make -C src/kindling-launcher render $FTFLAGS`
Expected: all pass; dialog shot reads correctly.

- [ ] **Step 5: Commit**

```bash
git add src/kindling-launcher tests/launcher
git commit -m "launcher: open EPUB/PDF/CBZ/FB2/XPS in kindling-reader, others in KOReader"
```

---

### Task 14: On-device verification and tuning (supervised)

**Files:**
- Modify: `docs/DEVICE-FACTS.md` (section "kindling-reader on the device"), and only if tuning changes a default: `src/kindling-reader/policy.h` (`RD_TURN_MODE_DEFAULT`, `RD_FULL_EVERY_DEFAULT`, `RD_MARK_GRAY`), `style.h`/`style.c` (ladder, margins; bump `RD_LAYOUT_VERSION`), `doc.h` (`RD_STORE_MB_DEFAULT`)

**Interfaces:**
- Consumes: the image from Tasks 1–13.
- Produces: measured numbers and the tuned defaults.

- [ ] **Step 1: Build and deploy**

`make test $FTFLAGS` (plus `test-reader` with `$MUFLAGS`) passes on the host; commit; merge into the worktree; `make kindle-build`; deploy; reboot (Global Constraints). Record `df -m` of the rootfs and `du -sk` of `usr/lib/libmupdf.so*`, `usr/bin/kindling-reader`, `usr/share/kindling/fonts/reader`.

- [ ] **Step 2: Measure (KINDLING_DEBUG=1, timestamps from the log)**

Run the reader on the long novel, a PDF and a CBZ from the launcher and record: tap → first page on the glass (open), next-page tap → refresh submitted, chapter-crossing turn, size change, wake redraw; `VmHWM` of the reader and of the helper (`grep VmHWM /proc/<pid>/status`); time until `pages: total`; idle CPU while reading (`top -b -n 2`).
Pass: next-page ≤ 300 ms median over 20 turns; chapter crossing < 1 s; open ≤ 2 s to the saved page; reader VmHWM ≤ 64 MB; the helper never delays a turn (turn times with and without the helper running differ by < 50 ms).

- [ ] **Step 3: Check by eye and by hand**

Justified Literata with hyphenation (or ragged-right per Task 1) at sizes 28–52 and Inter; no ghosting after 5 partial turns (else lower `RD_FULL_EVERY_DEFAULT`); GL16 vs REAGL; menu opens/closes with one tap each and nothing else changes on screen; contents paging and jump; progress mark visible but faint; suspend with the power key → the same "Sleeping" screen as the launcher, wake → clean page; reopen → same page; Library → launcher redraws; a broken EPUB → dialog, launcher alive; a MOBI still opens in KOReader; `$KINDLING_ACTIVITY` mtime moves while reading (idle suspend doesn't fire mid-book).

- [ ] **Step 4: Record and commit**

DEVICE-FACTS table: every number above, the tuned values and why, and any open issue. If a default changed, run `make test` again.

```bash
git add docs/DEVICE-FACTS.md src/kindling-reader
git commit -m "DEVICE-FACTS: kindling-reader measured and tuned on the PW2"
```

---

## Self-review

**Spec coverage.** Goal 1 (justified hyphenated Literata, wide margins, two settings) → Tasks 4, 7, 9, 12, 14. Goal 2 (turn ≤ 300 ms) → Tasks 1 (G2), 8 (prerender, save after refresh), 14. Goal 3 (reopen at position, no whole-book layout) → Tasks 1 (G1), 5, 8, 11. Goal 4 (PDF/CBZ/FB2/XPS fitted) → Tasks 7, 8, 13. Goal 5 (bad files) → Tasks 7, 10, 13. Look A (no chrome, faint mark, tap zones, swipes, menu bar + sheet, paged contents, reduced menu for PDF/CBZ) → Tasks 6, 8, 9. Progress "Chapter N · P %" then exact pages from a nice-19 helper → Tasks 6, 9, 11. Architecture (separate process, KOReader fallback) → Tasks 10, 13. No KOReader carry-over → Global Constraints (nothing imports). MuPDF may change + spike first → Tasks 1, 2. Sleep screen shared + reader owns the FIFO → Tasks 3, 10. Settings two, global → Tasks 4, 5. Position on every turn, atomic, bookmark, `<storage>/kindling/reader/<key>.pos` → Tasks 5, 8. Pagination cache per (size, face, layout version) → Tasks 5, 11. Refresh policy → Tasks 6, 9, 14. Prerender → Task 8. Fonts OFL in rootfs, user CSS overriding publisher faces/sizes → Tasks 4, 12. Launcher routing + error dialog → Task 13. Exit 0 on Library, power key left to powerd → Tasks 9, 10. Store budget 24 MB, ≤ 2 pages rendered → Tasks 7, 8. Measurements recorded → Tasks 1, 14. Non-goals and anti-goals: nothing in the plan adds them.

**Type consistency.** `rd_loc_t`, `rd_face_t`, `rd_pages_t`, `rd_toc_t`, `rd_view_t`, `rd_ui_fonts_t` are defined once (Tasks 4–8) and used with the same names after; launcher `reader_*` mirrors `koreader_*` return codes.

**Review Focus.** Each of the five lines has its tests in Tasks 5, 7, 8, 9, 10.
