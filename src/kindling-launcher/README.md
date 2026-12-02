# kindling-launcher

`kindling-launcher` is the Code Kindling user interface for the Kindle
Paperwhite 2 (758x1024, 8bpp e-ink, touch). It draws a status bar,
a library (home) screen, Organize (shelves and books) and the settings
screens straight to the framebuffer with libkindle-eink. Tapping a book runs
kindling-reader (EPUB, PDF, CBZ, FB2, XPS); books in other formats stay listed
but can't be opened yet (`docs/BACKLOG.md`).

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
| `test_launcher` | string/size/uptime formatting, pagination, formats, powerd status parsing, `/proc/net/wireless`, settings.conf, library scan (depth, skips, symlinks, non-UTF-8, long names, limit), book order (read first by recency, then newest; `.pos` read times; a folder named after the book is not a read), layout and hit testing |
| `test_reader_launch` | the routing table (`reader_handles`), launch with a fake kindling-reader: argv, exit codes 2/3, signal (139), exec failure (127), missing/non-executable binary, error texts |
| `test_wpa` | SHA-1, HMAC-SHA1, PBKDF2 (RFC 6070, IEEE 802.11i), SSID/PSK escaping, network blocks, conf de-duplication, wifi.txt parser, wpa_cli output parsers, cross-check against the host's `wpa_passphrase` |
| `test_wifi` | `kl_run()` (no shell, output capture, timeout, exec failure); wpa_cli command sequences and the full wifi.txt import, using the stubs in `stubs/` |
| `test_fsops` | path confinement (`..`, symlink escapes, protected `kindling/`), listing, New Folder naming, recursive delete |
| `test_system` | frontlight sources and priority, settings.conf + powerd restart, `sv` status/up/down, system info, boot flag, frontlight hit testing, device name (the `tests/devname-cases.txt` table, fallbacks, hostname + udhcpc restart, Airplane mode) |
| `test_covercache` | the `kindling/covers/index` text format (parse, bad lines, wrong header, atomic save, find/put/rename/remove), PGM parsing and area-average gray scaling |
| `test_covers` | the cover scheduler with a fake helper: queue and preference, index matching by path+size+mtime, one helper at a time, 60 s timeout, helper exit 1/127 not stored, crash/timeout/exit 2 stored as `n`, pause/resume, prune rules (skipped on a truncated scan, an empty list or an unreadable `documents/`), `covers_forget` and shared keys, `hold_sort`, the read-recency order (`.pos`, `covers_opened`) |
| `test_setconf` | settings.conf value kinds (quoting, validation), the file helpers, the `kl_setting_*` wrappers |
| `test_network` | the Network group's pure logic (`netcfg.c`) |
| `test_clock` | the time zone table, the current zone from settings.conf, the "Last synced" label, the battery page's sysfs probe |
| `test_sleepprefs` | sleep screen style, owner line, cover choice, `last-book`, the Reading defaults file |
| `test_sysupd` | background jobs (`kl_job_*`), update checks and staging, the scripts list, log tails |
| `test_textwrap` | text sanitizing and wrapping |
| `test_bootgood` | the boot-loop counter rules (see "Boot good") |
| `test_loop.sh` | the real event loop. The whole launcher is linked against a mock-fb libkindle-eink and fed `struct input_event` through a FIFO. It checks the activity file, tap → kindling-reader (EPUB) launch, a MOBI tap → "MOBI books can't be opened yet" with nothing run, the reader's "Cannot open book" dialog, Home search, background covers, suspend/wake lines and rescans, Organize (the shelves list, Move to… Unshelved, deleting one of two identical books keeps the shared cover, deleting a shelf keeps its non-book files, kindling/ never mentioned), and SIGTERM |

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
| Home | Get Books | Organize | Settings  |  nav bar, 64 px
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

Get Books uses `kl_gb_layout`: the search row (64 px) under the status bar,
result rows of `KL_GB_ROW_H` (104 px, 7 per page on 758x1024, the row's
button `KL_GB_BTN_W` = 200 px at the right) and the pager above the nav bar.

The nav bar has four buttons of about 190 px each (centres x = 94, 284, 473,
663 on the 758 px screen).

- Every touch target is at least 60 px tall.
- Screen and page changes use a full GC16 refresh.
- Touch feedback (inverting the touched row or button, rounded) uses DU.

**Look.** Every screen uses the on-screen keyboard's visual language, from
shared helpers in `ui.c` (`ui_button_on`, `ui_tray`, `ui_pill`,
`ui_row_rule`, `ui_header_rule`, `ui_nav`) over libkindle-eink's
`kindle_fb_key` and `KINDLE_UI_*` constants:

- Buttons are keys: 7 px rounded corners, a 1 px black outline, drawn
  `KL_BTN_H` (52 px) tall centred in their (taller) touch rect, centred
  `font_m` label. White = plain; black with a white label = primary (the
  confirming button of a dialog) or selected; mid-gray (`0xBB`) = secondary
  (Back, Cancel, Select mode's Cancel).
- Action bars are light-gray trays (`0xDD`, a hairline on top) with white
  keys: the nav bar (the active screen a black key), Organize's shelf bar,
  WiFi's Scan / Import / Refresh, Settings' Reboot / Boot to stock.
- Home's shelf tabs: the selected one a black pill, the others plain labels.
- Headers and the status bar end in a 1 px gray rule; list rows are white
  with light hairlines (`0xCC`), values in gray, chevrons right-aligned.
- Dialogs (`ui_confirm`, `ui_message`, `ui_choose`) are rounded white cards
  with a 1 px outline over a gray scrim (the screen faded to `0x66..0xBB`);
  showing one is a full-screen GC16 and the caller redraws everything after.
- Gray is never pushed with DU, except as the transient press flash (gray
  inverts to dark, shown black, and the screen is redrawn after): rows and
  controls with gray (Back, trays, the nav bar) change under GL16/GC16; DU
  paths (text fields, check boxes, `set_busy`) draw black and white only.
- The clock updates once a minute with a partial GL16 refresh of the status bar.
- Swipe left or up for the next page, right or down for the previous page.
  There are also on-screen Prev/Next buttons, so swiping is never required.

**Home** is the cover grid: every readable book under `/mnt/storage` and
`/mnt/storage/documents`, 3 x 3 tiles per page. **Order** (every tab, search
results and Organize's book lists):

1. Books you have opened, most recently read first. Opened = kindling-reader
   kept a position (`kindling/reader/<key>.pos`; its mtime is the read time).
   Finished books are not told apart (the `.pos` doesn't know the book's
   length; see `docs/BACKLOG.md`).
2. Every other book, newest file first (its mtime: when it was copied on).

Ties go by natural order of the shown title (case ignored, digits compared as
numbers: "One Piece 2" before "One Piece 10"). A closed book is first on Home
right away: the rescan after it re-reads the read times (a few `stat` calls
per book; the key computed for `last-book` stands in if the cover scheduler
hadn't keyed the book yet).

- Formats: epub, pdf, cbz, cbr, djvu, txt, mobi/prc, fb2, azw, azw3, xps/oxps.
- Scanning goes up to 3 levels deep. Skipped: hidden entries and the
  top-level `kindling/`, `system/` and `extensions/` folders.
  Symlinks are not followed. The scan stops at 5000 books.
- A tile shows the cover, or a typographic cover (title and author) until a
  real one exists. Tap a tile to read the book.
- **Tabs**: All, then one tab per folder in `documents/` that holds books.
  `◂`/`▸` page through the tabs when there are many shelves.
- **Search**: the field at the top opens the on-screen keyboard; the grid is
  filtered by title/author/file name. Done shows the filtered grid, ✕ clears.
- **No Rescan button.** Home rescans by itself: on wake and when a book
  closes. A manual **Rescan** is in Organize.
- The list is never re-sorted in the background (a new title or read time
  from the cover scheduler) while a dialog is open or an Organize shelf is
  shown (a row would move under your finger); the re-sort waits until it
  closes.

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
| `KINDLING_MONO_FONT` | `/usr/share/fonts/dejavu/DejaVuSansMono.ttf` | monospace text view (Credits); falls back to the UI font |
| `KINDLING_READER` | `/usr/bin/kindling-reader` | our reader binary |
| `KINDLING_READER_FONTS` | `/usr/share/kindling/fonts/reader` | reader fonts, for the Reading group's sample |
| `KINDLING_SSH_MODEFILE` | `/run/kindling/ssh-mode` | dropbear's login mode, written by its run script |
| `KINDLING_WPA_CONF` | `<storage>/kindling/wpa_supplicant.conf` (falls back to `/etc/wpa_supplicant/wpa_supplicant.conf`, logged, if `<storage>/kindling` is missing) | the config wpa_supplicant uses (`/etc/sv/wpa_supplicant/run`) |
| `KINDLING_RELEASE` | `/etc/kindling-release` | version shown in Settings and `--version` (`git:` line), else the compile-time `KINDLING_VERSION` |
| `KINDLING_WPA_CLI` / `KINDLING_WPA_CTRL` / `KINDLING_WIFI_IFACE` | `wpa_cli` / `/var/run/wpa_supplicant` / `wlan0` | |
| `KINDLING_SV` / `KINDLING_SV_DIR` | `sv` / `/etc/sv` | runit control |
| `KINDLING_HOSTNAME_CMD` | `hostname` | applies a new device name (Settings → Device) |
| `KINDLING_USB_STATE` | `/run/kindling-usb` | the usb service's state (`mode=`, `link=`, `medium=`); missing = Network, no link |
| `KINDLING_DOCIMG_STATE` | `/run/kindling-docimg` | kindling-docimg's state (`state=`, `reason=`, `size_mb=`, `free_mb=`); missing = `folder` |
| `KINDLING_USBFILES` | `/usr/sbin/kindling-usbfiles` | `attach` / `detach` / `status` of the books drive |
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
  - `usb` (written by the usb service after every change of
    `/run/kindling-usb`): the state is re-read, see "USB file transfer".
  - While a book is open in the reader, the FIFO isn't read. Queued lines
    are discarded once the reader exits (the USB state is re-read anyway).
- **Activity file.** Touched (`utimensat`, created if missing) on every
  gesture.
- **Frontlight.** Settings writes `0..100` to the control file with an atomic
  rename. The current level comes from the status file's `frontlight=`, then
  the control file, then `/sys/class/backlight/max77696-bl`.
- **Sleep timeout.** Stored as `KINDLING_IDLE_TIMEOUT=<s>` in
  `/mnt/storage/kindling/settings.conf`, then `sv restart
  /etc/sv/kindling-powerd`; its run script reads the value (digits only) at
  start.

## Settings

Settings opens on one screen of six groups, each showing a summary of its
current values, plus **Reboot** and **Boot to stock Kindle** at the bottom
(plan: `docs/plans/2026-12-01-settings.md`). Tapping Settings in the nav bar always
returns to this main screen. Each group is one screen (Back header, at most 10
rows of 80 px, no paging) implemented as a `set_group_t` in its own
`set_<group>.c` (`setgroup.h`); `settings.c` only draws the main screen and
dispatches. Log lines: `settings: main`, `settings: group <Name>`, then
`settings: <group>: <what>` for each action.

Values live in `<storage>/kindling/settings.conf`, written only through
`kl_setting_set` (`setconf.h`): `KL_VAL_WORD` values unquoted, time zones and
free text (`KL_VAL_TZ`, `KL_VAL_TEXT`) single-quoted with `'` as `'\''`, so the
file stays valid shell. Run scripts read it only through
`/usr/sbin/kindling-setting NAME [DEFAULT]`, which prints a value only if it
is made of `[A-Za-z0-9_.,:+<>/-]` (else DEFAULT) and never evaluates it.

Long text (logs, script output, credits) is shown by `ui_text_view`
(`textview.c`): a full-screen paged view with ◀ ▶ and left/right swipes.
Credits use `ui_text_view_mono`: lines are never reflowed (ASCII art) and are
drawn in DejaVu Sans Mono at the largest size <= 20 px where the widest line
fits (keep CREDITS.txt lines <= 60 columns: 20 px, 35 lines per page).

### Network

Every toggle shows the **saved** choice and writes `settings.conf` (`kl_setting_set`)
**before** applying it; the run scripts read the same keys at every start through
`/usr/sbin/kindling-setting`, so each choice survives a reboot.

| row | key (default) | action |
|---|---|---|
| WiFi | | sub-screen (see WiFi below). Greyed, value "Airplane mode" and inert while Airplane mode is on. |
| SSH | `KINDLING_SSH` (1) | detail = what dropbear is doing (`key-only, WiFi+USB`, `USB only, password`, `not running`, `still running`; `+USB` dropped unless USB usage is Network). Off (after a confirmation): save, then `sv down /etc/sv/dropbear`; on: save, `sv up`. `etc/sv/dropbear/run`: `0` → `sv down .` + `sleep 600`. |
| USB usage | `KINDLING_USB_MODE` (`network`) | `ui_pick` of Network / Files / Nothing (`network\|files\|none`): save, then `sv restart /etc/sv/usb`. Files is refused (message with kindling-docimg's `reason=`, or "Your books aren't in the books image yet; restart the Kindle to move them.") unless the docimg state is `mounted`; nothing is saved then. |
| Internet over USB | `KINDLING_USB_INET` (0) | detail = usb0's address · `host answers` / `host silent` (one `$KINDLING_PING -c 1 -W 1 192.168.15.201` when the group opens, only if usb0 has an address), or `cable not connected`. Save, then `$KINDLING_USBINET apply`. Greyed out and inert (detail `USB usage is Files` / `… Nothing`) unless USB usage is Network. |
| (text) | | the host command, below |
| Airplane mode | `KINDLING_AIRPLANE` (0) | save, then `$KINDLING_AIRPLANE_CMD on\|off`. The status bar shows ✈ instead of the WiFi bars. |

Summary: `WiFi: <ssid>` / `Airplane mode` / `Not connected` / `Off`, then `· SSH on|off` (the saved choice).

Scripts (rootfs overlay):

- `/usr/sbin/kindling-usbinet apply` (idempotent): with `KINDLING_USB_INET=1`, an address on usb0
  and **none on wlan0** (WiFi wins): `route add default gw 192.168.15.201 dev usb0` (unless
  `route -n` has it) and `${KINDLING_RESOLV:-/etc/resolv.conf}` = `# kindling-usbinet`,
  `nameserver 192.168.15.201`, `nameserver 1.1.1.1`. Otherwise that route is deleted and the
  resolver file removed only if it is ours. Run by the launcher, by `etc/sv/usb/run` (Network mode) every
  30 s, and by `etc/wpa_supplicant/action.sh` on CONNECTED/DISCONNECTED (the 30 s pass also
  covers a WiFi lease that arrives after CONNECTED).
- `/usr/sbin/kindling-airplane on|off`: on = `sv down` udhcpc, wpa_actions, wpa_supplicant,
  `ifconfig wlan0 down`, `rmmod ath6kl_sdio`; off = `sv up` wpa_supplicant (its run script loads
  the driver), wpa_actions, udhcpc. `etc/sv/{wpa_supplicant,wpa_actions,udhcpc}/run` stay down
  (`sv down .` + `sleep 600`) while `KINDLING_AIRPLANE=1`, also at boot.

Host command to share a Linux computer's connection (also shown on the screen); the computer's
usb0 side must have 192.168.15.201/24 (see the `usb` service):

    sudo sysctl -w net.ipv4.ip_forward=1
    sudo iptables -t nat -A POSTROUTING -s 192.168.15.0/24 -j MASQUERADE

WiFi password entry: tapping an unsaved WPA/WPA2 network (WPA2/WPA3 transition counts; WEP,
EAP and SAE-only are refused) opens the keyboard (8–63 characters, or 64 hex digits). The
PBKDF2 key is sent with `wpa_cli` (`add_network`, `set_network ssid/key_mgmt WPA-PSK/psk`,
`select_network`), never the passphrase, and `save_config` runs only after `wpa_state=COMPLETED`
for that SSID within 20 s. Otherwise `remove_network` + `reconfigure` (re-enables the saved
networks `select_network` disabled), and "Couldn't connect — check the password" offers Retype.
Tapping the connected network offers Forget / Close; long-press Forget stays.

Log lines: `settings: network: ssh on|off`, `usb internet on|off`, `usb mode <m>`,
`usb mode files refused (<docimg state>)`, `airplane on|off`,
`wifi add|saved|failed|forget <ssid>`. Test hooks: `KINDLING_PING`, `KINDLING_USBINET`,
`KINDLING_AIRPLANE_CMD`, `KINDLING_USB_IFACE` (render uses `lo`).

### Display

| row | action |
|---|---|
| Frontlight | − / + in 10 % steps, or tap a bar segment. Only the row is redrawn (GL16). |
| Sleep screen | cycles Graffiti → Book cover → Blank, written as `KINDLING_SLEEP_SCREEN=graffiti\|cover\|blank` to `settings.conf` (row redrawn, GL16). Book cover reads " · none saved yet" while the last book has no saved cover. |

Summary: `Light 40% · Graffiti`.

**The sleep screen** (`sleepscreen.c` over the pure `sleepprefs.c`, both also
compiled into kindling-reader; `ui_draw_sleep` here, `show_sleep` in the
reader) reads `settings.conf` and `<storage>/kindling/last-book` at suspend
and draws:

- **Graffiti**: the next slogan of the shared rotation (libkindle-eink).
- **Book cover**: `<storage>/kindling/covers/<key>-sleep.pgm`, a 758×1024
  PGM drawn 1:1 (`kindle_sleep_draw_pgm`), of the book open in the reader,
  else of the last book opened (`last-book`: path and key, written by
  `open_file` before it starts the reader). kindling-reader saves
  that file the first time it opens a book (`--sleep-cover` helper, after the
  page counter); nothing is rendered at suspend time. No such file: graffiti.
  `covers_forget` and the cache prune delete it with the book's other cache
  files.
- **Blank**: white.

Every style ends with the owner band when an owner field is set (see Owner).
The log says `sleep: <style>` (+ ` + owner`). Render shots: `sleep` (the
fixture's real settings), `sleep-graffiti`, `sleep-cover`, `sleep-blank`,
each also `-owner`.

### Reading

Writes the reader's own `<storage>/kindling/reader/settings.conf`, one key at
a time (`kl_conf_file_set`: the other keys stay; the reader rewrites the file
with all three values it loaded, so neither writer drops the other's keys).
`<storage>/kindling/reader` is created if missing.

| row | action |
|---|---|
| Text size | − / + over the reader's ladder (`rd_size_px`, 28…52 px), value `Size N` (1…6); `SIZE=<0..5>`. |
| Typeface | cycles Literata ↔ Inter; `FACE=literata\|inter`. |
| (sample) | "The quick brown fox…" in `$KINDLING_READER_FONTS/<Face>-Regular.ttf` at the size (loaded on a change, freed on Back); the UI font with "(font missing)" if it can't be loaded. Redrawn with the changed row (GL16). |
| Full refresh every | cycles 1, 3, 6, 10, 20 pages, Never (`kl_full_every_next`); `FULL_EVERY=<n>`, `0` = never. Unset reads as 6, the reader's default; `KINDLING_READER_FULL_EVERY` still overrides it. |
| Book languages | `English, Spanish` › — a nested screen (Back returns to Reading) with one On/Off row per language Get Books can ask for (English, Spanish, French, German, Italian, Portuguese: `fk_book_langs[]`). A tap saves at once: `KINDLING_BOOK_LANGUAGES='en,es'` in `settings.conf` (codes in table order, `KL_VAL_TEXT`). Turning off the last ticked language is refused ("Keep at least one language."). Logs `settings: reading: languages <codes>`. |
| Sources | `7 of 8 on` › — a nested screen with one On/Off row per Get Books source (`fk_sources[]`, detail `Search`, `Browse only`, or `Off by default · papers` for arXiv). A tap saves at once to `<storage>/kindling/sources.txt` (`fk_sources_save`: `<id> on\|off` lines, written to `.tmp` then renamed). Logs `settings: reading: source <id> on\|off`. |

Summary: `Size 3 · Literata · 6 pp`. The reader reads the file when it opens
a book, so a change applies to the next book opened.

The first time Book languages or Sources opens with its key / file missing
(and `<storage>/kindling` there), the presets are written (`en,es`; every
source on except arXiv). They are never overwritten after that; Get Books
writes the same presets when its tab opens first. `kindling-fetch` reads a
missing file or id as the default. Neither screen runs `kindling-fetch`.

### Device

| row | value | action |
|---|---|---|
| Battery | `82% · Charging` › | battery page (below) |
| Time zone | city › | picker of ~34 cities (paged, ◀ ▶ and swipes) → `KINDLING_TZ='<POSIX rule>'`, then `setenv TZ` + `tzset` and the status bar |
| Network time | On / Off | writes `KINDLING_NTP=1/0`, then `sv up/down /etc/sv/ntp` |
| Sync now | `Last synced 14:02` / `3 Dec` / `Never synced` | `$KINDLING_NTP_SYNC` (`/usr/sbin/kindling-ntp-sync`, 40 s) → "Clock set" or "Couldn't reach the time server (needs WiFi or internet over USB)" |
| Sleep after | `10 min` | cycles 5 min → 10 min → 30 min → Never |
| Device name | `kindling` › | text entry → sanitised (`kl_devname_sanitise`) → `KINDLING_DEVICE_NAME=<name>`, then `$KINDLING_HOSTNAME_CMD NAME` (`hostname`) and, unless Airplane mode is on, `sv restart /etc/sv/udhcpc`; "Saved as …; the USB name updates after restart" |

Summary: battery, clock and zone, `82% · 14:05 CET`.

**Battery page** (Back returns to Device, a tap elsewhere refreshes): Charge,
Status, Charger (powerd's `charger_online`), Voltage, Current, Temperature,
Cycles, Health (`charge_full / charge_full_design`, only when 10–120 %), from
`$KINDLING_SYSROOT/sys/class/power_supply/max77696-battery`; missing fields are
left out. The PW2's max77696 driver does not use the sysfs ABI units: it
reports mV, mA and °F (and a junk `charge_full_design`, so no Health row);
`kl_battery_rows` tells the two apart by magnitude.

**Device name.** One name for the hostname, the DHCP hostname udhcpc sends
to the WiFi router (`-x hostname:$(hostname)`) and the USB product string
(g_ether `iProduct`, manufacturer `Code Kindling`). The rule, shared with
`/usr/sbin/kindling-devname -s` (cases in `tests/devname-cases.txt`):
lowercase; spaces and `_` → `-`; anything not `[a-z0-9-]` dropped; `-` runs
collapsed and trimmed; at most 63 bytes; empty → `kindling`. The row shows
`sys_devname_get`: the setting (if `kindling-setting` would accept it), else
`/etc/hostname`, else `kindling`, the same fallbacks as the helper. runit
stage 1 sets the hostname from `kindling-devname` after mounting storage;
g_ether is never reloaded, so the USB name changes after a restart. Log line:
`settings: device: name <name>`.

**Clock in the image.** Time zones are POSIX TZ rules (no zoneinfo in the
image); cities that share a zone use equivalent spellings (Paris
`…M3.5.0/2…`) so each rule maps back to one city. The RTC (`/dev/rtc0`,
max77696) is kept in UTC. runit stage 1 runs `hwclock -s -u` only when the
clock is unset (year < 2025); stage 2 reads `KINDLING_TZ` with
`kindling-setting` (default `UTC0`) and starts `runsvdir` with `TZ`, so every
service and the launcher (and the reader it starts) get it; the launcher sets
nothing at startup. The `ntp` service: `KINDLING_NTP=0` → `sv down .`; no
default route → check again in 60 s; else `kindling-ntp-sync` (`timeout 30
ntpd -n -q -p pool.ntp.org`, `hwclock -w -u`, epoch into
`<storage>/kindling/ntp-synced`) hourly, retry in 2 min. Needs BusyBox `NTPD`
and `TIMEOUT` (`busybox.fragment`). Log lines: `settings: device: time zone`,
`settings: device: tz <rule>`, `settings: device: network time on|off`,
`settings: device: sync ok|failed (rc N)`, `settings: device: battery`.

### Owner

| row | action |
|---|---|
| Name / Phone / Email | value = the text or `Not set`. An unset field opens the text entry; a set one asks Edit / Remove / Cancel (the entry refuses empty text, so Remove is how a field is cleared: `KEY=''`). The entry accepts printable UTF-8, one line, up to 127 bytes (`kl_conf_value_ok(KL_VAL_TEXT)`, else "Up to 127 characters, one line"). Saved as `KINDLING_OWNER_NAME` / `_PHONE` / `_EMAIL`, single-quoted (`'` as `'\''`); run scripts never read them. |
| (preview) | "On the sleep screen: If found, please contact: A · B · C" (the set fields), or a hint when none is set. |

Summary: the name, else the phone, else the email, else `Not set`. Every
sleep screen ends with the owner band when any field is set (72 px white
band, black rule, the line centred in `font_s`; the reader uses Inter 22 px).

### System

| row | action |
|---|---|
| Install update | Value `Put rootfs.ext3 in kindling/update/`, or the file's `<size> · <date>`. Tap: confirm, then `kl_update_stage` (`sysupd.c`) and a reboot. See below. |
| Run a script | `ui_pick` of `kindling/scripts/*.sh` (regular files, natural order), confirm, run with `sh` as a background job (`kl_job_*`, `exec.h`): own process group, cwd `kindling/scripts/`, 60 s timeout, output kept up to 64 KB. A full-screen "Running…" page; a tap stops it (SIGKILL to the whole group). Then the output in the text view (from the start), subtitle `exit N` / `stopped` / `timed out after 60 s` (+ `· output cut at 64 KB`). |
| Logs | `ui_pick` of Boot log (`$KINDLING_BOOTLOG`, `/run/kindling/boot.log`), Services log (`$KINDLING_SVLOG`, `/run/kindling/runsvdir.log`), System log (`$KINDLING_LOGREAD`, `logread`, 5 s) and Previous boot (`kindling/last-boot.log`); the newest 256 KB of each (cut at a line start) in the text view, opened on the last page. |
| System information | version, kernel, hostname, usb0/wlan0 IPv4, free space on storage, uptime, SSH state, `Books image: <size> MB, <free> MB free` (or `not in use — <reason>`) |
| Credits | `/usr/share/kindling/CREDITS.txt` (`$KINDLING_CREDITS`; source `board/kindle/pw2/rootfs-overlay/usr/share/kindling/CREDITS.txt`) in the text view: the author and every open-source project in the image with its license. Update it when a package is added. |
| USB file transfer | A message: set Network → USB usage to Files, the drive is named KINDLING, stock can't see the books (`kindling/documents.img`). No jump to Network (Settings has no cross-group jumps). See "USB file transfer" below. |

Summary: `Update · Scripts · Logs`, or `Update ready` when `kindling/update/rootfs.ext3` exists.

Log lines: `settings: system: update none|refused: <msg>|staged, rebooting`,
`settings: system: script <name> started pid <pid>`, `settings: system: script
<name> exit N|stopped|timeout`, `settings: system: log <Name> (<n> bytes)`,
`settings: system: credits`.

**Install update.** Copy `rootfs.ext3` (optionally `rootfs.ext3.md5`, the
`md5sum` output, and `emergency.sh`) into `<storage>/kindling/update/`. The
launcher refuses a file under 1 MiB or without the ext2/3 magic (`0xEF53` at
byte 1080), and checks the `.md5` with `$KINDLING_MD5SUM` (`md5sum`, 120 s).
An `emergency.sh` is syntax-checked with `$KINDLING_SH -n` (`sh`), copied to
`<storage>/emergency.sh.new`, fsynced, chmod 755 and renamed over
`<storage>/emergency.sh` (as `scripts/deploy.sh` does). Only then is the image
renamed to `kindling/rootfs.ext3.new` (same file system) and the `.md5` and
`update/emergency.sh` deleted; the Kindle reboots and `emergency.sh` applies
the image with its trial boot and rollback. Any refusal leaves every file
where it was; the running image is never written.

### Reboot and Boot to stock

| button | action |
|---|---|
| Reboot | confirm, then a clean reboot (see below) |
| Boot to stock Kindle | confirm, remove `kindling/boot.flag`, sync, reboot |

**Why p4 itself is never exported.** p4 is mounted at `/mnt/storage`, and the
running rootfs image `kindling/rootfs.ext3` is loop-mounted from it. A PC
writing to p4 at the same time would corrupt both. Only the books image
`kindling/documents.img` is exported, and only while it is unmounted (see "USB
file transfer").

**Reboot.** Code Kindling runs chrooted under the stock upstart, which stays
PID 1, so a plain `reboot` only signals upstart.

- If `/sbin/kindling-shutdown` is installed (the rootfs reboot wrapper), the
  launcher runs `/sbin/reboot`. That stops the runit services, and then stage
  3 runs `reboot -f`.
- Otherwise, or if the launcher is still alive 30 s later, it runs `sync`
  followed by `reboot -f`, and finally calls `reboot(2)`.

## USB file transfer

With Settings → Network → USB usage = Files, the usb service loads
`g_file_storage` with no medium and publishes `/run/kindling-usb`
(`$KINDLING_USB_STATE`: `mode=`, `link=none|host|charger|unknown`,
`medium=none|attached`), writing `usb` to the events FIFO after every change.
`usbfiles.c` parses it (`kl_usb_state_read`) and `/run/kindling-docimg`
(`kl_docimg_state_read`).

`usb_check` (main.c) re-reads the state on the `usb` line, after a book
closes (the service SIGTERMs the reader when a host comes), on wake, every
minute and at startup:

- Attach on the edge, not the level (`kl_usb_edge_update`): when `link` goes
  to `host` from anything else (the first read after start counts), or the
  medium is already attached (a launcher restart), the cover helper is paused and `usbfiles_screen` runs `$KINDLING_USBFILES attach`
  (skipped when the state already says attached, e.g. after a launcher
  restart). A failure shows "Can't connect" — for a busy folder (`busy: <pid>
  <comm>, …` on stderr) "Something is still using your books (<list>). Try
  again in a moment." — and stays on Home.
- The **Connected to computer** screen: status bar, "Your books are on the
  computer as a drive named KINDLING." / "Eject it there to read again.", a
  220 x 80 **Stop** button; no nav bar, other taps do nothing. powerd does not
  suspend while the drive is attached (kindling-usbfiles makes
  `/run/kindling-nosuspend`), so there is no sleep here. It leaves when the
  state says the medium is gone (eject or unplug: the service detaches), when
  the host leaves before the medium showed up, or on Stop (`detach`, under a
  "Checking your books…" notice; a failed detach is shown and the screen
  stays; a busy one — the computer has locked the drive — shows "Can't stop
  yet" / "The computer is still using the drive. Eject it there first.").
  On leaving, `status` is asked and a still-attached medium is
  detached. Then the library is rescanned and Home is shown.
- After the screen (eject, Stop, failed attach) with the cable still in
  (`link=host medium=none`), nothing attaches on its own until the link
  leaves `host` (`kl_usb_edge_used`); Home shows **Connect to computer** (a
  64 px row above the pager) meanwhile (`kl_usb_wants_button`). The same button is the manual fallback when the service can't
  detect a host (`link=unknown`): shown while a charger is online (powerd's
  `charger_online=`) and nothing is attached.

Log lines: `usbfiles: attach`, `attach failed (<rc>): <reason>`, `connected`,
`stop`, `detach failed …`, `detached`, `state changed`, `connect tapped`,
`connect button shown|hidden`.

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
- SIGTERM (`sv stop`) stops a running kindling-reader and the
  cover helper before the launcher exits.
- If the touchscreen goes away, the launcher keeps running and reopens it
  every few seconds.

## Tapping a book

The format (by extension) decides what happens:

| format | on tap |
|---|---|
| EPUB, PDF, CBZ, FB2, XPS (`xps`, `oxps`) | `/usr/bin/kindling-reader BOOK` |
| CBR, DJVU, MOBI/PRC, AZW, AZW3, TXT | "Not supported yet" dialog: "`<FORMAT>` books can't be opened yet." plus the file name; nothing runs |

The unsupported formats stay in the library (with typographic covers) so the
books on the device remain visible; native support is in `docs/BACKLOG.md`.
Tapping one doesn't write `last-book` and doesn't pause the cover helper.

The reader is started like this: "Opening…" notice, the touchscreen is closed,
the program runs, then the framebuffer is mapped again, the screen is fully
redrawn and the touchscreen is reopened. There is no restart loop.

If `kindling-reader` is missing or not executable, the launcher logs it and
shows the "Cannot open book" dialog. If the reader exits non-zero, the dialog
says `kindling-reader could not open: <name>` plus a reason: exit 2 (damaged or
unsupported file, the reader opens the document before it touches the
display, so the launcher's "Opening…" screen is still up and gets redrawn),
exit 3 (display), 127 (can't exec), or a signal (128+n).

## WiFi

These services make WiFi work:

- `/etc/sv/wpa_supplicant` loads `ath6kl_sdio` if `wlan0` is missing, then
  runs `wpa_supplicant -D nl80211,wext`.
- `/etc/sv/udhcpc` runs `udhcpc -f -i wlan0` only while wpa_supplicant
  reports `wpa_state=COMPLETED`; otherwise it drops the old address and
  sleeps. `/etc/sv/wpa_actions` (`wpa_cli -a /etc/wpa_supplicant/action.sh`)
  restarts it on CONNECTED and DISCONNECTED, and the launcher restarts it
  after switching networks.

**Settings → Network → WiFi** shows the connection state, SSID and IP, the
saved networks (tap to connect, long-press to forget) and the scan results
with signal and security. Tap an open network to add and join it; tap a
WPA/WPA2 network to type its password on the on-screen keyboard (see
`### Network` under Settings). `wifi.txt` below still works for adding
networks from a computer.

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

The launcher imports the file at startup and when you tap **Settings → Network →
WiFi → Import**:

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

## Get Books

The second nav button (`getbooks.c`, pure parts in `gbstore.c`). It searches
free, DRM-free catalogues and downloads books into the shelf
`documents/Downloaded/`. All network and TLS work is done by the helper
`kindling-fetch` (`src/kindling-fetch/`), run as `kl_job_*` background jobs.
The launcher never links TLS.

```
| [◀ Back] [ Title or author…   ] [Search] |  search row (Back: a list is shown)
| Pride and Prejudice                      |
| Jane Austen · EN · Gutenberg  [On shelf] |  rows of 104 px, 7 per page
| [◀ Prev]      Page 1 / 2      [Next ▶]   |  pager (only with > 1 page; swipes too)
```

**Nothing goes out on its own.** `kindling-fetch` runs only on Search (the key
or the keyboard's OK), on a tap on a Browse list, and on Get / Retry. Opening
the tab, waking, a rescan and Settings never run it. The tab only reads
`/proc/net/route` and, without a default route and with Airplane mode off,
runs `wpa_cli status`.

States of the list area:

| state | shows |
|---|---|
| Browse (empty query) | one row per list of an enabled source, in `fk_sources[]` order: `Gutenberg · Popular`, `Standard Ebooks · New`, `unglue.it · Free books`. Every source off: "No sources are on. Turn some on in Settings → Reading → Sources." |
| Searching | "Searching…" and **Cancel** (kills the job's process group, then back to the previous results). A new search also kills the running one. |
| Results / a list | one row per result in the helper's order: title (`font_m`, cut with `…`), `author · LANG · Source[ · Article\|PDF\|CBZ\|FB2\|XPS]` (`gb_row_meta`), and "you have another edition" (gray) when a library book has the same normalized title and author (`gb_have_edition`). Sources that didn't answer follow as gray rows "Internet Archive: no answer". "No books found" when there are none. |
| Network | before a search or browse, and when the tab opens with no results: a default route on any interface (WiFi or Internet over USB) → go. Else "Airplane mode is on" [**Turn off**: `KINDLING_AIRPLANE=0`, then `$KINDLING_AIRPLANE_CMD off`], "WiFi is off" (wpa_supplicant doesn't answer) [**Turn on WiFi**: `$KINDLING_AIRPLANE_CMD off`], or "Not connected" [**Network settings**: Settings → Network]. Nothing else is tried. |

The row's button: **Get** (queue it) → **Queued** → **Downloading…** →
**On shelf** (tap opens the book) or **Failed** (tap retries). Tapping
Queued or Downloading… asks "Stop this download?". Tapping the row itself
opens a details dialog (`gb_details_text`: title; author · language ·
source; for a Failed row "Download failed: " and the exit code's sentence,
every time; the summary) with Close and Get / Open / Retry / Stop. Opening a
Failed row's details logs `getbooks: details failed <source> <id> <code>`. A row's button change redraws that row
only (GL16); a finished search redraws the list (GC16 of the content).

**Jobs and limits.** One search or browse at a time, downloads one at a time
(FIFO). Leaving the tab keeps both running; the main loop polls them
(`getbooks_busy` caps its wait at `KL_COVER_TICK_MS`, `getbooks_tick` reaps
them, `KL_IN_FETCH` carries the `GB_*` bits) and keeps the device awake
while a download runs. They are not polled while the reader is open.

| job | argv | timeout | output cap |
|---|---|---|---|
| search | `$KINDLING_FETCH --lang <codes> search <kindling>/sources.txt <query>` | 25 s (`FK_SEARCH_MS` + 5 s) | 512 KiB |
| browse | `$KINDLING_FETCH --lang <codes> browse <kindling>/sources.txt <source> <list>` | 25 s | 512 KiB |
| get | `$KINDLING_FETCH get <url> <storage>/documents/Downloaded <title> <author>` | 5.5 min (`FK_GET_MS` + 30 s) | 16 KiB |

`<codes>` is `KINDLING_BOOK_LANGUAGES` (`en,es` if missing). Search output is
parsed with `fk_line_kind` / `fk_result_parse` (`#fail` lines become the "no
answer" rows); `get` prints the saved file's path. A successful get appends
the record and rescans the library (`GB_RESCAN`), so the book shows on Home
and in Organize and the cover helper picks it up. A failed get shows
**Failed** (its details dialog tells why). The first failure of a session
with a certificate (11 or 18) or disk (14) error also pops up its sentence
(`gb_error_text`: 11, expired or not yet valid, says to check the clock; 18,
certificate not trusted, says to try another source). A search that found
nothing and failed with 11 or 18 always says so. Stop kills the job and deletes `Downloaded/.part-<pid>-*`;
the launcher deletes every `Downloaded/.part-*` when it starts (nothing can
be downloading then).

**Files.**

| file | what |
|---|---|
| `<storage>/kindling/sources.txt` | which sources are on (Settings → Reading → Sources; `<id> on\|off`) |
| `settings.conf` `KINDLING_BOOK_LANGUAGES` | the book languages (Settings → Reading → Book languages) |
| `<storage>/kindling/downloads` | one line per saved book, `source\tid\turl\trelpath` (relpath under the storage root). A result is **On shelf** when its source + id has a record whose file still exists, so a deleted book shows Get again. |
| `<storage>/documents/Downloaded/` | the books; an ordinary shelf |

The tab writes the presets of `sources.txt` and the languages key the first
time it opens when they are missing (only when `<storage>/kindling` exists).

**Environment.** `KINDLING_FETCH` (`/usr/bin/kindling-fetch`),
`KINDLING_AIRPLANE_CMD` (`/usr/sbin/kindling-airplane`), `KINDLING_SYSROOT`
(for `/proc/net/route`), `KINDLING_WPA_CLI`.

**Log lines** (prefix `kindling-launcher: getbooks: `): `enter`,
`net ok|airplane|wifi-off|not-connected`, `search "<q>"`,
`browse <source> <list>`, `results <n> (<f> failed)`, `cancel`,
`get <source> <id>`, `saved <relpath>`, `failed <source> <id> <code>`,
`stop <source> <id>`, `wifi on`.

**Tests.** `tests/launcher/test_getbooks.c` (records, On shelf after a
delete, editions, network state, sentences, row meta) and `test_network.c`
(default route); `loop.d/60-getbooks.sh` drives the screen with the stub
`tests/launcher/stubs/kindling-fetch` (answers in `$KL_FETCH_DIR`): nothing
runs on opening the tab, search arguments, Get → file + record + rescan, a
hung search keeps Home usable and Cancel kills it, Stop leaves no `.part`,
Failed → retry, a download finishes while on Home, no route → nothing runs.
`render.sh` shots: `getbooks-browse`, `-no-sources`, `-searching`,
`-results`, `-results-p2`, `-details`, `-airplane`, `-wifi-off`,
`-not-connected`, `-tls-error`.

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
  `\ / : * ? " < > |`, a trailing dot, a leading dot and names
  that clash with an existing entry (ignoring case) are refused with a
  one-line message.
- **Delete shelf** never deletes a book or any other file. Its books, from any
  depth, move to `documents/`. A
  name clash gets a suffix: `Vol 1 (2).epub`, `(3)`, … Nothing is skipped or
  overwritten. If other files are left, the folder stays and the message says
  so ("kept: 3 other files, see over scp").
- Moves never overwrite either: `Vol 1 (2).epub` on a clash, here too.
- Book operations (move, rename, delete) touch only the book file. Folders
  next to it stay where they are.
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

## Note on libkindle-eink

`kindle_touch_read_timeout(t, 0, …)` returns before ever reading the fd, so
"non-blocking" reads need a timeout of at least 1 ms. The launcher uses 1 ms.

## On-device test checklist

Build with the cross toolchain, deploy, and check each item:

- [ ] **Boot.** The home screen appears and lists books from
  `/mnt/storage/documents`. The status bar shows battery and clock, and the
  clock advances every minute without a full flash.
- [ ] **Touch.** Taps land where expected: tap the corners and the nav bar. If
  they don't, set `KINDLE_TOUCH_SWAP_XY`/`INVERT_*` or `KINDLING_TOUCH_RANGE`
  in the run script (`KINDLING_DEBUG=1` logs each gesture).
- [ ] **Pagination.** Swipe left/right and Prev/Next. Rows highlight on tap (DU).
- [ ] **Reader.** Open an EPUB, a PDF and a CBZ. Close the book; the
  launcher redraws fully and the book is first on Home.
- [ ] **Unsupported format.** Tap a MOBI (or AZW3, CBR, DJVU, TXT): the "Not
  supported yet" dialog says "MOBI books can't be opened yet."; a tap closes
  it and nothing else happens.
- [ ] **Reader missing.** Run `mv /usr/bin/kindling-reader /tmp/`, tap an
  EPUB, and check that the "Cannot open book" dialog appears and the launcher
  returns to home. Move it back afterwards.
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
- [ ] **Scan.** In Settings → Network → WiFi, tap Scan. Tap an open network and it
  connects. Long-press a saved network to forget it.
- [ ] **Covers.** After copying 20 new EPUB/PDF/CBZ books over scp and waking
  the device, Home appears at once with typographic tiles; real covers replace
  them one tile at a time (GL16, no full flash); `top` shows
  `kindling-reader --cover` at nice 19, one at a time.
- [ ] **Formats without MuPDF.** MOBI/AZW3/DJVU/CBR/TXT get typographic
  covers; tapping them shows "... books can't be opened yet".
- [ ] **Broken book.** A truncated EPUB and a renamed `.jpg` -> `.pdf` get
  typographic covers; Home never freezes.
- [ ] **Order and tabs.** "One Piece 2" before "One Piece 10"; one tab per
  folder in `documents/` with books; `◂`/`▸` appear with many shelves.
- [ ] **Search.** Typing feels immediate (only the key and the field flash),
  the strip updates after a pause, Done shows the filtered grid, ✕ clears.
- [ ] **Rescan.** A book copied over scp while the device sleeps shows up
  after wake; one copied while reading shows up after closing the book.
- [ ] **Organize.** Create, rename (case-only too), delete a shelf; move,
  rename, delete a book; Select -> Move/Delete;
  the scp view (`ls /mnt/us/documents`) matches; a shelf with a `.jpg` in it is
  kept with the "kept: ... see over scp" message. `kindling/` never appears.
- [ ] **Case-only rename on FAT.** Rename a shelf `strategy` -> `Strategy` and
  a book `dune.epub` -> `Dune`: both succeed (no "name taken"), the new case
  shows over scp, nothing hidden is left behind. A
  power loss in the middle of such a rename can leave a hidden `.kl-rename-*`
  entry; if you ever see one, rename it back over scp.
- [ ] **`Kindling` at the root.** Create a folder named `Kindling` (or
  `KINDLING`) at the storage root over scp: it is still treated as `kindling/`
  (Organize refuses it, never lists or deletes it).
- [ ] **Keyboard.** Every key reachable, ⇧ one-shot, `?123`/`ABC`, ⌫ removes
  one character; touch lands on the key under the finger at the screen edges.
- [ ] **Frontlight.** Use −/+ and the segments. Brightness follows, and
  `/tmp/kindling-frontlight` updates.
- [ ] **Sleep after.** Cycle it and check that `settings.conf` updates and
  that, unplugged, the device suspends after that time.
- [ ] **Device name.** Settings → Device → Device name: enter "Sam's Kindle";
  the row shows `sams-kindle`, `settings.conf` has
  `KINDLING_DEVICE_NAME=sams-kindle`, `hostname` prints it and the router's
  client list shows it after the DHCP renewal. After a reboot the hostname
  is still `sams-kindle` and the computer's USB device list shows product
  `sams-kindle`, manufacturer `Code Kindling` (`lsusb -v`, `dmesg`).
- [ ] **SSH.** Toggle off, and new SSH connections are refused. Toggle on,
  and they work again.
- [ ] **System information.** It shows the correct usb0/wlan0 IPs, free
  space, uptime and kernel `3.0.35-lab126`.
- [ ] **Reboot.** It goes through stage 3, and Code Kindling comes back.
- [ ] **Boot to stock.** The stock Kindle UI starts. Re-create
  `kindling/boot.flag` over USB, reboot, and Code Kindling is back.
- [ ] **USB file transfer.** The System row explains Files mode. With USB
  usage = Files: plugging into a computer shows Connected to computer and the
  KINDLING drive; eject → Home with the changes; Stop → the drive goes from
  the computer, Home shows Connect to computer until the cable is pulled; a
  wall charger shows nothing; a book open when the cable goes in closes and
  the Connected screen follows.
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
