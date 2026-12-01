# kindling-launcher

`kindling-launcher` is the Code Kindling user interface for the Kindle
Paperwhite 2 (758x1024, 8bpp e-ink, touch). It draws a status bar,
a library (home) screen, Organize (shelves and books) and the settings
screens straight to the framebuffer with libkindle-eink. Tapping a book runs
kindling-reader (EPUB, PDF, CBZ, FB2, XPS) or KOReader (the rest).

It runs as the runit service `/etc/sv/kindling-launcher`. Logs go to stdout.

## Build and test

```sh
make                                      # host build
make CROSS_COMPILE=arm-linux-gnueabihf-   # cross build (or CC=... AR=...)
make test                                 # host unit tests + end-to-end loop test
make sanitize                             # same, under ASan + UBSan
make render                               # render every screen to tests/launcher/out/*.pgm/png
make install DESTDIR=$TARGET_DIR          # -> /usr/bin/kindling-launcher
```

- FreeType flags come from pkg-config. On a host without `freetype2.pc`, pass
  `FREETYPE_CFLAGS=-I.../freetype2 FREETYPE_LIBS="-L... -lfreetype"`.
- libkindle-eink is built in place by a sub-make. Run `make clean` when you
  switch between host and cross builds.
- The version string is compiled in from `git describe` (`KINDLING_VERSION=`
  overrides it).
- The code only uses glibc ≤ 2.20 APIs. Avoid `getrandom`, `reallocarray`,
  `explicit_bzero`, `memfd_create`, `copy_file_range` and `statx`.

Tests live in `tests/launcher/`:

| test | covers |
|---|---|
| `test_launcher` | string/size/uptime formatting, pagination, formats, powerd status parsing, `/proc/net/wireless`, settings.conf, library scan (depth, skips, symlinks, non-UTF-8, long names, limit), layout and hit testing |
| `test_koreader` | launch with a fake KOReader: argv/cwd/env, missing install, exec failure (127), signal, the exit-85 restart loop, crash.log trimming (before every start and after exit), removal of OTA leftovers |
| `test_reader_launch` | the routing table (`reader_handles`), launch with a fake kindling-reader: argv, exit codes 2/3, signal (139), exec failure (127), missing/non-executable binary, error texts |
| `test_wpa` | SHA-1, HMAC-SHA1, PBKDF2 (RFC 6070, IEEE 802.11i), SSID/PSK escaping, network blocks, conf de-duplication, wifi.txt parser, wpa_cli output parsers, cross-check against the host's `wpa_passphrase` |
| `test_wifi` | `kl_run()` (no shell, output capture, timeout, exec failure); wpa_cli command sequences and the full wifi.txt import, using the stubs in `stubs/` |
| `test_fsops` | path confinement (`..`, symlink escapes, protected `kindling/`), listing, New Folder naming, recursive delete |
| `test_system` | frontlight sources and priority, settings.conf + powerd restart, `sv` status/up/down, system info, boot flag, frontlight hit testing |
| `test_covercache` | the `kindling/covers/index` text format (parse, bad lines, wrong header, atomic save, find/put/rename/remove), PGM parsing and area-average gray scaling |
| `test_covers` | the cover scheduler with a fake helper: queue and preference, index matching by path+size+mtime, one helper at a time, 60 s timeout, helper exit 1/127 not stored, crash/timeout/exit 2 stored as `n`, pause/resume, prune rules (skipped on a truncated scan, an empty list or an unreadable `documents/`), `covers_forget` and shared keys, `hold_sort` |
| `test_loop.sh` | the real event loop. The whole launcher is linked against a mock-fb libkindle-eink and fed `struct input_event` through a FIFO. It checks the activity file, tap → kindling-reader (EPUB) / KOReader (MOBI) launch, the reader's "Cannot open book" dialog, Home search, background covers, suspend/wake lines and rescans, Organize (the shelves list, Move to… Unshelved, deleting one of two identical books keeps the shared cover, deleting a shelf keeps its non-book files, kindling/ never mentioned), and SIGTERM |

`render.sh` builds fixture storage, a fake sysfs and stub tools, then runs
`kindling-launcher --render-screens DIR` to dump every screen and dialog as
PGM (plus PNG when ImageMagick is installed) for visual review.

## Screen layout

