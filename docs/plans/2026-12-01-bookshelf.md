# Bookshelf (milestone 11) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Turn the launcher's Home into a bookshelf (3 × 3 cover grid, one tab per shelf folder, natural name order, search as you type) and replace the Files tab with Organize (shelves = folders under `documents/`; move, rename, delete books and shelves), with an on-screen keyboard in libkindle-eink and covers made in the background by `kindling-reader --cover`.

**Architecture:** libkindle-eink gets a self-contained keyboard (layout, hit testing, key-only DU feedback). kindling-reader gets a `--cover BOOK OUTDIR` mode that writes a 150 × 200 PGM and a small metadata file named after the reader's book key. The launcher keeps a cover cache under `<storage>/kindling/covers/` with an `index` (path + size + mtime → key, state, title, author). A scheduler module (`covers.c`) computes missing keys and runs one nice-19 helper at a time from the launcher's idle wait. Home draws covers, or typographic covers until the real one exists. Organize does every file operation through new confined `fsops` functions. Pure logic stays in host-tested modules (util, library, covercache, fsops, layout, coverfmt). Screens are checked with `render.sh` shots and the FIFO-driven `test_loop.sh`.

**Tech Stack:** C (gnu11, glibc ≤ 2.20 APIs), libkindle-eink (FreeType), MuPDF 1.22 (reader only), Buildroot 2024.02 local packages, POSIX sh + python3 for the host tests.

**Spec:** `docs/specs/2026-12-01-bookshelf-design.md` (parent: `docs/specs/2026-11-29-kindle-custom-os-design.md`; previous milestone: `docs/specs/2026-11-30-kindling-reader-design.md`; device facts: `docs/DEVICE-FACTS.md`)

## Global Constraints

