# kindling-splash

The Code Kindling boot splash: the ASCII art of
[`assets/splash.txt`](../../assets/splash.txt), black on white, centred,
with a block of `[*] <step> ........ <result>` rows that fill in live as the
boot gets through its steps.

## Font and layout

* A built-in 1-bit bitmap font, `font.h`: DejaVu Sans Mono **Bold**
  rasterized at 20 px with FreeType's monochrome hinting
  (`tools/gen-font.py`). One 12x24 cell per glyph (printable ASCII; the
  advance at 20 px is exactly 12 px), license in `LICENSE.DejaVu`.
* libkindle-eink keeps an identical copy, `kindle-cellfont.h`, for the
  graffiti sleep screen: after `make font` here, run `make -C
  ../libkindle-eink cellfont` (`make test-eink` fails while they differ).
* Why a bitmap and not the TTF at run time: pure black/white pixels, so a DU
  refresh (1-bit) shows exactly what GC16 shows; no FreeType, no font file
  and no libfreetype in the image needed for the splash; identical pixels
  wherever it is rendered. Bold, because its 2-3 px strokes stay crisp at
  212 dpi, and DejaVu rather than a console font (Terminus) because its `/`
  and `_` reach the cell edges, so the figlet banner joins up.
* The art is 58x35 characters: 696x840 px, at x=31, y=92 on the 758x1024
  panel (centred both ways). The text grid is strict: every character is
  drawn in its own cell (the host test reads every cell back as one glyph).
* `art.h` is generated from `assets/splash.txt` (`make art`; the test fails
  when it is stale). Buildroot builds this directory on its own, so both
  generated headers are committed.

## Boot steps

| Row | id | label | reported by | when |
|---|---|---|---|---|
| 1 | `kernel` | `kernel $(uname -r)` | kindling-splash itself | always `ok` |
| 2 | `storage` | `user storage` | emergency.sh | storage path picked (p4) |
| 3 | `rootfs` | `rootfs.ext3 @ <git>` | emergency.sh | image present (after updates/rollbacks) |
| 4 | `e2fsck` | `e2fsck` | emergency.sh | `clean` (rc 0), `fixed` (rc 1-3), `skipped` (no e2fsck) |
| 5 | `amazon` | `amazon stack` | emergency.sh | `gone`: gate job stopped (early) / services stopped (bridge) |
| 6 | `runit` | `runit stage 1` | /etc/runit/1 | its last line |
| 7 | `books` | `books` | /etc/sv/kindling-launcher/run | after `kindling-docimg boot`: its state, `mounted`, `folder` or `unavailable` (`failed`: no state) |
| 8 | `launcher` | `launcher` | /etc/sv/kindling-launcher/run | just before exec'ing the launcher |

A finished step shows its result, the first unfinished one a cursor `_`,
the ones after it are not shown yet (it reads like a boot log). A step that
was never reported but has a finished one after it shows `--` (an older
emergency.sh, or a boot without the switcher). `<git>` is the `git:` line
of `/etc/kindling-release`.

## IPC

```
kindling-splash                    draw (stage 1, background)
kindling-splash --step ID RESULT   record a step, update its row in place
kindling-splash -o splash.png      the initial state into a file (kindling-early-splash)
kindling-splash -t                 the current state as text
```

`-w` (draw and `--step`) waits for the panel update to finish before
exiting; `-F FB.pgm` uses a PGM file as the framebuffer (host tests).

* **Early/stock phase** (emergency.sh, stock busybox, our image not even
  mounted): `splash_step ID RESULT` only appends `ID=RESULT` to the exported
  `KINDLING_SPLASH_STEPS`. Stage 1 runs in the chroot, which cannot see the
  stock `/tmp`, but it inherits the environment from `in_root`. No file, no
  process, nothing that can fail or block.
* **Code Kindling phase**: the state lives in `/run/kindling/splash.state`
  (`id result` lines, written atomically), merged with the environment.
  Calls are serialized with `flock` on `splash.state.lock`, waited for at
  most 2 s (then exit 3, nothing done); `alarm(5)` ends a call that hangs
  anyway. Exit 1 at once without a framebuffer (QEMU). `--step` prints
  nothing; callers ignore the status.
* **In place, no flash**: each call renders the whole splash for the current
  state into memory and compares it with the framebuffer. If everything
  outside the step rows matches, the splash is up: only step rows that
  differ are written, one DU refresh per run of adjacent rows. Otherwise
  the draw mode paints everything with one GC16, and `--step` leaves the
  screen alone (it belongs to the launcher by then). The draw says which
  in `/run/kindling/boot.log`: `splash already up, N step row(s) updated
  (DU)` or `full redraw (GC16)`.

## The three boot paths

* **Early hook**: kindling-early-splash rendered `kindling/splash.png` (the
  initial state: `kernel ... ok`, `user storage ... _`) at the previous
  boot; the stock `eips -f -g` draws it ≈12.6 s. Stage 1's draw then finds
  its own picture and DU-refreshes rows 2-6 at once (storage to runit `_`),
  without a flash. If the PNG on screen is not exactly ours (old version,
  eips drew it differently), it falls back to one GC16.
* **Bridge** (`framework_ready`): the stock UI is on screen, so stage 1's
  draw is one GC16 with rows 1-5 done and `runit stage 1 ... _`.
* **QEMU / no framebuffer**: every call exits 1 at once; the boot does not
  notice.

Then `runit ok` (DU of rows 6-7), `books mounted` (DU of rows 7-8),
`launcher ok` (DU of row 8), and the launcher's first frame: one GC16 of
the home screen, drawn in memory over the splash (status bar, content and
nav bar tile the whole screen), with no blank screen in between.

## Verified on the device (2026-11-30)

* The stock `eips -f -g` leaves exactly our PNG's pixels in the
  framebuffer: after an early boot stage 1 logs `splash already up, 5 step
  row(s) updated (DU)`, with no second flash. If that ever changes, stage 1
  logs `full redraw (GC16)` instead: one extra flash, the picture is still
  right.

## Tests

`make test-splash` (`tests/splash/run.sh`, no FreeType needed) and
`tests/scripts/splash-steps.sh` (in `make test-scripts`). With
`SPLASH_PREVIEW_DIR=dir` the render test keeps preview PNGs of the early
splash, stage 1 and the final state.