```
+------------------------------------------+  0
| Code Kindling          WiFi  [bat] 87% 14:32 |  status bar, 40 px
+------------------------------------------+  40
| header (title, buttons)          64 px   |
| rows                             64 px   |  content
| ...                                      |
| [◀ Prev]      Page 1 / 3      [Next ▶]   |  pager, 64 px
+------------------------------------------+  960
|   Home   |  Organize  |  Settings        |  nav bar, 64 px
+------------------------------------------+  1024
```

Home (library) uses its own content layout (`kl_home_layout` in `layout.h`):

```
+------------------------------------------+  0
| status bar                       40 px   |
+------------------------------------------+  40
| shelf tabs (paged, arrows)       64 px   |
+------------------------------------------+  104
| search box (clear button at right) 64 px |
+------------------------------------------+  168
| [cover] [cover] [cover]                  |
| [cover] [cover] [cover]    3x3 grid      |
| [cover] [cover] [cover]    168..896      |
+------------------------------------------+  896
| [◀ Prev]      Page 1 / 3      [Next ▶]   |  pager, 64 px
+------------------------------------------+  960
| nav bar                          64 px   |
+------------------------------------------+  1024
```

- Every touch target is at least 60 px tall.
- Screen and page changes use a full GC16 refresh.
- Touch feedback (inverting the touched row or button) uses DU.
- The clock updates once a minute with a partial GL16 refresh of the status bar.
- Swipe left or up for the next page, right or down for the previous page.
  There are also on-screen Prev/Next buttons, so swiping is never required.

**Home** is the cover grid: every readable book under `/mnt/storage` and
`/mnt/storage/documents`, 3 x 3 tiles per page, in natural order (case
ignored, digits compared as numbers: "One Piece 2" before "One Piece 10").

- Formats: epub, pdf, cbz, cbr, djvu, txt, mobi/prc, fb2, azw, azw3, xps/oxps.
- Scanning goes up to 3 levels deep. Skipped: hidden entries, `*.sdr`, and the
  top-level `kindling/`, `system/`, `extensions/` and `koreader/` folders.
  Symlinks are not followed. The scan stops at 5000 books.
- A tile shows the cover, or a typographic cover (title and author) until a
  real one exists. Tap a tile to read the book.
- **Tabs**: All, then one tab per folder in `documents/` that holds books.
  `◂`/`▸` page through the tabs when there are many shelves.
- **Search**: the field at the top opens the on-screen keyboard; the grid is
  filtered by title/author/file name. Done shows the filtered grid, ✕ clears.
- **No Rescan button.** Home rescans by itself: on wake and when a book
  closes. A manual **Rescan** is in Organize.
- The list is never re-sorted while a dialog is open (a tile would move under
  your finger); the re-sort waits until it closes.

Covers are made in the background, see "Cover cache" below.

**Status bar**: battery percentage and level icon (with a bolt while
charging), WiFi bars, clock.

- Battery comes from powerd's status file if it is fresh (less than 10 minutes
  old). Otherwise it comes from
  `/sys/class/power_supply/max77696-battery/{capacity,status}`.
- WiFi comes from `wlan0` operstate plus `/proc/net/wireless`.

## Environment

All paths can be overridden, which is how the host tests and `render.sh` run
the launcher. Variable names shared with kindling-powerd have the same meaning
there.