- Kindle PW2: Cortex-A9 ~1 GHz single core, 256 MB RAM, 758×1024 8 bpp e-ink, 16 grays.
- glibc ≤ 2.20 APIs, kernel 3.0.35: no `getrandom`, `reallocarray`, `explicit_bzero`, `memfd_create`, `copy_file_range`, `statx`, `close_range`, `renameat2`. Build flags `-Wall -Wextra -Werror -std=gnu11`.
- Display and touch through `src/libkindle-eink`; extend it, don't bypass it.
- Touch targets ≥ 60 px tall. Screen and page changes GC16, touch feedback DU, small updates GL16. No full-screen refresh while typing.
- Keep the launcher's existing flat paged style: no icons everywhere, no new shadows, no scrolling lists; reuse `ui_button`, `ui_header`, `ui_pager`, `ui_flash`.
- Storage is FAT (`/mnt/storage`, p4): no symlinks, case-insensitive names, forbidden characters `\ / : * ? " < > |`; rename/move within the same filesystem is `rename(2)`.
- Every new file operation applies the `fsops.h` checks (stay inside storage, never follow symlinks out, never cross filesystems). `kindling/` can never be touched by Organize.
- Book key (unchanged): FNV-1a 64 of `"<size>:"` + first 64 KiB, 16 lower-case hex digits; reading positions are `kindling/reader/<key>.pos` (+ `<key>.pages`).
- Home only shows and opens books: no delete, no move, no long-press actions.
- Deleting a shelf never deletes a book or any non-book file; books move to `documents/`, suffixed on name clash.
- Rename changes the file name only; the extension is kept; Home keeps showing the book's own title when it has one.
- Shelf names: trimmed; empty, `.`, `..`, FAT-forbidden characters and case-insensitive clashes are refused with a one-line message.
- Name clashes on move: `Vol 1 (2).epub`, `(3)`, …; nothing skipped or overwritten.
- Keyboard: QWERTY letters (ASCII) with shift and space, a numbers/symbols page, backspace, done/enter; keys ≥ 60 px tall; UTF-8 text out.
- Covers: `kindling-reader --cover BOOK OUTDIR`, one helper at a time, nice 19, never while a book is open; the cache lives in `<storage>/kindling/covers/`, created only when `<storage>/kindling` exists.
- Local `src/*` packages rebuild only on a new `git describe`: commit before every `make kindle-build` (device image built in `~/Code/code-kindling-wt/buildroot`, branch `build`; never modify that tree from this plan's tasks).
- Host test shorthands (use `gcc`, not the `cc` shell alias):
  - `FT=~/Code/code-kindling-wt/buildroot/output/host`, `MU=~/Code/code-kindling-wt/buildroot/output/host-mupdf`, `X=~/Code/code-kindling-wt/buildroot/output`
  - `$FTFLAGS` = `FREETYPE_CFLAGS="-I$FT/include/freetype2" FREETYPE_LIBS="-L$FT/lib -lfreetype" TEST_LD_LIBRARY_PATH=$FT/lib`
  - **LAUNCHER-UNIT**: `make -C tests/launcher test CC=gcc` → `ALL LAUNCHER TESTS PASSED (.)`
  - **LAUNCHER-ALL**: `make test-launcher CC=gcc $FTFLAGS` → ends with `test_loop: all checks passed`
  - **EINK**: `make test-eink CC=gcc $FTFLAGS` → `ALL TESTS PASSED (.)`
  - **READER**: `make -C src/kindling-reader test CC=gcc FREETYPE_CFLAGS="-I$FT/include/freetype2" MUPDF_CFLAGS="-I$MU/include" MUPDF_LIBS="-L$MU/lib -lmupdf -lmupdf-third -lm"` → `test_reader`, `test_doc`, `test_view` summaries with 0 failures
  - **RENDER**: `LD_LIBRARY_PATH=$FT/lib make -C src/kindling-launcher render CC=gcc FREETYPE_CFLAGS="-I$FT/include/freetype2" FREETYPE_LIBS="-L$FT/lib -lfreetype" && make -C src/kindling-launcher clean` → PNGs in `tests/launcher/out/`; look at the ones the step names
  - **CROSS**: `make -C src/kindling-launcher clean all CC=$X/host/bin/arm-buildroot-linux-gnueabi-gcc AR=$X/host/bin/arm-buildroot-linux-gnueabi-ar FREETYPE_CFLAGS="-I$X/staging/usr/include/freetype2" FREETYPE_LIBS="-L$X/staging/usr/lib -lfreetype" && make -C src/kindling-launcher clean` (reader: same in `src/kindling-reader` plus `MUPDF_CFLAGS="-I$X/staging/usr/include" MUPDF_LIBS="-L$X/staging/usr/lib -lmupdf -lmupdf-third -lm"`) → builds with no warnings.

## Review Focus

1. **Two files with the same content** (a book copied into two shelves shares one key): deleting one copy must keep the other's cover and reading position. Tests: Task 7 `test_forget_keeps_shared_key`; Task 14 loop check "deleting one of two identical books keeps the cover file".
2. **Cache cleanup when the library is incomplete** (scan truncated at 5000 books, `documents/` unreadable, `kindling/` missing): no cover or index entry of an unlisted book is deleted, and nothing is created without `kindling/`. Tests: Task 7 `test_prune_skipped_when_truncated`, `test_no_kindling_dir_no_cache`.
3. **A book replaced in place, or a damaged index** (same path with new size/mtime, index truncated by a power cut or hand-edited): the book is re-keyed and gets a new cover; bad index lines are dropped and the rest is still used. Tests: Task 4 `test_cindex_parse_garbage`; Task 7 `test_changed_file_rekeyed`.
4. **FAT name edge cases** (case-only rename `strategy` → `Strategy`, trailing dot or space, forbidden characters, a `Book (2).epub` that already exists, a `.sdr` sidecar whose target name is taken, non-UTF-8 names): the operation succeeds or is refused with the one-line message, and nothing is overwritten. Tests: Task 8 `test_name_problem`, `test_rename_case_only`, `test_unique_name_sequence`, `test_move_sdr_target_taken`.
5. **A helper that hangs, crashes, or meets a huge book** (MuPDF loop on a damaged PDF, SIGSEGV, a 4000×6000 CBZ page): Home stays responsive, the helper is killed after 60 s, the book gets the typographic cover and is not retried until the file changes. Tests: Task 6 `test_cover_huge_page`; Task 7 `test_helper_timeout_killed`, `test_helper_crash_marks_none`.

## Decisions taken in this plan

The spec leaves these to the builder, or doesn't settle them; every task follows them.

- One cover helper process at a time, one book per process (crash isolation per book; single-core CPU). Helpers are killed and requeued, not stopped, while a book is open (frees the helper's MuPDF memory).
- Covers are 150 × 200 8-bit PGM (P5) files `kindling/covers/<key>.pgm`, plus `<key>.meta` (title, author, cover flag; written last). The launcher scales them down itself for 48 × 64 thumbnails.
- `kindling/covers/index` caches key, state, title and author per path + size + mtime, so startup reads one file. Keys of new books are computed in the background, 40 ms per idle tick.
- EPUB covers come from the OPF cover image; FB2 and XPS use the first rendered page (MuPDF lays out an FB2's coverpage first). Failed covers aren't retried until the file changes.
- The list is re-sorted when titles arrive only when the cover queue drains, or at the next rescan. It never re-sorts on every cover.
- While typing, the keyboard covers the nav bar, the tabs are hidden, and the strip shows 4 result rows. The search placeholder is the text "Search…" (DejaVu Sans has no 🔍 glyph).
- Text entry is append-only (no cursor). Shift is one-shot.
- Organize has no long-press: book actions come from a choice dialog. Deleting a shelf flattens books from any depth.
- Two files with the same content share one key: deleting one keeps the shared cover and reading position.

---

## File Structure

```
src/libkindle-eink/
  kindle-kbd.c                NEW  on-screen keyboard: layout, hit test, press, draw, key-only DU feedback
  include/kindle-eink.h       MOD  kindle_kbd_* API
  Makefile, README.md         MOD  SRCS += kindle-kbd.c; keyboard section
src/kindling-launcher/
  util.c / util.h             MOD  kl_fnv1a64, kl_book_key, kl_natcmp, kl_icontains, kl_meta_*, KL_COVER_W/H
  library.c / library.h       MOD  mtime, shelf, title/author/key/cover state, natural sort, filter, shelves list
  covercache.c / covercache.h NEW  cover index file, PGM parse, gray scaling (pure + file I/O)
  covers.c / covers.h         NEW  key computation, helper queue/spawn/reap/timeout, pause, prune, forget
  fsops.c / fsops.h           MOD  name checks, unique names, book move/rename/delete (+ .sdr), shelf create/rename/delete
  layout.c / layout.h         MOD  SCREEN_ORGANIZE, home/typing layouts, grid, tabs paging, choice dialog, rows
  tiles.c                     NEW  cover / typographic cover / thumbnail drawing
  entry.c                     NEW  ui_text_entry (keyboard modal)
  ui.c / ui.h                 MOD  ui_choose, ui_pick, home_t/organize_t, KL_IN_COVERS; dead duplicate block removed
  home.c                      MOD  cover grid, shelf tabs, covers filling in
  search.c                    NEW  search mode (keyboard, live strip, Done / ✕)
  organize.c                  NEW  replaces filemgr.c
  filemgr.c                   DEL
  main.c                      MOD  covers in app_wait, pause while reading, rescans, Organize, render shots
  Makefile, README.md         MOD
src/kindling-reader/
  coverfmt.c / coverfmt.h     NEW  pure: OPF parsing, path join, fit/scale, blank test, PGM save
  cover.c / cover.h           NEW  rd_cover_run (the --cover entry point)
  doc.c / doc.h               MOD  rd_doc_meta, rd_doc_archive_read, rd_doc_image_gray
  store.c                     MOD  rd_fnv1a64 / rd_book_key wrap the launcher's kl_* versions
  main.c, Makefile, README.md MOD
tests/test-kbd.c              NEW   tests/Makefile MOD
tests/launcher/test_covercache.c, test_covers.c  NEW
tests/launcher/test_launcher.c, test_fsops.c, Makefile, render.sh, test_loop.sh  MOD
tests/reader/test_reader.c, test_doc.c, make-fixtures.py, Makefile  MOD
```

No Buildroot package changes: every package builds through the Makefiles above.

---

### Task 1: On-screen keyboard in libkindle-eink

**Files:**
- Create: `src/libkindle-eink/kindle-kbd.c`, `tests/test-kbd.c`
- Modify: `src/libkindle-eink/include/kindle-eink.h` (new section after Fonts), `src/libkindle-eink/Makefile` (`SRCS += kindle-kbd.c`), `tests/Makefile` (`test-kbd`, built with `$(FONT_SRC) $(FB_SRC)` and FreeType like `test-font`), `tests/launcher/Makefile` (`MOCK_SRCS += $(LIBSRC)/kindle-kbd.c`), `src/libkindle-eink/README.md` (Keyboard section)

**Interfaces:**
- Consumes: `kindle_fb_*`, `kindle_font_*`, `kindle_fb_text_clip`, `kindle_utf8_next`.
- Produces (in `kindle-eink.h`):

```c
#define KINDLE_KBD_TEXT_MAX 256
#define KINDLE_KBD_MAX_KEYS 48
typedef enum { KINDLE_KEY_CHAR = 0, KINDLE_KEY_SHIFT, KINDLE_KEY_BACKSPACE,
               KINDLE_KEY_LAYER, KINDLE_KEY_SPACE, KINDLE_KEY_DONE } kindle_key_kind_t;
typedef struct { kindle_key_kind_t kind; const char *label; const char *text; kindle_rect_t r; } kindle_key_t;
typedef enum { KINDLE_KBD_LETTERS = 0, KINDLE_KBD_SYMBOLS } kindle_kbd_layer_t;
typedef enum { KINDLE_KBD_NONE = 0, KINDLE_KBD_TEXT, KINDLE_KBD_LAYOUT, KINDLE_KBD_DONE } kindle_kbd_result_t;
typedef struct {
    kindle_rect_t area; kindle_font_t *font; const char *done_label;
    kindle_kbd_layer_t layer; int shift;          /* shift: one-shot */
    char text[KINDLE_KBD_TEXT_MAX]; size_t max;   /* max bytes, < KINDLE_KBD_TEXT_MAX */
    kindle_key_t keys[KINDLE_KBD_MAX_KEYS]; int nkeys;
} kindle_kbd_t;
kindle_rect_t kindle_kbd_area(int screen_w, int screen_h);      /* {0, h/2, w, h - h/2} */
void kindle_kbd_init(kindle_kbd_t *k, kindle_rect_t area, kindle_font_t *font,
                     const char *initial, size_t max, const char *done_label);
int kindle_kbd_hit(const kindle_kbd_t *k, int x, int y);        /* key index or -1 */
kindle_kbd_result_t kindle_kbd_press(kindle_kbd_t *k, int key); /* state only, no drawing */
void kindle_kbd_draw(kindle_fb_t *fb, const kindle_kbd_t *k);   /* whole keyboard, no refresh */
void kindle_kbd_draw_key(kindle_fb_t *fb, const kindle_kbd_t *k, int key, int inverted);
/* Tap at (x,y): invert the key + DU refresh of the key only, press, redraw
 * the key normally (DU of the key); KINDLE_KBD_LAYOUT also redraws the
 * keyboard area with one partial GL16. Never a GC16 or full refresh. */
kindle_kbd_result_t kindle_kbd_tap(kindle_kbd_t *k, kindle_fb_t *fb, int x, int y);
```

Layout (rows equal height = `(area.h - 16) / 4`, 8 px padding, keys separated by 6 px gaps, outlined 2 px black, white fill, label centred):
- Letters: `qwertyuiop` / `asdfghjkl` (indented half a key) / `⇧` (1.5 keys) `zxcvbnm` `⌫` (1.5) / `?123` (2) `space` (5, label "space") `done_label` (3).
- Symbols: `1234567890` / `-/:;()&@"'` / `.,?!_+=%` `⌫` (1.5) / `ABC` (2) `space` (5) `done_label` (3).
- Shift uppercases the next letter only (labels drawn upper-case while on). Text is append-only; backspace removes the last UTF-8 code point; a key that would push `text` past `max` bytes is ignored (`KINDLE_KBD_NONE`). Labels `⇧` U+21E7 and `⌫` U+232B (both in DejaVu Sans).

- [ ] **Step 1: Write the failing tests** in `tests/test-kbd.c` (memory fb 758×1024, `TEST_FONT` at 24 px):
  - `test_kbd_area`: `kindle_kbd_area(758,1024)` = `{0,512,758,512}`.
  - `test_kbd_geometry`: after init in that area, every key `r.h >= 60`, inside `area`, no two keys overlap; letters layer has 10 + 9 + 9 + 3 keys.
  - `test_kbd_hit`: centre of each key hits its own index; a point in a gap and a point above `area` return -1.
  - `test_kbd_typing`: init `""`, press `h`,`i` → text `"hi"`, result `KINDLE_KBD_TEXT`; shift then `a` → `"hiA"`, next `b` lower-case → `"hiAb"`; space → `"hiAb "`; backspace twice → `"hiA"`.
  - `test_kbd_utf8_backspace`: init `"caf\xc3\xa9"`, backspace → `"caf"`.
  - `test_kbd_max`: init with max 3 and `"abc"`, press `d` → `KINDLE_KBD_NONE`, text unchanged.
  - `test_kbd_layers`: press `?123` → `KINDLE_KBD_LAYOUT`, `layer == KINDLE_KBD_SYMBOLS`, key with text `"1"` exists; `ABC` returns to letters; done → `KINDLE_KBD_DONE`.
  - `test_kbd_tap_refresh`: `kindle_kbd_tap` on `q`: `last_refresh.region` equals the key rect, mode `KINDLE_REFRESH_DU`, `full == 0`; afterwards the key's centre pixel is white again. Tap on `?123`: last refresh region equals `area`, mode `KINDLE_REFRESH_GL16`, `full == 0`.

- [ ] **Step 2: Run to verify they fail** — Run: **EINK**. Expected: build error, `kindle_kbd_init` undeclared.
- [ ] **Step 3: Implement** the header section and `kindle-kbd.c`; add to the library and test Makefiles; README section "Keyboard" (API, layout, refresh rules).
- [ ] **Step 4: Run** — **EINK** passes; **LAUNCHER-ALL** still passes (mock build now includes `kindle-kbd.c`).
- [ ] **Step 5: Commit** — `git add src/libkindle-eink tests/test-kbd.c tests/Makefile tests/launcher/Makefile && git commit -m "libkindle-eink: on-screen keyboard"`

---

### Task 2: Shared helpers — book key, natural compare, search match, cover metadata

**Files:**
- Modify: `src/kindling-launcher/util.c`, `util.h`, `src/kindling-reader/store.c` (`rd_fnv1a64`, `rd_book_key` become wrappers), `tests/launcher/test_launcher.c`

**Interfaces:**
- Produces (`util.h`):

```c
#define KL_COVER_W 150   /* cover PGM written by kindling-reader --cover */
#define KL_COVER_H 200
uint64_t kl_fnv1a64(uint64_t h, const void *p, size_t n);        /* h0 = 0xcbf29ce484222325 */
int kl_book_key(const char *path, char hex[17]);                  /* 0 / -1; rd_book_key's algorithm */
int kl_natcmp(const char *a, const char *b);                      /* natural, ASCII case-insensitive */
int kl_icontains(const char *hay, const char *needle);            /* 1 / 0; "" matches */
typedef struct { char title[256], author[256]; int cover; } kl_meta_t;
int kl_meta_format(const kl_meta_t *m, char *buf, size_t n);      /* "v=1\ntitle=…\nauthor=…\ncover=0|1\n"; 0 / -1 */
int kl_meta_parse(const char *text, kl_meta_t *m);                /* 0 / -1 (no "v=1" line) */
void kl_field_clean(char *s);  /* \t \r \n and other bytes < 0x20 -> ' ', collapse runs, trim */
```

`kl_natcmp`: walk both strings; digit runs compare by value (skip leading zeros, longer run of significant digits is larger, then digit by digit); otherwise compare ASCII-lower-cased bytes; if equal so far, a run with fewer leading zeros sorts first; finally `strcmp`.

- [ ] **Step 1: Write the failing tests** in `test_launcher.c`:
  - `test_natcmp`: `kl_natcmp("One Piece 2","One Piece 10") < 0`; `("one piece 10","One Piece 9") > 0`; `("a","B") < 0`; `("Vol 01","Vol 1") != 0` and the sign is stable (`<0`); `("abc","abc") == 0`; `("x2y","x2z") < 0`; `("2","10") < 0`.
  - `test_icontains`: `("War and Peace","peace")==1`, `("War","")==1`, `("War","wart")==0`, UTF-8 needle `"é"` in `"Café"` == 1.
  - `test_book_key_shared`: write a 100 KiB file of `i*7+3` bytes; `kl_book_key` gives 16 hex digits; same content in a second file gives the same key; flipping byte 100 changes it; flipping byte 80000 does not; missing file → -1; `kl_fnv1a64(0xcbf29ce484222325ULL,"a",1) == 0xaf63dc4c8601ec8cULL`.
  - `test_meta_roundtrip`: format `{title "A\tB\nC", author "Ann", cover 1}` after `kl_field_clean` on the fields → parse gives `title "A B C"`, author `"Ann"`, cover 1; `kl_meta_parse("title=x\n")` → -1; unknown keys ignored.
- [ ] **Step 2: Run** — **LAUNCHER-UNIT**. Expected: FAIL to compile (`kl_natcmp` undeclared).
- [ ] **Step 3: Implement** in `util.c`; make `rd_fnv1a64` call `kl_fnv1a64` and `rd_book_key` call `kl_book_key` (store.h unchanged).
- [ ] **Step 4: Run** — **LAUNCHER-UNIT** and **READER** pass (the reader's `test_fnv1a64`/`test_book_key` stay green).
- [ ] **Step 5: Commit** — `git commit -am "util: shared book key, natural compare, cover metadata"`

---

### Task 3: Library — shelves, titles, natural order, filtering

**Files:**
- Modify: `src/kindling-launcher/library.c`, `library.h`, `tests/launcher/test_launcher.c` (existing `kl_library_add` calls get the new `mtime` argument)

**Interfaces:**
- Consumes: Task 2 `kl_natcmp`, `kl_icontains`.
- Produces (`library.h`):

```c
typedef enum { KL_COVER_UNKNOWN = 0, KL_COVER_QUEUED, KL_COVER_READY, KL_COVER_NONE } kl_cover_state_t;
typedef struct {
    char *path; const char *name; char *dir; uint64_t size; kl_format_t fmt;   /* as before */
    int64_t mtime;
    char *shelf;            /* folder directly inside documents/, NULL = unshelved */
    char *title, *author;   /* from the cover helper, NULL = unknown */
    char key[17];           /* "" = not computed yet */
    kl_cover_state_t cover;
    unsigned char cover_dirty;  /* cover/title changed since Home last drew it */
} kl_book_t;
int kl_library_add(kl_booklist_t *l, const char *path, const char *reldir, uint64_t size,
                   int64_t mtime, kl_format_t fmt);
int kl_shelf_of(const char *reldir, char *out, size_t n);  /* 1 + name if reldir is documents/<S>[/…] */
const char *kl_book_display(const kl_book_t *b, char *buf, size_t n); /* title, else name without extension */
int kl_book_set_meta(kl_book_t *b, const char *title, const char *author); /* "" -> NULL; 0 / -1 */
int kl_book_matches(const kl_book_t *b, const char *query); /* title, author or file name; trimmed "" = all */
int kl_library_find(const kl_booklist_t *l, const char *path);  /* index or -1 */
typedef struct { int *v; int n, cap; } kl_view_t;
/* Indices of books on `shelf` (NULL + unshelved=0: all books; NULL + unshelved=1:
 * books with no shelf) that match query, in list order. Returns n or -1. */
int kl_library_filter(const kl_booklist_t *l, const char *shelf, int unshelved,
                      const char *query, kl_view_t *out);
void kl_view_free(kl_view_t *v);
typedef struct { char **name; int *count; int n; int unshelved; } kl_shelves_t;
/* Folders directly inside <root>/documents (no hidden, *.sdr or symlinks),
 * natural order, with their book counts from l; unshelved = books with no shelf.
 * A missing documents/ gives n = 0. Returns n or -1 (OOM). */
int kl_shelves_load(const char *root, const kl_booklist_t *l, kl_shelves_t *out);
void kl_shelves_free(kl_shelves_t *s);
```

Sort (`kl_library_sort`): `kl_natcmp` on `kl_book_display`, then `strcmp(path)`. Scan rules otherwise unchanged; `mtime` = `st.st_mtime`.

- [ ] **Step 1: Write the failing tests**:
  - `test_shelf_of`: `"documents/Strategy"` → 1, `"Strategy"`; `"documents/One Piece/Vol 1-10"` → 1, `"One Piece"`; `"documents"` → 0; `""` → 0; `"Downloads"` → 0.
  - `test_library_natural_sort`: add `One Piece 10.epub`, `one piece 2.epub`, `Zed.pdf` (with title "Alpha"), `b.epub` → order `Zed.pdf` (displayed "Alpha"), `b`, `one piece 2`, `One Piece 10`.
  - `test_library_shelves_scan`: fixture `documents/Strategy/a.epub`, `documents/Strategy/sub/b.epub`, `documents/c.epub`, `Downloads/d.pdf`, empty folder `documents/Empty`, `documents/x.sdr/` → shelves `Empty` (0), `Strategy` (2); unshelved 2; `b.epub`'s shelf is `"Strategy"`.
  - `test_library_filter`: on that list, `filter(NULL,0,"")` = 4; `filter("Strategy",0,"")` = 2; `filter(NULL,1,"")` = 2; `filter(NULL,0,"  B.EPUB ")` = 1 (`b.epub`: trimmed, case-insensitive, file name); after `kl_book_set_meta(c, "Ancillary", "Ann Leckie")`: `filter(NULL,0,"leck")` = 1 and `filter(NULL,0,"ancil")` = 1.
  - `test_book_display`: `name "Dune.epub"`, no title → `"Dune"`; title `"Dune Messiah"` → `"Dune Messiah"`; `".hidden"` style name `"x"` (no extension) → `"x"`.
- [ ] **Step 2: Run** — **LAUNCHER-UNIT**: compile failure.
- [ ] **Step 3: Implement** in `library.c`; free the new strings in `kl_library_free`.
- [ ] **Step 4: Run** — **LAUNCHER-UNIT** passes; existing `test_library_scan` / `test_library_limit` still pass.
- [ ] **Step 5: Commit** — `git commit -am "library: shelves, titles, natural order, filtering"`

---

### Task 4: Cover cache files — index, PGM, scaling

**Files:**
- Create: `src/kindling-launcher/covercache.c`, `covercache.h`, `tests/launcher/test_covercache.c`
- Modify: `tests/launcher/Makefile` (`MODS += covercache.c`, `TESTS += test_covercache`), `src/kindling-launcher/Makefile` (`SRCS += covercache.c`)

**Interfaces:**
- Consumes: `kl_write_file_atomic`, `kl_read_file`-style I/O, `kl_field_clean`.
- Produces (`covercache.h`):

```c
#define KL_CINDEX_HEADER "kindling-covers 1"
typedef struct {
    char *path;            /* relative to the storage root */
    uint64_t size; int64_t mtime;
    char key[17];
    char state;            /* 'c' cover image ready, 'n' no cover (typographic) */
    char *title, *author;  /* NULL = none */
} kl_cidx_entry_t;
typedef struct { kl_cidx_entry_t *v; int n, cap; int dirty; } kl_cindex_t;   /* v sorted by strcmp(path) */
int kl_cindex_parse(const char *text, kl_cindex_t *out);   /* entries kept; bad lines skipped */
int kl_cindex_format(const kl_cindex_t *x, char **out, size_t *len); /* malloc'd text; 0 / -1 */
int kl_cindex_load(const char *file, kl_cindex_t *out);    /* missing file: 0 entries */
int kl_cindex_save(const char *file, kl_cindex_t *x);      /* atomic; dirty = 0; 0 / -1 */
const kl_cidx_entry_t *kl_cindex_find(const kl_cindex_t *x, const char *rel); /* bsearch */
int kl_cindex_put(kl_cindex_t *x, const char *rel, uint64_t size, int64_t mtime, const char *key,
                  char state, const char *title, const char *author);  /* insert/replace; 0 / -1 */
void kl_cindex_remove(kl_cindex_t *x, const char *rel);
int kl_cindex_rename(kl_cindex_t *x, const char *oldrel, const char *newrel); /* 0 / -1 not found */
void kl_cindex_free(kl_cindex_t *x);
typedef struct { int w, h; uint8_t *px; } kl_gray_t;
int kl_pgm_parse(const uint8_t *data, size_t n, kl_gray_t *out);  /* P5, maxval 255, 1..1024 each side */
int kl_pgm_load(const char *path, kl_gray_t *out);
void kl_gray_scale(const kl_gray_t *src, uint8_t *dst, int dw, int dh); /* area average */
void kl_gray_free(kl_gray_t *g);
```

Index text: first line `KL_CINDEX_HEADER`, then one entry per line, tab-separated: `key state size mtime title author path` (title/author `""` when unknown; `kl_field_clean`ed so they hold no tabs/newlines; path last, entries whose path contains `\t` or `\n` are not stored). A wrong header gives 0 entries.

- [ ] **Step 1: Write the failing tests** in `test_covercache.c`:
  - `test_cindex_roundtrip`: put 3 entries out of order (`"documents/b.epub"`, `"a.pdf"`, `"documents/S/c.epub"` with title `"T"`, author `""`), format, parse → same 3 entries in path order, fields equal, `author == NULL`.
  - `test_cindex_parse_garbage`: header + one good line + a line with 3 fields + a key of 15 hex digits + a state `'x'` + an empty line + a truncated last line without `\n` that is otherwise valid → 2 entries; text without the header → 0.
  - `test_cindex_find_put_replace`: put same path twice with a different key → `n == 1`, find returns the new key; `kl_cindex_rename` moves it and keeps order; `kl_cindex_remove` → `n == 0`; `dirty` set by put, cleared by save.
  - `test_cindex_save_load`: save to a temp dir file, load → equal; load of a missing file → 0 entries, returns 0.
  - `test_pgm_parse`: valid `"P5\n2 2\n255\n"` + 4 bytes → w 2, h 2; maxval 65535 → -1; short data → -1; width 0 or 2000 → -1; comment line `# x` after `P5` accepted.
  - `test_gray_scale`: 4×4 with left half 0, right half 255 → 2×2 = `{0,255,0,255}`; 150×200 all 128 → 48×64 all 128; 3×3 → 1×1 equals the mean (rounded).
- [ ] **Step 2: Run** — **LAUNCHER-UNIT**: fails (missing file).
- [ ] **Step 3: Implement** `covercache.c`.
- [ ] **Step 4: Run** — **LAUNCHER-UNIT** passes; also `make -C tests/launcher sanitize CC=gcc` → `ALL LAUNCHER TESTS PASSED (san)`.
- [ ] **Step 5: Commit** — `git add src/kindling-launcher/covercache.[ch] tests/launcher && git commit -am "launcher: cover cache index, PGM and scaling"`

---

### Task 5: Reader cover formats (pure)

**Files:**
- Create: `src/kindling-reader/coverfmt.c`, `coverfmt.h`
- Modify: `tests/reader/Makefile` (`MODS += coverfmt.c`), `src/kindling-reader/Makefile` (`SRCS += coverfmt.c`), `tests/reader/test_reader.c`

**Interfaces:**
- Consumes: `util.h` (`KL_COVER_W/H`, `kl_write_file_atomic`, `kl_field_clean`) through the reader's `-I$(LAUNCHER)`.
- Produces (`coverfmt.h`):

```c
/* META-INF/container.xml -> first rootfile full-path. 0 / -1. */
int rd_container_opf(const char *xml, char *out, size_t n);
/* OPF -> href of the cover image: the manifest item with properties containing
 * "cover-image", else <meta name="cover" content="ID"> -> item ID; the item's
 * media-type must start with "image/". 0 / -1. */
int rd_opf_cover_href(const char *opf, char *out, size_t n);
/* First dc:title and dc:creator text (entities &amp; &lt; &gt; &quot; &apos; &#N; decoded,
 * whitespace collapsed); "" when absent. 0 / -1 (not an OPF). */
int rd_opf_meta(const char *opf, char *title, size_t tn, char *author, size_t an);
/* Zip entry for href relative to the OPF's directory: "../" resolved, %XX decoded,
 * "#fragment" dropped. 0 / -1 (escapes the archive root, too long). */
int rd_zip_join(const char *opf_path, const char *href, char *out, size_t n);
/* Fit src into dw x dh keeping the aspect ratio (area average), centred on white. */
void rd_gray_fit(const uint8_t *src, int sw, int sh, uint8_t *dst, int dw, int dh);
int rd_gray_blank(const uint8_t *px, size_t n);   /* 1 if every byte >= 0xF0 */
int rd_pgm_save(const char *path, const uint8_t *px, int w, int h);  /* atomic; 0 / -1 */
```

Parsing is a small tag scanner (attribute order, `'`/`"` quotes, `opf:` / `dc:` prefixes and self-closing tags all handled); no MuPDF.

- [ ] **Step 1: Write the failing tests** in `test_reader.c`:
  - `test_container_opf`: the fixture's container text → `"OEBPS/content.opf"`; single quotes and extra attributes → same; no rootfile → -1.
  - `test_opf_cover_epub3`: manifest `<item id="c" href="images/cover.png" media-type="image/png" properties="cover-image"/>` → `"images/cover.png"`.
  - `test_opf_cover_epub2`: `<meta content="cimg" name="cover"/>` + `<item href="cover.jpg" id="cimg" media-type="image/jpeg"/>` → `"cover.jpg"`; meta pointing at an `application/xhtml+xml` item → -1; neither → -1.
  - `test_opf_meta`: `<dc:title>Tom &amp; Jerry</dc:title><dc:creator opf:role="aut">Ann\n  Author</dc:creator>` → `"Tom & Jerry"`, `"Ann Author"`; no creator → `""`.
  - `test_zip_join`: `("OEBPS/content.opf","images/c%20v.png")` → `"OEBPS/images/c v.png"`; `("OEBPS/content.opf","../cover.jpg#x")` → `"cover.jpg"`; `("content.opf","../../x")` → -1.
  - `test_gray_fit`: 300×300 black into 150×200 → rows 0..24 and 175..199 white (255), row 100 col 75 black (0); 600×800 → exact 4× average.
  - `test_gray_blank_and_pgm`: `rd_gray_blank` of all 0xF8 → 1, one 0x10 byte → 0; `rd_pgm_save` then read back: header `"P5\n150 200\n255\n"`, total size 15 + 30000.
- [ ] **Step 2: Run** — **READER**: `test_reader` fails to build.
- [ ] **Step 3: Implement** `coverfmt.c`.
- [ ] **Step 4: Run** — **READER** passes.
- [ ] **Step 5: Commit** — `git add src/kindling-reader/coverfmt.[ch] && git commit -am "reader: cover formats (OPF cover, fit, PGM)"`

---

### Task 6: `kindling-reader --cover BOOK OUTDIR`

**Files:**
- Create: `src/kindling-reader/cover.c`, `cover.h`
- Modify: `src/kindling-reader/doc.c`, `doc.h`, `main.c` (CLI + usage + header comment), `Makefile` (`SRCS += cover.c`), `README.md`; `tests/reader/make-fixtures.py` (new `cover.epub`), `tests/reader/Makefile` (`DOC_SRCS += $(SRC)/cover.c`), `tests/reader/test_doc.c`

**Interfaces:**
- Consumes: Task 5 (`coverfmt.h`), Task 2 (`kl_meta_*`, `kl_book_key` via `rd_book_key`), existing `rd_doc_open/layout/render/valid/next`, `rd_size_px`, `RD_FACE_LITERATA`.
- Produces:

```c
/* doc.h */
int rd_doc_meta(rd_doc_t *d, const char *key, char *buf, size_t n); /* 1 found non-empty, 0 none, -1 error */
/* Read a zip entry of the file at path with d's context (fz_open_archive). data malloc'd. 0 / -1. */
int rd_doc_archive_read(rd_doc_t *d, const char *path, const char *entry,
                        unsigned char **data, size_t *len);
/* Decode an image to 8-bit gray no larger than maxw x maxh (decoded subsampled
 * where the codec allows, then scaled down; aspect kept). *gray malloc'd. 0 / -1. */
int rd_doc_image_gray(rd_doc_t *d, const unsigned char *data, size_t len, int maxw, int maxh,
                      uint8_t **gray, int *w, int *h);
/* cover.h */
#define RD_COVER_OK 0     /* <key>.meta written (with or without <key>.pgm) */
#define RD_COVER_FAIL 1   /* bad arguments or OUTDIR not writable */
#define RD_COVER_OPEN 2   /* no key / the book can't be opened */
#define RD_COVER_RENDER_W 600
#define RD_COVER_RENDER_H 800
int rd_cover_run(const char *book, const char *outdir);
```

`rd_cover_run`: `setpriority(PRIO_PROCESS, 0, 19)`; `rd_doc_quiet_mupdf(1)`; key (`RD_COVER_OPEN` on failure); open (`RD_COVER_OPEN`); title/author: EPUB from `rd_opf_meta` (container → OPF via `rd_doc_archive_read`), other formats from `rd_doc_meta` `"info:Title"` / `"info:Author"`. Cover: EPUB → OPF cover image → `rd_doc_image_gray(…, RD_COVER_RENDER_W, RD_COVER_RENDER_H)` → `rd_gray_fit` to `KL_COVER_W×KL_COVER_H`; otherwise (and when that fails) `rd_doc_layout(d, 600, 800, rd_size_px[0], RD_FACE_LITERATA)`, render the first valid page into 600×800, skipping up to 3 pages that `rd_gray_blank`, then `rd_gray_fit`. Write `OUTDIR/<key>.pgm` (if a cover was made), then `OUTDIR/<key>.meta` (`kl_meta_format`, written last: it marks completion). Never touches the display, touch or FIFO. One log line on stderr on failure, prefixed `cover:`.

- [ ] **Step 1: Fixture** — `make-fixtures.py`: `make_epub` gains optional `cover_png=None, creator="Code Kindling"`; new `cover.epub` (title "Cover Test Book", creator "Ann Author", 1 chapter, manifest item `images/cover.png` 300×450 gray 0x40 with `properties="cover-image"`). Run `python3 -I tests/reader/make-fixtures.py /tmp/rf && unzip -l /tmp/rf/cover.epub` → lists `OEBPS/images/cover.png`.
- [ ] **Step 2: Write the failing tests** in `test_doc.c` (temp OUTDIR per test; read back with a small local PGM reader):
  - `test_cover_epub_image`: `cover.epub` → `RD_COVER_OK`; `<key>.pgm` is 150×200; pixel (75,100) == 0x40 within ±8; meta `title=Cover Test Book`, `author=Ann Author`, `cover=1`.
  - `test_cover_epub_first_page`: `small.epub` → OK, cover=1, title `"Small Test Book"`, author `"Code Kindling"`, pgm not all white.
  - `test_cover_pdf`: `doc.pdf` → OK, 150×200, cover=1.
  - `test_cover_huge_page`: `big.cbz` → OK in under 20 s on the host, 150×200 PGM.
  - `test_cover_broken`: `broken.epub` → `RD_COVER_OPEN`, OUTDIR stays empty.
  - `test_cover_outdir_missing`: OUTDIR `/nonexistent/x` → `RD_COVER_FAIL`.
  - `test_cover_key_matches`: the file names written start with `rd_book_key(book)`'s hex.
- [ ] **Step 3: Run** — **READER**: `test_doc` fails to build (`rd_cover_run` undeclared).
- [ ] **Step 4: Implement** doc.c additions (inside `fz_try` like the rest), `cover.c`, `main.c`: `argc == 4 && !strcmp(argv[1], "--cover")` → `return rd_cover_run(argv[2], argv[3]);`, usage line `kindling-reader --cover BOOK OUTDIR`. README: CLI entry and exit codes.
- [ ] **Step 5: Run** — **READER** passes; **CROSS** (reader) builds.
- [ ] **Step 6: Commit** — `git add src/kindling-reader tests/reader && git commit -m "reader: --cover helper mode"`

---

### Task 7: Cover scheduler in the launcher

**Files:**
- Create: `src/kindling-launcher/covers.c`, `covers.h`, `tests/launcher/test_covers.c`
- Modify: `src/kindling-launcher/Makefile` (`SRCS += covers.c`), `tests/launcher/Makefile` (`MODS += covers.c`, `TESTS += test_covers`)

**Interfaces:**
- Consumes: Tasks 2–4; `reader_handles()` (reader.c); `kl_kindling_dir()`-equivalent path from a root argument.
- Produces (`covers.h`):

```c
#define KL_COVER_TIMEOUT_MS 60000  /* helper killed after this */
#define KL_COVER_TICK_MS 250       /* app_wait poll cap while busy */
#define KL_COVER_KEY_BUDGET_MS 40  /* key computing per tick */
#define KL_COVERS_TILES 1          /* covers_tick result bits */
#define KL_COVERS_RESORTED 2
typedef struct {
    char root[PATH_MAX], dir[PATH_MAX];   /* dir = <root>/kindling/covers, "" = no cache */
    char helper[PATH_MAX];
    int spawn;                            /* 0: never run helpers (render mode, tests) */
    kl_cindex_t idx;
    kl_booklist_t *list;                  /* borrowed, set by covers_attach */
    char **queue; int nq, capq;           /* book paths, [0] = next */
    pid_t pid; char cur[PATH_MAX]; char cur_key[17]; long long started_ms;
    int paused, titles_changed;
    long long saved_ms;
} kl_covers_t;
void covers_init(kl_covers_t *c, const char *storage_root, const char *helper, int spawn);
void covers_free(kl_covers_t *c);                    /* cancel helper, save index if dirty */
/* Apply the index to every book (key, title, author, cover state; a match needs
 * the same relative path, size and mtime), re-sort the list, rebuild the queue:
 * books without a key, and reader_handles() books without a result. With no
 * cache (dir == "") every book is KL_COVER_NONE and nothing is queued. */
void covers_attach(kl_covers_t *c, kl_booklist_t *list);
void covers_prefer(kl_covers_t *c, const char *path);  /* move to the queue front */
int covers_busy(const kl_covers_t *c);                 /* queue or helper pending, not paused */
int covers_tick(kl_covers_t *c, long long now_ms);     /* KL_COVERS_* bits */
void covers_pause(kl_covers_t *c);   /* SIGTERM, 1 s, SIGKILL; requeue at front; save index */
void covers_resume(kl_covers_t *c);
void covers_moved(kl_covers_t *c, const char *oldpath, const char *newpath);
/* Remove <key>.pgm/.meta and kindling/reader/<key>.pos/.pages of the book at path,
 * unless another listed book has the same key; drop its index entry. 0 / -1. */
int covers_forget(kl_covers_t *c, const char *path);
int covers_pgm_path(const kl_covers_t *c, const char *key, char *out, size_t n); /* 0 / -1 */
```

`covers_tick` order: (1) a running helper: `waitpid(WNOHANG)`; exit 0 and `<key>.meta` parses → state `'c'` if `cover=1` and `<key>.pgm` exists else `'n'`, title/author from meta; any other end, or `now - started_ms > KL_COVER_TIMEOUT_MS` (SIGKILL + reap) → `'n'`; update index + book, set `cover_dirty`, result `KL_COVERS_TILES`. (2) compute keys for queued books without one until `KL_COVER_KEY_BUDGET_MS` elapses; a key whose `<key>.meta` already exists is resolved from it without a helper; non-`reader_handles` formats get the key and `KL_COVER_NONE` (no helper; they keep the typographic cover). (3) no helper running and not paused → spawn the first queued book that needs one: fork; child resets signals, `setsid`, stdin `/dev/null`, closes fds 3..1023, `execv(helper, {"kindling-reader","--cover",path,dir})`, `_exit(127)`. Log `covers: start <name>` / `covers: done <name> rc=<n>` (stderr). (4) queue empty and no helper → save index if dirty, prune once (drop index entries whose path is not listed, delete `<key>.*` in `dir` not used by a listed book; skipped when `list->truncated`), and if `titles_changed`: re-sort, return `KL_COVERS_RESORTED`. Index also saved when dirty and 10 s passed. `dir` is created (`mkdir`, one level) only when `<root>/kindling` exists.

- [ ] **Step 1: Write the failing tests** in `test_covers.c`. Fake helper: a sh script in the temp dir reading `$FAKE_MODE` from a file: `ok` → writes `$3/<key>.pgm` (a valid 150×200 PGM) and `$3/<key>.meta` (`v=1`, `title=T-<basename>`, `cover=1`), key passed via a file the test prepares with `kl_book_key`; `hang` → `sleep 30`; `crash` → `kill -SEGV $$`; `nometa` → exit 0. Drive with a fake clock (`now_ms` argument) and `usleep` for real child progress.
  - `test_attach_queues_new_books`: storage with `documents/a.epub`, `documents/b.mobi`, empty index → after attach, `nq == 2`, both `KL_COVER_UNKNOWN`; ticks until idle → `a.epub` `KL_COVER_READY`, title `"T-a.epub"`; `b.mobi` has a key and `KL_COVER_NONE`; the helper ran once (count lines in a log the fake appends).
  - `test_index_skips_work`: second `covers_init` + attach on the same storage → `nq == 0`, states restored from the index, the helper is not run again.
  - `test_existing_meta_no_helper`: copy `a.epub` to `documents/S/a2.epub` → after attach + ticks, `a2` is READY and the helper count is unchanged.
  - `test_changed_file_rekeyed`: rewrite `a.epub` with other content (new size) → attach queues it; after ticks its key differs and the helper ran again.
  - `test_helper_timeout_killed`: mode `hang`, tick with `now_ms = started_ms + KL_COVER_TIMEOUT_MS + 1` → child reaped (`kill(pid,0)` fails), book `KL_COVER_NONE`, index state `'n'`.
  - `test_helper_crash_marks_none`: mode `crash` → `KL_COVER_NONE`; mode `nometa` → `KL_COVER_NONE`.
  - `test_pause_requeues`: mode `hang`, tick (helper starts), `covers_pause` → helper gone within 1.5 s, the book is `queue[0]`, `covers_busy() == 0`; `covers_resume` → busy again.
  - `test_forget_keeps_shared_key`: two identical listed books, READY; `covers_forget` on one keeps `<key>.pgm` and a prepared `kindling/reader/<key>.pos` (the other listed book shares the key) and drops only that path's index entry; after a rescan without the first file, forgetting the remaining copy removes `<key>.pgm`, `<key>.meta`, `<key>.pos` and `<key>.pages`. A book whose key is not computed yet gets it computed synchronously by `covers_forget`.
  - `test_prune_skipped_when_truncated`: stray `deadbeefdeadbeef.pgm` in `dir`; with `list->truncated = 1` and an idle tick it survives; with `truncated = 0` it is deleted and unlisted index entries are dropped.
  - `test_no_kindling_dir_no_cache`: storage without `kindling/` → `dir == ""`; `covers_attach` marks every book `KL_COVER_NONE` and queues nothing (`covers_busy() == 0`); ticks create no file; no `kindling` directory exists afterwards.
  - `test_prefer_and_resort`: `covers_prefer` moves a path to the front; when the last helper result changes a title, the tick that drains the queue returns `KL_COVERS_RESORTED` and the list is in `kl_natcmp` order of the new titles.
- [ ] **Step 2: Run** — **LAUNCHER-UNIT**: fails (missing `covers.h`).
- [ ] **Step 3: Implement** `covers.c`.
- [ ] **Step 4: Run** — **LAUNCHER-UNIT** and `make -C tests/launcher sanitize CC=gcc` pass.
- [ ] **Step 5: Commit** — `git add src/kindling-launcher/covers.[ch] tests/launcher && git commit -am "launcher: background cover scheduler"`

---

### Task 8: File operations for Organize (fsops)

**Files:**
- Modify: `src/kindling-launcher/fsops.c`, `fsops.h`, `tests/launcher/test_fsops.c`

**Interfaces:**
- Consumes: existing confinement helpers (`kl_path_within`, `kl_path_confined`, `kl_path_protected`, `kl_delete_path`), `kl_format_of`, `kl_strcasecmp`.
- Produces (`fsops.h`):

```c
void kl_name_trim(char *s);                       /* leading/trailing blanks */
/* NULL if name is acceptable, else the one-line message:
 * "Enter a name." / "A name can't be . or .." / "A name can't contain \ / : * ? \" < > |"
 * (also for bytes < 0x20) / "A name can't end with a dot." / "That name is too long." (> 200 bytes) */
const char *kl_name_problem(const char *name);
/* 1 if dir has an entry whose name equals name ignoring ASCII case, other than `except`
 * (exact name, may be NULL). */
int kl_dir_has_ci(const char *dir, const char *name, const char *except);
/* name, else "<stem> (2)<.ext>", "(3)", … — the first with no case-insensitive clash in dir.
 * Folders and names without '.' get the suffix at the end. 0 / -1. */
int kl_unique_name(const char *dir, const char *name, char *out, size_t n);
int kl_sdr_path(const char *book, char *out, size_t n);   /* "<dir>/<stem>.sdr" */
/* Every book operation: book is a regular file (lstat) inside root, not protected; the
 * destination is a confined directory on the same filesystem (st_dev), else -1 with
 * errno EINVAL / EPERM / EXDEV. A <stem>.sdr sidecar follows the book (renamed to the
 * book's new stem; left in place, logged, if that name is taken). */
int kl_book_move(const char *root, const char *book, const char *dest_dir, char *out, size_t n);
int kl_book_rename(const char *root, const char *book, const char *stem, char *out, size_t n); /* EEXIST on clash */
int kl_book_delete(const char *root, const char *book);
/* Shelves = folders directly in <root>/documents (created by kl_shelf_create if missing). */
int kl_shelf_create(const char *root, const char *name);              /* EEXIST, EINVAL */
int kl_shelf_rename(const char *root, const char *old, const char *name); /* case-only change allowed */
typedef struct { int moved, failed, kept_files, removed; } kl_shelf_del_t;
/* Move every book below the shelf (any depth, symlinks not followed, no other
 * filesystem) with its .sdr into documents/ (kl_unique_name), then rmdir the emptied
 * folders bottom-up. Non-book files are never deleted: kept_files counts them and
 * removed = 0 if the shelf folder survives. 0, or -1 if the shelf is invalid. */
int kl_shelf_delete(const char *root, const char *name, kl_shelf_del_t *res);
```

`kl_name_problem` is applied to the trimmed name; book renames validate `stem + ext`. The kept-files message text lives in Organize (Task 14).

- [ ] **Step 1: Write the failing tests** in `test_fsops.c` (temp storage as today):
  - `test_name_problem`: `""` and `"   "`(after trim) → "Enter a name."; `"."`, `".."`; `"a:b"`, `"a|b"`, `"a\x01"` → forbidden message; `"name."` → dot message; 201 × `x` → too long; `"One Piece"`, `"Café"` → NULL.
  - `test_unique_name_sequence`: dir with `Vol 1.epub`, `vol 1 (2).EPUB` → `kl_unique_name("Vol 1.epub")` = `"Vol 1 (3).epub"`; `"Notes"` with `notes` present → `"Notes (2)"`; free name returned unchanged.
  - `test_book_move`: move `documents/a.epub` + `documents/a.sdr/x.lua` into `documents/S` → `documents/S/a.epub`, `documents/S/a.sdr/x.lua`; a clash in S gives `a (2).epub` and `a (2).sdr`; moving into its own dir → 0, unchanged; dest `kindling/` → -1 EPERM; book symlink → -1, target untouched.
  - `test_move_sdr_target_taken`: `S/b (2).sdr` already exists and `S/b.epub` clashes → book becomes `b (2).epub`, its sidecar stays at the old place, nothing overwritten.
  - `test_book_rename`: `a.epub` → stem `"New Name"` → `New Name.epub` (+ `.sdr`); stem clashing case-insensitively with `other.pdf`'s stem and same extension `.epub` file → -1 EEXIST; `"bad/name"` → -1 EINVAL.
  - `test_rename_case_only`: `kl_shelf_rename(root, "strategy", "Strategy")` → 0 and `readdir` shows `Strategy`; `kl_book_rename` `dune.epub` → `"Dune"` → 0.
  - `test_book_delete`: removes the file and its `.sdr` tree; a protected book → -1 EPERM.
  - `test_shelf_create_rename`: create `"Strategy"` with no `documents/` → creates both; second create `"strategy"` → -1 EEXIST; rename to an existing name → -1 EEXIST.
  - `test_shelf_delete_keeps_other_files`: `documents/S/a.epub`, `S/sub/b.pdf`, `S/sub/b.sdr/m.lua`, `S/cover.jpg`, `S/sub/readme.md` (`.txt` counts as a book, so the non-book files are `.jpg` / `.md`), and `documents/a.epub` already present → result `moved 2`, `kept_files 2`, `removed 0`; `documents/a (2).epub`, `documents/b.pdf`, `documents/b.sdr/m.lua` exist; `S/cover.jpg` and `S/sub/readme.md` still exist.
  - `test_shelf_delete_symlink_not_followed`: `S/link -> <outside dir with x.epub>` → `x.epub` not moved; the link itself is counted as a kept file; empty shelf → `removed 1`.
- [ ] **Step 2: Run** — **LAUNCHER-UNIT**: compile failure.
- [ ] **Step 3: Implement** in `fsops.c` (`nftw` with `FTW_PHYS | FTW_MOUNT | FTW_DEPTH` for the shelf walk: collect paths first, then move).
- [ ] **Step 4: Run** — **LAUNCHER-UNIT** and `make -C tests/launcher sanitize CC=gcc` pass.
- [ ] **Step 5: Commit** — `git commit -am "fsops: book and shelf operations for Organize"`

---

### Task 9: Layout — Organize tab, cover grid, tabs, typing screen, choice dialog

**Files:**
- Modify: `src/kindling-launcher/layout.c`, `layout.h`, `tests/launcher/test_launcher.c`; `ui.c` (`ui_nav` labels `"Home", "Organize", "Settings"`), `main.c` and `filemgr.c` (rename `SCREEN_FILES` → `SCREEN_ORGANIZE` only)

**Interfaces:**
- Consumes: `kindle_kbd_area` (Task 1), `KL_COVER_W/H` (Task 2).
- Produces (`layout.h`):

```c
typedef enum { SCREEN_HOME = 0, SCREEN_ORGANIZE, SCREEN_SETTINGS, SCREEN_COUNT } screen_t;
#define KL_TABS_H 64
#define KL_SEARCH_H 64
#define KL_GRID_COLS 3
#define KL_GRID_ROWS 3
#define KL_THUMB_W 48
#define KL_THUMB_H 64
#define KL_THUMB_ROW_H 80
#define KL_TAB_MAX_W 240
#define KL_TAB_ARROW_W 64
typedef struct { kindle_rect_t tabs, search, grid, pager; } kl_home_layout_t;
kl_home_layout_t kl_home_layout(int w, int h);   /* tabs y=40 h=64, search y=104, grid y=168..896, pager 896..960 */
kindle_rect_t kl_grid_cell(kindle_rect_t grid, int cols, int rows, int i);
int kl_grid_hit(kindle_rect_t grid, int cols, int rows, int x, int y);  /* cell or -1 */
kindle_rect_t kl_tile_cover(kindle_rect_t cell);  /* KL_COVER_W x KL_COVER_H, centred, 8 px from top */
kindle_rect_t kl_tile_title(kindle_rect_t cell);  /* the line under the cover */
/* Greedy pages of tabs w[0..n): pages after the first reserve arrow_w on the left (◂),
 * pages that don't end at n reserve arrow_w on the right (▸); a tab wider than the
 * space gets a page alone. starts[p] = first tab of page p; returns the page count >= 1. */
int kl_tabs_paginate(const int *w, int n, int avail, int arrow_w, int *starts, int max_pages);
kindle_rect_t kl_search_clear(kindle_rect_t search);   /* ✕ button, 64 px at the right */
typedef struct { kindle_rect_t search, strip, strip_pager, kbd; } kl_typing_layout_t;
kl_typing_layout_t kl_typing_layout(int w, int h);  /* search y=40; strip y=104..kbd.y-64; pager 64 above kbd */
int kl_strip_rows(const kl_typing_layout_t *t);    /* strip.h / KL_THUMB_ROW_H */
kindle_rect_t kl_choice_rect(int w, int h, int n); /* dialog with n stacked KL_ROW_H buttons */
kindle_rect_t kl_choice_button(int w, int h, int n, int i);
int kl_choice_hit(int w, int h, int n, int x, int y); /* i, -1 outside the dialog, -2 inside not on a button */
kindle_rect_t kl_org_bar(kindle_rect_t content);    /* action bar under the header, KL_ROW_H */
kindle_rect_t kl_row_check(kindle_rect_t row);      /* checkbox square at the row's left (select mode) */
```

- [ ] **Step 1: Write the failing tests** in `test_launcher.c`:
  - `test_home_layout`: 758×1024 → `tabs {0,40,758,64}`, `search {0,104,758,64}`, `grid {0,168,758,728}`, `pager {0,896,758,64}`.
  - `test_grid`: cells tile the grid with no overlap; `kl_grid_hit` at each cell centre → its index; `kl_tile_cover(cell 0)` is 150×200 with x centred (±1) and y = 176; `kl_tile_title` lies below the cover, height ≥ 22, inside the cell.
  - `test_tabs_paginate`: widths `{100,100,100}` avail 758 → 1 page; widths 6 × 200, avail 758, arrow 64 → pages start `{0,3,…}` and every page's tabs plus reserved arrows fit 758; one tab 900 wide → it is alone on its page.
  - `test_typing_layout`: kbd = `{0,512,758,512}`, strip y = 104, `kl_strip_rows == 4`, `strip_pager.y + 64 == 512`, every rect ≥ 60 px tall.
  - `test_choice_dialog`: n = 4 → 4 buttons ≥ 60 px tall inside the dialog, centres hit `0..3`, a point outside → -1, the title area → -2.
  - `test_nav_labels_count`: `SCREEN_COUNT == 3`, `SCREEN_ORGANIZE == 1` (existing `test_nav_hit` unchanged).
- [ ] **Step 2: Run** — **LAUNCHER-UNIT**: compile failure.
- [ ] **Step 3: Implement**; rename `SCREEN_FILES` everywhere (still drawing filemgr until Task 14).
- [ ] **Step 4: Run** — **LAUNCHER-ALL** passes (loop test unchanged: the nav slot is the same).
- [ ] **Step 5: Commit** — `git commit -am "layout: Organize tab, cover grid, tabs paging, typing and choice layouts"`

---

### Task 10: UI pieces — covers, choice dialog, picker, text entry

**Files:**
- Create: `src/kindling-launcher/tiles.c`, `src/kindling-launcher/entry.c`
- Modify: `src/kindling-launcher/ui.c`, `ui.h`, `Makefile` (`SRCS += tiles.c entry.c`), `main.c` (`render_screens` shots)

**Interfaces:**
- Consumes: Tasks 1, 4, 9; `kl_ui_t`, `ui_*` helpers.
- Produces (`ui.h`):

```c
/* tiles.c — box r is a cover box (KL_COVER_W x KL_COVER_H) or a thumbnail
 * (KL_THUMB_W x KL_THUMB_H); the PGM is scaled down with kl_gray_scale when larger. */
void ui_typo_cover(kl_ui_t *ui, kindle_rect_t r, const char *title, const char *author,
                   kl_format_t fmt);  /* white, 2 px black frame, title font_m wrapped centred,
                                         author font_s GRAY(5), format label at the bottom;
                                         thumbnails: frame + format label only */
void ui_cover(kl_ui_t *ui, kindle_rect_t r, const kl_book_t *b, const char *pgm_path);
                                       /* pgm_path NULL or unreadable -> ui_typo_cover */
/* ui.c */
int ui_choose(kl_ui_t *ui, const char *title, const char *msg, const char *const *labels, int n);
        /* stacked buttons (n <= 6); index, or -1 (tap outside / timeout / wake) */
int ui_pick(kl_ui_t *ui, const char *title, const char *const *items, int n, int current);
        /* full-screen paged list, header with Back; current marked "(here)"; index or -1 */
/* entry.c — full-screen: header (title, Cancel button), the field (font_l, 2 px box)
 * and a one-line message under it in the top half; keyboard (done_label "OK") in the
 * bottom half. Field and message update with DU / GL16 on their rect only. */
typedef const char *(*ui_validate_fn)(const char *text, void *ctx);   /* NULL = accept */
int ui_text_entry(kl_ui_t *ui, const char *title, const char *initial, ui_validate_fn validate,
                  void *ctx, char *out, size_t n);   /* 1 accepted (trimmed into out), 0 cancelled */
/* render mode (no input): draw the entry screen with text and message, no refresh */
void ui_text_entry_draw(kl_ui_t *ui, const char *title, kindle_kbd_t *k, const char *msg);
```

`ui_choose`, `ui_pick`, `ui_text_entry` handle `ui->wait` results like `ui_confirm`: `KL_IN_TICK` → `statusbar_update`, `KL_IN_WAKE`/`KL_IN_TIMEOUT` → cancel, anything else that is not a tap → ignore.

- [ ] **Step 1: Add render shots** in `render_screens` (`main.c`), after `settings`: `typo-covers` (a 3 × 1 row of `ui_typo_cover` for a long title + author EPUB, a MOBI without author, a TXT thumbnail), `choose-book` (`ui_choose` with `Move to…`, `Rename`, `Delete`, `Cancel`), `pick-shelf` (render-only draw of `ui_pick` page 1 with 3 shelves + Unshelved, current = 1), `entry-new-shelf` (`ui_text_entry_draw`, text `"One Pie"`, message `"A shelf or file with that name already exists."`).
- [ ] **Step 2: Run** — **RENDER**: fails to build (functions missing).
- [ ] **Step 3: Implement** `tiles.c`, `ui_choose`, `ui_pick`, `entry.c`.
- [ ] **Step 4: Run** — **RENDER**; check the four new PNGs: flat style, keys ≥ 60 px, `⇧`/`⌫` drawn (no `.notdef` boxes), the message fits one line. **LAUNCHER-ALL** passes.
- [ ] **Step 5: Commit** — `git commit -am "launcher ui: typographic covers, choice dialog, picker, text entry"`

---

### Task 11: Home — cover grid and shelf tabs

**Files:**
- Modify: `src/kindling-launcher/home.c` (rewrite), `ui.h` (`home_t`, home API), `main.c` (`home_init` call, render shots, `app_t` gets `kl_covers_t covers` with `spawn = 0` for now), `tests/launcher/render.sh` (shelf folders + a covers cache), `tests/launcher/test_loop.sh` (new tap coordinates)

**Interfaces:**
- Consumes: Tasks 3, 4, 7 (`covers_attach`, `covers_prefer`, `covers_pgm_path`), 9, 10.
- Produces (`ui.h`):

```c
typedef struct {
    kl_booklist_t books;
    kl_covers_t *covers;        /* borrowed (main.c), may be NULL */
    int scanned;
    char **tabs; int ntabs;     /* shelves with >= 1 book, natural order */
    int tab;                    /* 0 = All, i = tabs[i-1] */
    int tab_page;
    char query[128];            /* "" = no search */
    kl_view_t view;             /* filtered book indices */
    int page;
} home_t;
void home_init(home_t *h, kl_covers_t *covers);
void home_free(home_t *h);
void home_rescan(home_t *h);    /* kl_library_scan + covers_attach + home_refilter; logs "library: N books" */
void home_refilter(home_t *h);  /* rebuild tabs (keep the selected tab by name, else All) and view */
void home_draw(home_t *h, kl_ui_t *ui);
home_action_t home_handle_event(home_t *h, kl_ui_t *ui, const kindle_event_t *ev);
void home_covers_changed(home_t *h, kl_ui_t *ui); /* redraw visible tiles with cover_dirty, GL16 each; clear all flags */
```

Draw: tabs row (selected tab inverted like the nav bar, labels clipped to `KL_TAB_MAX_W`, `◂`/`▸` arrow tabs from `kl_tabs_paginate`), search box (`"Search…"` in GRAY(6), or the query in black with `✕` at `kl_search_clear`), 3 × 3 tiles (`ui_cover` + display name in font_s centred under it), `ui_pager`. Calls `covers_prefer` for visible books whose state is UNKNOWN/QUEUED (last tile first so the first ends at the front). Empty states: no books at all → the existing "No books found…" text (wording: "…to the documents folder with scp… New books appear on their own."); search with no match → "No books match “<query>”.". Input: tap tile → `HOME_ACTION_OPEN_FILE`; tap tab → switch, page 0, `HOME_ACTION_REFRESH`; tap arrow tab → tab page; swipes / pager as today; tap `✕` → clear query, refilter, REFRESH; tap the search box → search mode (Task 12; until then no-op). The header and Rescan button go away (rescans are automatic, Task 13; Organize keeps Rescan).

- [ ] **Step 1: Update `render.sh`**: move fixtures into `documents/Science Fiction/`, `documents/Comics/`, `documents/One Piece/` (`One Piece 2.cbz`, `One Piece 10.cbz`, `One Piece 1.cbz`) and enough books for two pages of All; write `kindling/covers/` for three EPUBs: compute each key with an inline `python3 -I` FNV-1a over `"<size>:"` + first 65536 bytes, write a 150×200 PGM (diagonal gradient) and an index line (state `c`, a title for one of them). Add shots in `main.c`: `home` (All), `home-page2`, `home-shelf` (tab "One Piece": order 1, 2, 10), `home-search-nomatch` (query `"zzz"`).
- [ ] **Step 2: Update `test_loop.sh`** coordinates: cell 0 centre `(126, 289)` opens `Alpha.epub` (kindling-reader), cell 1 `(379, 289)` opens `Beta.mobi` (KOReader). Add a check: after the first redraw the log has `library: 2 books`.
- [ ] **Step 3: Run** — **LAUNCHER-ALL**: loop checks fail (old list rows).
- [ ] **Step 4: Implement** `home.c`.
- [ ] **Step 5: Run** — **LAUNCHER-ALL** passes; **RENDER**: `home` shows 9 tiles with three image covers and typographic ones, tabs `All · Comics · One Piece · Science Fiction`, `home-shelf` sorted 1, 2, 10.
- [ ] **Step 6: Commit** — `git commit -am "home: cover grid with shelf tabs"`

---

### Task 12: Home search with the keyboard

**Files:**
- Create: `src/kindling-launcher/search.c`
- Modify: `ui.h`, `home.c` (search box tap → `home_search`), `Makefile` (`SRCS += search.c`), `main.c` (render shots), `tests/launcher/test_loop.sh`

**Interfaces:**
- Consumes: Tasks 1, 3 (`kl_library_filter`), 9 (`kl_typing_layout`), 10 (`ui_cover` at thumbnail size), 11.
- Produces:

```c
#define KL_SEARCH_DEBOUNCE_MS 300
/* Modal: keyboard up (done_label "Done"), strip of matches with thumbnails.
 * Returns OPEN_FILE (tapped a match; keyboard closed), or REFRESH (Done: h->query
 * kept and the grid shows the filtered tab; ✕: query cleared). */
home_action_t home_search(home_t *h, kl_ui_t *ui);
void home_draw_typing(home_t *h, kl_ui_t *ui, kindle_kbd_t *k, int strip_page); /* no refresh */
```

Flow: entering draws the whole typing screen once (GC16): status bar, search field (`kl_typing_layout().search`, query + `✕`), strip, keyboard over the nav bar. Each key: `kindle_kbd_tap` (key DU), then the field redrawn with DU on its rect; the strip is recomputed and redrawn with one GL16 of `strip ∪ strip_pager` only when no key arrived for `KL_SEARCH_DEBOUNCE_MS` (wait with that timeout). Strip rows (`KL_THUMB_ROW_H`): thumbnail, display name (font_m), author (font_s, GRAY(5)); swipes and the strip pager page it. `KL_IN_WAKE` → full redraw of the typing screen. Logs `search: '<q>' <n> matches` after each refilter.

- [ ] **Step 1: Add render shots**: `home-typing` (query `"one"`, keyboard up, strip with the One Piece books) and `home-search-results` (Done with query `"one"`: grid filtered, ✕ visible).
- [ ] **Step 2: Add loop checks** to `test_loop.sh`: tap the search box `(379, 136)`; tap `a` then `l` at their key centres, hard-coded as constants with a comment deriving them from the Task 1 geometry for `kindle_kbd_area(758,1024)` (Done likewise); check the log gets `search: 'al' 1 matches`; tap the first strip row → `kindling-reader` gets `Alpha.epub`. Then tap the search box, `x`, Done → `search: 'x' 0 matches`; tap `✕` → the next tap on cell 0 opens Alpha again.
- [ ] **Step 3: Run** — **LAUNCHER-ALL**: the new checks fail.
- [ ] **Step 4: Implement** `search.c`.
- [ ] **Step 5: Run** — **LAUNCHER-ALL** passes; **RENDER**: the two shots look right (keyboard ≥ 60 px keys, strip readable).
- [ ] **Step 6: Commit** — `git commit -am "home: search as you type"`

---

### Task 13: Launcher wiring — background covers, automatic rescans

**Files:**
- Modify: `src/kindling-launcher/main.c`, `ui.h` (`KL_IN_COVERS`, `kl_ui_t.want_covers`), `tests/launcher/test_loop.sh`

**Interfaces:**
- Consumes: Task 7 (`covers_*`), Task 11 (`home_rescan`, `home_refilter`, `home_covers_changed`), `reader_bin()`.
- Produces: `kl_in_t` gains `KL_IN_COVERS` (returned by `app_wait` only while `ui->want_covers` is set); `kl_ui_t` gains `int want_covers`.

Behaviour:
- `main`: `covers_init(&a->covers, kl_storage_root(), reader_bin(), !render_only)`; `home_init(&a->home, &a->covers)`.
- `app_wait`: when `covers_busy()`, cap the poll wait at `KL_COVER_TICK_MS`; after a poll that returned no input, run `covers_tick(mono_ms())`; a non-zero result returns `KL_IN_COVERS` if `ui->want_covers`, else is kept as a pending flag for the next wait that wants covers.
- Main loop: sets `want_covers = 1` around its `ui->wait` only. `KL_IN_COVERS`: `KL_COVERS_RESORTED` → `home_refilter` and, on Home, `redraw` (GC16); `KL_COVERS_TILES` on Home → `home_covers_changed` (GL16 per tile).
- `open_file`: `covers_pause` before "Opening…", `covers_resume` after; then `home_rescan` (a book closed) before the redraw.
- `KL_IN_WAKE` in the main loop: `home_rescan`, then `redraw`.
- Before `exit` paths and on SIGTERM the index is saved and the helper killed: a SIGTERM handler sets a flag, `app_wait` returns `KL_IN_TIMEOUT` when it sees the flag (also on `EINTR`), and the main loop then calls `covers_free` and exits 0 (the existing "SIGTERM ends the launcher" check must stay green).
- `render_screens`: unchanged except `covers_attach` through `home_rescan` (spawn = 0).

- [ ] **Step 1: Loop test changes** in `test_loop.sh`: the fake reader logs `--cover` calls (`$2`) to `$T/covers.log` and only book opens to `reader.log`; for `--cover` it writes nothing and exits 0 when `$T/cover.mode` is `none` (the launcher then records "no cover"), or runs `sleep 30` when it is `hang`. Checks:
  - "cover helper runs for the EPUB only": `covers.log` gets one line with `Alpha.epub` within 5 s, none with `Beta.mobi`.
  - "cover index written": `$S/kindling/covers/index` exists and has 2 entries within 5 s.
  - "helper is paused while reading": set mode `hang`, add `documents/Gamma.epub`, send `wake` → log `library: 3 books`; wait for `covers: start Gamma.epub`; tap Alpha → before the fake reader's line, the log has `covers: paused` and the hung helper pid (logged in the start line) is gone.
  - "new book after closing a book": copy `Delta.epub` while the fake reader runs (its script sleeps 1 s for this book) → after it exits the log has `library: 4 books`.
- [ ] **Step 2: Run** — **LAUNCHER-ALL**: new checks fail.
- [ ] **Step 3: Implement** the wiring in `main.c` (log `covers: paused` in `covers_pause`, `covers: start <name> pid <pid>` in the spawn).
- [ ] **Step 4: Run** — **LAUNCHER-ALL** passes; `make -C src/kindling-launcher sanitize CC=gcc FREETYPE_CFLAGS="-I$FT/include/freetype2" FREETYPE_LIBS="-L$FT/lib -lfreetype"` with `LD_LIBRARY_PATH=$FT/lib` passes.
- [ ] **Step 5: Commit** — `git commit -am "launcher: covers in the background, rescan on wake and after reading"`

---

### Task 14: Organize (replaces Files)

**Files:**
- Create: `src/kindling-launcher/organize.c`
- Delete: `src/kindling-launcher/filemgr.c`
- Modify: `ui.h` (remove `filemgr_t` + API and the dead duplicate block between `#ifndef KINDLING_VERSION` and its `#endif` — keep only the 3-line version guard; add `organize_t`, `KL_ACT_RESCAN`), `main.c`, `Makefile` (`SRCS`: `filemgr.c` → `organize.c`), `tests/launcher/test_loop.sh`, `README.md` (Files section → Organize)

**Interfaces:**
- Consumes: Tasks 3 (`kl_shelves_load`, `kl_library_filter`), 7 (`covers_forget`, `covers_moved`, `covers_pgm_path`), 8 (all), 9 (`kl_org_bar`, `kl_row_check`), 10 (`ui_choose`, `ui_pick`, `ui_text_entry`, `ui_cover`).
- Produces (`ui.h`):

```c
typedef enum { ORG_SHELVES = 0, ORG_SHELF } org_view_t;
typedef struct {
    org_view_t view;
    char shelf[256];        /* open shelf name; "" = Unshelved */
    kl_shelves_t shelves;
    kl_view_t rows;         /* books of the open shelf (indices into *books) */
    unsigned char *sel;     /* per row, select mode */
    int selecting, page;
    kl_booklist_t *books;   /* borrowed: &home.books */
    kl_covers_t *covers;    /* borrowed */
} organize_t;
void organize_init(organize_t *o, kl_booklist_t *books, kl_covers_t *covers);
void organize_free(organize_t *o);
void organize_load(organize_t *o);   /* shelves + rows of the open shelf (shelf gone -> ORG_SHELVES) */
void organize_draw(organize_t *o, kl_ui_t *ui);
kl_action_t organize_handle(organize_t *o, kl_ui_t *ui, const kindle_event_t *ev);
/* kl_act_type_t gains KL_ACT_RESCAN: files changed -> main runs home_rescan + organize_load + redraw */
```

Screens (existing list style, `kl_list_layout`, `KL_THUMB_ROW_H` rows for books, `KL_ROW_H` for shelves):
- **Shelves**: header `"Shelves"` + `[+ New shelf]` + `[Rescan]`; rows `name` left, `"N books ▸"` right (font_s); last row `Unshelved`. Empty shelves are listed. Tap → shelf view.
- **Shelf**: `ui_header_back` with the name (`Unshelved`) and `"N books"`; `kl_org_bar` buttons `[Rename] [Delete] [Select]` (`Unshelved`: `[Select]` only). Rows: thumbnail, file name without extension (font_m), the book's title on a second line in GRAY(5) when it differs, size at the right. Select mode: checkbox `☐`/`☑` per row, bar `[All on page] [Move to…] [Delete] [Cancel]`.
- **Book tap** (not selecting): `ui_choose(file name, "<title> · <size>", {"Move to…","Rename","Delete","Cancel"})`.
  - Move to… → `ui_pick` over shelves + `Unshelved` (current marked) → `kl_book_move` into `documents/<S>` or `documents/`, `covers_moved`.
  - Rename → `ui_text_entry("Rename book", stem)`; validator: trim, `kl_name_problem(stem + ext)`, clash → "A book with that name already exists."; then `kl_book_rename`, `covers_moved`.
  - Delete → `ui_confirm("Delete book", "Delete “<display>” (<size>)? This cannot be undone.", "Cancel", "Delete")` → `covers_forget` then `kl_book_delete`.
- **Select → Move to… / Delete**: one picker / one confirmation `"Delete N books (<total size>)? This cannot be undone."`; failures summarised in one `ui_message` (`"Moved 5 of 6 books. Could not move <name>: <strerror>."`).
- **New shelf / Rename shelf**: `ui_text_entry` with validator: trim, `kl_name_problem`, `kl_dir_has_ci(documents, name, except = old name)` → "A shelf or file with that name already exists.".
- **Delete shelf**: `ui_confirm("Delete shelf", "Delete the shelf “X”? Its N books move to Unshelved. No book is deleted.", "Cancel", "Delete")` → `kl_shelf_delete`; if `kept_files > 0`: `ui_message("Shelf kept", "Moved N books to Unshelved. kept: K other files, see over scp")`.
- Every change returns `KL_ACT_RESCAN`. Log lines: `organize: moved <old> -> <new>`, `organize: renamed …`, `organize: deleted <path>`, `organize: shelf <op> <name>`.
- `main.c`: `SCREEN_ORGANIZE` draws/handles Organize; entering the tab calls `organize_load`; `KL_ACT_RESCAN` → `home_rescan(&a->home)`, `organize_load`, `redraw`; every `home_rescan` (wake, book closed) and every `KL_COVERS_RESORTED` also calls `organize_load` (row indices go stale when the list is re-sorted; on Organize a RESORTED tick redraws it); `KL_ACT_OPEN_FILE` is gone from Organize (books open from Home). Render shots replace `files-*` with `organize-shelves`, `organize-shelf` (Comics: a row with a title line), `organize-select` (two rows checked), `organize-delete-shelf-confirm`.

- [ ] **Step 1: Loop test** — replace checks 4/5 (Files long-press) with: storage gets `documents/S/One.epub`, `documents/S/notes.jpg` and two identical `documents/Twin.epub` / `documents/S/Twin.epub` whose cover cache entries the test seeds (`kindling/covers/<key>.pgm` via the python FNV helper from `render.sh`). Checks:
  - "Organize lists shelves": tap Organize `(379, 992)` → log `organize: shelves 1` (log the count in `organize_load`).
  - "move a book to Unshelved": open shelf S (row 0), tap `One` → `Move to…` → `Unshelved` → `documents/One.epub` exists, `documents/S/One.epub` doesn't.
  - "deleting one of two identical books keeps the cover file": in S, `Twin` → `Delete` → confirm → `documents/S/Twin.epub` gone, `documents/Twin.epub` and `kindling/covers/<key>.pgm` still there.
  - "delete shelf keeps non-book files": back in S → `Delete` → confirm → `documents/S/notes.jpg` still exists, log `organize: shelf delete S kept 1`; tap the message away.
  - "kindling/ is never offered": no log line mentions `kindling/` from organize.
  - Tap coordinates come from `kl_list_row`, `kl_org_bar`, `kl_choice_button`, `kl_dialog_button` for 758×1024; write them as constants with a comment showing each derivation.
- [ ] **Step 2: Run** — **LAUNCHER-ALL**: new checks fail.
- [ ] **Step 3: Implement** `organize.c`, delete `filemgr.c`, update `ui.h`, `main.c`, `Makefile`; README: replace "Files" with "Organize" (screens, actions, rules from Global Constraints), update the screen layout diagram and the `test_loop.sh` row of the tests table.
- [ ] **Step 4: Run** — **LAUNCHER-ALL**, launcher sanitize (as in Task 13), **RENDER** (the four organize shots), **CROSS** (launcher and reader) all pass.
- [ ] **Step 5: Commit** — `git rm src/kindling-launcher/filemgr.c && git commit -am "launcher: Organize replaces Files"`

---

### Task 15: Docs and the on-device checklist (last)

**Files:**
- Modify: `src/kindling-launcher/README.md` (Home section rewritten for covers/shelves/search/auto rescan, Environment table unchanged unless new vars, cover cache section, tests table rows for `test_covercache`, `test_covers`, on-device checklist), `src/kindling-reader/README.md` (`--cover`), `docs/DEVICE-FACTS.md` (results)

**Interfaces:**
- Consumes: everything above. Produces: the checklist and recorded device results.

- [ ] **Step 1: README "Cover cache" section**: `kindling/covers/index` format, `<key>.pgm` (150×200 P5), `<key>.meta`, one helper at a time at nice 19, killed while a book is open, 60 s timeout, failures not retried until the file changes, cleanup rules (no prune while the scan is truncated), deleting the folder is safe (rebuilt).
- [ ] **Step 2: Replace the README's Files checklist item and add**:
  - [ ] **Covers.** After copying 20 new EPUB/PDF/CBZ books over scp and waking the device, Home appears at once with typographic tiles; real covers replace them one tile at a time (GL16, no full flash); `top` shows `kindling-reader --cover` at nice 19, one at a time.
  - [ ] **Formats without MuPDF.** MOBI/AZW3/DJVU/CBR/TXT get typographic covers; tapping them still opens KOReader.
  - [ ] **Broken book.** A truncated EPUB and a renamed `.jpg` → `.pdf` get typographic covers; Home never freezes.
  - [ ] **Order and tabs.** "One Piece 2" before "One Piece 10"; one tab per folder in `documents/` with books; `◂`/`▸` appear with many shelves.
  - [ ] **Search.** Typing feels immediate (only the key and the field flash), the strip updates after a pause, Done shows the filtered grid, ✕ clears.
  - [ ] **Rescan.** A book copied over scp while the device sleeps shows up after wake; one copied while reading shows up after closing the book.
  - [ ] **Organize.** Create, rename (case-only too), delete a shelf; move, rename, delete a book (its KOReader `.sdr` follows); Select → Move/Delete; the scp view (`ls /mnt/us/documents`) matches; a shelf with a `.jpg` in it is kept with the "kept: … see over scp" message.
  - [ ] **Keyboard.** Every key reachable, ⇧ one-shot, `?123`/`ABC`, ⌫ removes one character; touch lands on the key under the finger at the screen edges.
  - [ ] **Memory.** Launcher RSS with 500 books stays under 30 MB; the helper's VmHWM on the owner's largest PDF is noted.
- [ ] **Step 3: Commit** docs: `git commit -am "docs: bookshelf README sections and on-device checklist"`.
- [ ] **Step 4 (device, human-supervised): build and deploy** — in `~/Code/code-kindling-wt/buildroot`: `git merge --ff-only <implementation branch>`, `make kindle-build`, deploy as in previous milestones (`scripts/deploy.sh --no-build --no-reboot`, then reboot). Run the checklist above.
- [ ] **Step 5: Record** results (cover time per book for EPUB/PDF/CBZ, helper VmHWM, launcher RSS, any refresh artefacts) in `docs/DEVICE-FACTS.md` under "Bookshelf (milestone 11)"; tick the checklist; commit `git commit -am "DEVICE-FACTS: bookshelf verified on the device"`.