| variable | default | |
|---|---|---|
| `KINDLING_STORAGE` | `/mnt/storage` | user storage root |
| `KINDLING_BOOTGOOD_MS` | `60000` | uptime required before "boot good" (tests) |
| `KINDLING_SYSROOT` | `""` | prefix for `/sys` and `/proc` reads |
| `KINDLING_STATUS` | `/tmp/kindling-status` | powerd status file |
| `KINDLING_FRONTLIGHT` | `/tmp/kindling-frontlight` | powerd frontlight control |
| `KINDLING_EVENTS` | `/run/kindling-events` | powerd events FIFO (created if missing) |
| `KINDLING_ACTIVITY` | `/run/kindling-activity` | touched on every gesture |
| `KINDLING_FONT` | `/usr/share/kindling/fonts/DejaVuSans.ttf`, then `/usr/share/fonts/dejavu/DejaVuSans.ttf` | UI font |
| `KINDLING_KOREADER` | `/opt/koreader` | KOReader install |
| `KINDLING_READER` | `/usr/bin/kindling-reader` | our reader binary |
| `KINDLING_WPA_CONF` | `<storage>/kindling/wpa_supplicant.conf` (falls back to `/etc/wpa_supplicant/wpa_supplicant.conf`, logged, if `<storage>/kindling` is missing) | the config wpa_supplicant uses (`/etc/sv/wpa_supplicant/run`) |
| `KINDLING_RELEASE` | `/etc/kindling-release` | version shown in Settings and `--version` (`git:` line), else the compile-time `KINDLING_VERSION` |
| `KINDLING_WPA_CLI` / `KINDLING_WPA_CTRL` / `KINDLING_WIFI_IFACE` | `wpa_cli` / `/var/run/wpa_supplicant` / `wlan0` | |
| `KINDLING_SV` / `KINDLING_SV_DIR` | `sv` / `/etc/sv` | runit control |
| `KINDLING_TOUCH_RANGE` | unset | `minx,maxx,miny,maxy` raw touch range override (calibration aid) |
| `KINDLING_DEBUG` | unset | log every gesture |
| `KINDLE_TOUCH_DEV`, `KINDLE_FB_DEV`, `KINDLE_TOUCH_SWAP_XY`/`INVERT_X`/`INVERT_Y` | | libkindle-eink (see its header) |

## Integration with kindling-powerd

- **Events FIFO.** The launcher opens it `O_RDWR|O_NONBLOCK`, so it never
  sees EOF, and polls it alongside the touchscreen.
  - `suspend` draws the graffiti sleep screen (GC16): the next slogan of
    `assets/sleep-slogans.txt`, a different one on every suspend; the
    rotation is shared with the reader (libkindle-eink README, "Sleep
    screen").
  - `wake` drops the touches that woke the device and redraws everything with
    GC16.
  - While KOReader runs, the FIFO isn't read. Queued lines are discarded once
    KOReader exits.
- **Activity file.** Touched (`utimensat`, created if missing) on every
  gesture.
- **Frontlight.** Settings writes `0..100` to the control file with an atomic
  rename. The current level comes from the status file's `frontlight=`, then
  the control file, then `/sys/class/backlight/max77696-bl`.
- **Sleep timeout.** Stored as `KINDLING_IDLE_TIMEOUT=<s>` in
  `/mnt/storage/kindling/settings.conf`, then `sv restart
  /etc/sv/kindling-powerd`. See follow-up 1.

## Settings

| row | action |
|---|---|
| WiFi | sub-screen (see WiFi below) |
| Frontlight | − / + in 10 % steps, or tap a bar segment. Only the row is redrawn (GL16). |
| Sleep after | cycles 5 min → 10 min → 30 min → Never |
| SSH | `sv up` / `sv down /etc/sv/dropbear`, after a confirmation before turning it off. This does not persist: dropbear starts again at the next boot. |
| USB file transfer | Explains why live USB mass storage of p4 is unsafe and offers **Reboot to stock** instead. See below. |
| System information | version, kernel, hostname, usb0/wlan0 IPv4, free space on storage, uptime, SSH state |
| Reboot | confirm, then a clean reboot (see below) |
| Boot to stock Kindle | confirm, remove `kindling/boot.flag`, sync, reboot |

**Why there is no live USB mass storage.** p4 is mounted at `/mnt/storage`,
and the running rootfs image `kindling/rootfs.ext3` is loop-mounted from it. If
a PC were given `g_mass_storage file=/dev/mmcblk0p4` at the same time, it
would write to the FAT behind Linux's back and corrupt both the filesystem and
the rootfs image. Use scp/SFTP, or boot to stock for USB.

**Reboot.** Code Kindling runs chrooted under the stock upstart, which stays
PID 1, so a plain `reboot` only signals upstart.

- If `/sbin/kindling-shutdown` is installed (the rootfs reboot wrapper), the
  launcher runs `/sbin/reboot`. That stops the runit services, and then stage
  3 runs `reboot -f`.
- Otherwise, or if the launcher is still alive 30 s later, it runs `sync`
  followed by `reboot -f`, and finally calls `reboot(2)`.

## Robustness

- Commands always run through `kl_run()` with argv arrays (no `system()`, no
  shell). Output is captured, stdin is `/dev/null`, and there is a hard
  timeout.
- Missing sysfs files, a missing `wpa_cli` or `sv`, empty or missing storage,
  very long names (clipped with an ellipsis) and non-UTF-8 names (shown as
  U+FFFD) are all handled. The host tests and the ASan render runs cover each
  of these.
- If the framebuffer or font is missing, the launcher logs, sleeps 5 s and
  exits, and runit restarts it.
- SIGTERM (`sv stop`) stops a running kindling-reader or KOReader and the
  cover helper before the launcher exits.
- If the touchscreen goes away, the launcher keeps running and reopens it
  every few seconds.
## Tapping a book

The format (by extension) decides which program opens the book:

| format | opened by |
|---|---|
| EPUB, PDF, CBZ, FB2, XPS (`xps`, `oxps`) | `/usr/bin/kindling-reader BOOK` |
| CBR, DJVU, MOBI/PRC, AZW, AZW3, TXT | KOReader |

If `kindling-reader` is missing or not executable, the launcher logs it and
uses KOReader instead. Both are started the same way: "Opening…" notice, the
touchscreen is closed, the program runs, then the framebuffer is mapped again,
the screen is fully redrawn and the touchscreen is reopened. Only KOReader gets
the exit-85 restart loop; the reader has no restart code.

If the reader exits non-zero, the "Cannot open book" dialog says
`kindling-reader could not open: <name>` plus a reason: exit 2 (damaged or
unsupported file, the reader opens the document before it touches the
display, so the launcher's "Opening…" screen is still up and gets redrawn),
exit 3 (display), 127 (can't exec), or a signal (128+n). A dialog
("KOReader failed to open: …") also appears when KOReader fails. There is no "Open with
KOReader" entry.

## KOReader

`scripts/fetch-koreader.sh` downloads the latest stable `koreader-kindlepw2-*.zip`
from GitHub, checks it against the sha256 GitHub publishes, and unpacks it into
`board/kindle/pw2/koreader/`. That directory is gitignored; post-build copies it
to `/opt/koreader`. Use the kindlepw2 build because it is soft-float and matches
the PW2's armel glibc userspace (`luajit` uses `/lib/ld-linux.so.3`).

Tapping a book runs `./luajit reader.lua <file>` in `/opt/koreader` (see
`koreader.h`). The release's `koreader.sh` is skipped on purpose. Almost
everything in it is there to pause and restore Amazon's stack, which doesn't
exist here:

- `stop lab126_gui`
- `lipc-set-prop` pillow and appmgrd
- `killall -STOP awesome cvm volumd`
- iptables rules
- the passcode file
- `/var/tmp` self-copies

What we keep from the wrapper: the exit-code-85 restart loop, `crash.log`, and
its environment variables. We add `KO_HOME=/mnt/storage/kindling/koreader` and
`KO_DONT_GRAB_INPUT=1` (so powerd still sees touches and the idle timer keeps
working). The touchscreen is closed while KOReader runs. Afterwards the
framebuffer is mapped again and the screen is fully redrawn. If KOReader is
missing, or exits non-zero, an error dialog is shown.

KOReader is a stopgap until our own reader replaces it, so we only keep it
from wasting resources:

- **crash.log** is cut to its last 500 KB before every start (including
  exit-85 restarts) and again after KOReader exits.
- **No input busy loop.** KOReader's Kindle input code reads power events
  from `lipc-wait-event` through a pipe. Without lipc, the pipe hit EOF and
  KOReader spun on it, logging "Polling for input events returned an error:
  32" (172,000 lines per session). `/usr/bin/lipc-wait-event` from
  `src/kindling-koreader-compat` blocks quietly instead (see its README).
  KOReader gets no suspend/resume events, which it doesn't need.
- **No OTA updates.** `post-build.sh` sets `hasOTAUpdates = no` in KOReader's
  Kindle device class, which removes the "Update" menu entry, the only way
  into the updater. Before each launch the launcher deletes what older images
  let the updater leave behind: zsync temp files `/opt/koreader/rcksum-*`
  (in the rootfs) and everything in `kindling/koreader/ota/`. The updates
  could never be applied, because only `koreader.sh` installs them.

To leave KOReader, use its menu: **☰ → Exit**.

## WiFi

These services make WiFi work:

- `/etc/sv/wpa_supplicant` loads `ath6kl_sdio` if `wlan0` is missing, then
  runs `wpa_supplicant -D nl80211,wext`.
- `/etc/sv/udhcpc` runs `udhcpc -f -i wlan0`, which keeps retrying until an
  association comes up and renews the lease itself. The launcher restarts it
  after switching networks.

**Settings → WiFi** shows the connection state, SSID and IP, the saved networks
(tap to connect, long-press to forget) and the scan results with signal and
security. Tap an open network to add and join it. A protected network brings
up instructions for adding it through `wifi.txt`, because there is no
on-screen keyboard yet.

### Adding a WPA network (`wifi.txt`)

Create `kindling/wifi.txt` on the storage, for example over scp to
`/mnt/storage/kindling/wifi.txt`:

```
# one block per network; a new ssid= line starts the next one
ssid=My Home
psk=my "secret" pass\word
hidden=1          # optional: hidden network (scan_ssid=1)
ssid=Cafe         # open network: no psk line
```

- A value runs to the end of the line, with surrounding blanks trimmed.
- Wrap a value in double quotes to keep leading or trailing blanks. The text
  between the outer quotes is taken literally; there are no escapes.
- `psk` must be 8–63 printable ASCII characters, or 64 hex digits for a raw PSK.
- `password=` works as an alias for `psk=`.

The launcher imports the file at startup and when you tap **Settings → WiFi →
Import**:

1. Every existing block with the same SSID is removed.
2. A new block is appended to `kindling/wpa_supplicant.conf` on the storage.
   wpa_supplicant runs with `-c` on the same file, so saved networks survive
   rootfs updates. The file is written atomically (tmp + rename). Mode 0600
   is requested, but vfat has no Unix permissions, so anyone with the USB
   drive can read it. It holds only `psk=<64 hex>`, never the passphrase.
   Delete the file to forget all networks; the next boot recreates it from
   the template (see docs/BUILD.md, "What survives an update").
3. `wifi.txt` is deleted, `wpa_cli reconfigure` runs, and udhcpc restarts.

If the file has an error, nothing changes, the file is kept, and the error
message names the bad line.

### Escaping (Review Focus 5)

Inside quotes, wpa_supplicant reads everything between the first and the last
`"` literally, so `\"` is **not** an escaped quote. To avoid that trap, the
launcher writes:

- `ssid="..."` only when the SSID is printable ASCII with no `"` or `\`.
  Otherwise it writes the hex form, for example `ssid=4d7920224e657422`.
- Never the passphrase itself. It writes `psk=<64 hex>`, computed with
  PBKDF2-HMAC-SHA1 (4096 rounds, the same as `wpa_passphrase`).

This is covered by the IEEE 802.11i and RFC 6070 test vectors, a cross-check
against the host's `wpa_passphrase`, and a check that real wpa_supplicant 2.11
parses the generated blocks.

## Organize

Organize replaces the old Files screen. It manages shelves and books, and only
ever lists books: never `kindling/`, system folders or non-book files.

```
| Shelves               [+ New shelf] [Rescan] |
|  Comics                          2 books ▸ |
|  Science Fiction                 3 books ▸ |
|  Unshelved                      11 books ▸ |

| [◀ Back]  Comics                   2 books |
| [ Rename ]     [ Delete ]     [ Select ]   |
| [cover] Krazy Kat 1922             19.1 MB |
|         Krazy Kat: The Complete Sunday …   |
```

- **Shelves** are the folders directly in `documents/` (books in their
  subfolders belong to them too), in natural order with their book counts.
  Empty shelves are listed here (Home hides them). **Unshelved** comes last:
  every other book the library scan finds. **Rescan** re-reads the storage
  (Home also rescans by itself on wake and when a book closes).
- **A shelf** lists its books with small covers, 9 per page: the file name
  without extension, the book's own title on a second, lighter line when it
  differs, and the size. Its bar has **Rename**, **Delete** and **Select**
  (Unshelved: **Select** only).
- **Tap a book**: **Move to…** (pick a shelf or Unshelved; Unshelved means
  `documents/`), **Rename** (the file name only, the extension is kept; Home
  keeps showing the book's own title when it has one) or **Delete** (asks
  first, with the title and size; also removes the book's cached cover and
  reading position, unless another copy of the same content still uses them).
- **Select** puts a checkbox on every row (tap anywhere on the row). The bar
  becomes **All on page**, **Move to…**, **Delete** and **Cancel**. Move and
  delete ask once for all selected books (delete shows the count and total
  size); failures are summed up in one message.
- **+ New shelf** and **Rename** use the on-screen keyboard. Names are
  trimmed. Empty names, `.`, `..`, the FAT-forbidden characters
  `\ / : * ? " < > |`, a trailing dot, a leading dot, a `.sdr` ending and names
  that clash with an existing entry (ignoring case) are refused with a
  one-line message.
- **Delete shelf** never deletes a book or any other file. Its books (with
  their KOReader `*.sdr` folders), from any depth, move to `documents/`. A
  name clash gets a suffix: `Vol 1 (2).epub`, `(3)`, … Nothing is skipped or
  overwritten. If other files are left, the folder stays and the message says
  so ("kept: 3 other files, see over scp").
- Moves never overwrite either: `Vol 1 (2).epub` on a clash, here too. The
  suffix is chosen free for both the book and its `.sdr`.
- **KOReader sidecars.** `Book.sdr` follows its book (move, rename, shelf
  delete) only when it is the book's own: not shared by stem (`Dune.epub` and
  `Dune.pdf` share `Dune.sdr`) and not holding another format's
  `metadata.<ext>.lua`. Such a sidecar stays in place. On delete an own sidecar
  is removed; from a shared one only the book's own `metadata.<ext>.lua` goes.
- A case-only rename (`strategy` to `Strategy`, `dune.epub` to `Dune.epub`)
  goes through a temporary hidden `.kl-rename-*` name, as FAT is
  case-insensitive. A power loss in between can leave that entry behind:
  rename it back over scp.

Every operation goes through `fsops.h`: it stays inside the storage, never
follows a symlink out, never crosses filesystems, never touches `kindling/`
(recognised by name and by identity, as FAT also matches `Kindling`), and
checks the target right before every `rename(2)`. Each change logs an
`organize: …` line and rescans the library.

## Cover cache

Covers live in `<storage>/kindling/covers/` (nothing is created unless
`<storage>/kindling` exists; without it every book gets a typographic cover).

- `index`: text file. First line `kindling-covers 1`, then one tab-separated
  line per book: key, state, size, mtime, title, author, path (relative to
  the storage root, last). State `c` = cover image ready, `n` = no cover
  (typographic). An unknown title or author is written as `""`. An entry
  matches a book only with the same path, size and mtime. Bad lines are
  skipped; the file is saved atomically and at least every 10 s while dirty.
- `<key>.pgm`: the cover, 150x200, 8-bit P5. `<key>.meta`: title, author,
  `cover=0|1`, written last (it marks the book done). The key identifies the
  book content, so identical copies share files.
- Books without an entry are queued. One `kindling-reader --cover BOOK DIR`
  helper runs at a time, at nice 19, only for formats the reader opens
  (others keep the typographic cover). Its MuPDF memory is capped at 96 MB
  (`KINDLING_READER_COVER_MB`, 16..1024).
- A helper that runs longer than 60 s is killed. The helper is also stopped
  (SIGTERM, then SIGKILL after 1 s) while a book is open, and the book is
  queued again at the front.
- Failures are stored as `n` and not retried until the file changes: a crash,
  a timeout, or exit 2 (book can't be read). Exit 1 or 127 (the helper can't
  run: bad arguments, exec failure) is not stored; the book shows the
  typographic cover and is retried at the next rescan.
- Cleanup (prune, once after each attach): index entries of books that are no
  longer listed and whose file is gone are dropped (an entry whose file still
  exists is kept), and cache files no listed or indexed book uses are
  deleted. Prune is skipped when the scan was truncated (5000 books), the
  list is empty, or `documents/` can't be read. Reading positions
  (`kindling/reader/<key>.pos`, `.pages`) are also kept when the scan was
  truncated.
- Deleting the `covers/` folder is safe: covers are rebuilt.

## Follow-ups for other components

1. **kindling-powerd run script** (not owned here): source the settings file
   so the sleep timeout takes effect:
   ```sh
   [ -f /mnt/storage/kindling/settings.conf ] && . /mnt/storage/kindling/settings.conf
   export KINDLING_IDLE_TIMEOUT
   ```
   The launcher only ever writes numeric values there.
2. **post-build.sh**:
   - Install `/usr/bin/kindling-launcher` (`make install DESTDIR=$TARGET_DIR`
     with the Buildroot cross toolchain and Buildroot's freetype).
   - Install the DejaVuSans font to `/usr/share/kindling/fonts/`.
   - Copy `board/kindle/pw2/koreader/` (fetched by `scripts/fetch-koreader.sh`)
     to `/opt/koreader`.
   - Copy the AR6003 WiFi firmware from `board/kindle/pw2/stock-firmware`
     (`opt/ar6k/...`, `lib/firmware/...`) to the same paths in the rootfs.
   - Enable the new services `wpa_supplicant` and `udhcpc` in `/etc/service`.
     The launcher service is already auto-enabled.
   - Make sure busybox `udhcpc` and `/usr/share/udhcpc/default.script` are in
     the image.
3. **KOReader home folder**: KOReader's Kindle build hard-codes
   `home_dir=/mnt/us`. A `/mnt/us -> /mnt/storage` symlink in the rootfs
   overlay would make its own file browser and `EXT_FONT_DIR` defaults work.
4. **KOReader OTA updates** are disabled (see KOReader above). Update
   KOReader by re-running `scripts/fetch-koreader.sh` and rebuilding the
   rootfs. post-build fails if a new release changed the `hasOTAUpdates` line.
5. **libkindle-eink** (note, not a bug): `kindle_touch_read_timeout(t, 0, …)`
   returns before ever reading the fd, so "non-blocking" reads need a
   timeout of at least 1 ms. The launcher uses 1 ms.

## On-device test checklist

Build with the cross toolchain, deploy, and check each item:

- [ ] **Boot.** The home screen appears and lists books from
  `/mnt/storage/documents`. The status bar shows battery and clock, and the
  clock advances every minute without a full flash.
- [ ] **Touch.** Taps land where expected: tap the corners and the nav bar. If
  they don't, set `KINDLE_TOUCH_SWAP_XY`/`INVERT_*` or `KINDLING_TOUCH_RANGE`
  in the run script (`KINDLING_DEBUG=1` logs each gesture).
- [ ] **Pagination.** Swipe left/right and Prev/Next. Rows highlight on tap (DU).
- [ ] **KOReader.** Open an EPUB, a PDF and a CBZ. Leave via ☰ → Exit. The
  launcher redraws fully. Then check:
  - The KOReader settings and history are in
    `/mnt/storage/kindling/koreader/`.
  - `crash.log` doesn't mention lipc failures that break reading. It shows
    one `lipc-wait-event: Code Kindling stand-in` line per start and no
    `Polling for input events returned an error` lines. `top` shows
    `luajit` near 0 % CPU while idle on a page.
  - The menu has no "Update" entry. `kindling/koreader/ota/` and
    `/opt/koreader/rcksum-*` are empty or gone after a launch.
  - The powerd idle timer still sees touches while reading
    (`KO_DONT_GRAB_INPUT=1`).
  - KOReader's frontlight control does nothing without lipc (expected). Use
    the launcher's setting.
- [ ] **KOReader missing.** Run `mv /opt/koreader /opt/koreader.off`, tap a
  book, and check that the error dialog appears and the launcher returns to
  home. Move it back afterwards.
- [ ] **Rotation.** Rotate inside KOReader, then exit. The launcher comes back
  in portrait; if not, KOReader isn't restoring fb rotation on exit.
- [ ] **Suspend.** Press power. The sleep screen appears and the device
  suspends. Press power again: a full redraw follows. Check the idle suspend
  as well.
- [ ] **WiFi service.** Run `sv status wpa_supplicant`. `wlan0` exists, so
  `ath6kl_sdio` loaded and the firmware was found (check `dmesg`).
- [ ] **WiFi import.** Put `kindling/wifi.txt` with `ssid=` and `psk=` on the
  storage, restart the launcher, and check:
  - The "Imported" dialog appears and `wifi.txt` is deleted.
  - `wpa_cli status` shows `COMPLETED`.
  - `ip addr show wlan0` has an address from udhcpc.
  - `ping -c1 8.8.8.8` works, and SSH works over WiFi.
- [ ] **Special-character PSK (Review Focus 5).** Use an AP with SSID
  `My "Net"` and PSK `pa"ss\word`. The conf shows `ssid=4d79...` and
  `psk=<64 hex>`, and the device connects.
- [ ] **Scan.** In Settings → WiFi, tap Scan. Tap an open network and it
  connects. Long-press a saved network to forget it.
- [ ] **Covers.** After copying 20 new EPUB/PDF/CBZ books over scp and waking
  the device, Home appears at once with typographic tiles; real covers replace
  them one tile at a time (GL16, no full flash); `top` shows
  `kindling-reader --cover` at nice 19, one at a time.
- [ ] **Formats without MuPDF.** MOBI/AZW3/DJVU/CBR/TXT get typographic
  covers; tapping them still opens KOReader.
- [ ] **Broken book.** A truncated EPUB and a renamed `.jpg` -> `.pdf` get
  typographic covers; Home never freezes.
- [ ] **Order and tabs.** "One Piece 2" before "One Piece 10"; one tab per
  folder in `documents/` with books; `◂`/`▸` appear with many shelves.
- [ ] **Search.** Typing feels immediate (only the key and the field flash),
  the strip updates after a pause, Done shows the filtered grid, ✕ clears.
- [ ] **Rescan.** A book copied over scp while the device sleeps shows up
  after wake; one copied while reading shows up after closing the book.
- [ ] **Organize.** Create, rename (case-only too), delete a shelf; move,
  rename, delete a book (its KOReader `.sdr` follows); Select -> Move/Delete;
  the scp view (`ls /mnt/us/documents`) matches; a shelf with a `.jpg` in it is
  kept with the "kept: ... see over scp" message. `kindling/` never appears.
- [ ] **Case-only rename on FAT.** Rename a shelf `strategy` -> `Strategy` and
  a book `dune.epub` -> `Dune`: both succeed (no "name taken"), the new case
  shows over scp, the book's `.sdr` follows, nothing hidden is left behind. A
  power loss in the middle of such a rename can leave a hidden `.kl-rename-*`
  entry; if you ever see one, rename it back over scp.
- [ ] **`Kindling` at the root.** Create a folder named `Kindling` (or
  `KINDLING`) at the storage root over scp: it is still treated as `kindling/`
  (Organize refuses it, never lists or deletes it).
- [ ] **Keyboard.** Every key reachable, ⇧ one-shot, `?123`/`ABC`, ⌫ removes
  one character; touch lands on the key under the finger at the screen edges.
- [ ] **Frontlight.** Use −/+ and the segments. Brightness follows, and
  `/tmp/kindling-frontlight` updates.
- [ ] **Sleep after.** Cycle it and check that `settings.conf` updates. After
  follow-up 1, the timeout is honoured.
- [ ] **SSH.** Toggle off, and new SSH connections are refused. Toggle on,
  and they work again.
- [ ] **System information.** It shows the correct usb0/wlan0 IPs, free
  space, uptime and kernel `3.0.35-lab126`.
- [ ] **Reboot.** It goes through stage 3, and Code Kindling comes back.
- [ ] **Boot to stock.** The stock Kindle UI starts. Re-create
  `kindling/boot.flag` over USB, reboot, and Code Kindling is back.
- [ ] **USB file transfer.** The row shows the warning and only offers a
  reboot to stock.
- [ ] **Memory.** Launcher RSS with 500 books stays under 30 MB (well under the
  userspace budget); the helper's VmHWM (`grep VmHWM /proc/<pid>/status` while
  it runs) on the owner's largest PDF is noted and stays below the 96 MB cap
  (`KINDLING_READER_COVER_MB`).

## Boot good (boot-loop guard)

`bootgood.c`: the dual-boot switcher (`scripts/emergency.sh`) increments
`<storage>/kindling/boot.attempts` on every boot and falls back to stock
after 3. The launcher is the only thing that clears it: once this process
has run for 60 s (monotonic; `KINDLING_BOOTGOOD_MS` overrides), the EPDC has
reported a full refresh complete, and a touch gesture has arrived, it
deletes `boot.attempts` and `update.trial` (keeps a freshly deployed image)
and syncs. A failed delete is retried 10 s later. Unit test:
`tests/launcher/test_bootgood.c`; the event-loop test checks it end to end.
