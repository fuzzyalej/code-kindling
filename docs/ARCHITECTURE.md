# How Code Kindling works

An overview for someone who just got the repository. Details live in the
references linked from each section: [RECOVERY.md](RECOVERY.md) (the boot
switcher and its safety rules), [BUILD.md](BUILD.md) (build, services, boot
contract), and the `README.md` of each program under `src/`.

## The big picture

```
 eMMC /dev/mmcblk0
 ├─ p1  stock root (ext3)       untouched: stock kernel, upstart, Amazon UI
 ├─ p2  diags / recovery        never touched
 ├─ p3  device variables        never touched
 └─ p4  user storage (FAT32)    /mnt/us on stock, /mnt/storage in Code Kindling
        ├─ emergency.sh         the boot switcher (run by the jailbreak at boot)
        ├─ documents/           mount point of kindling/documents.img (your books; each folder is a shelf)
        └─ kindling/
            ├─ rootfs.ext3      Code Kindling: one ext3 image, loop-mounted
            ├─ documents.img    the books: FAT32 image, label KINDLING, loop-mounted on documents/
            ├─ boot.flag        present = boot Code Kindling
            └─ ...              settings, logs, caches (see "Storage" below)
```

Code Kindling never replaces the stock kernel. The stock boot loader, kernel
3.0.35 and Amazon's proprietary e-ink driver start as usual; the switcher
then stops the Amazon programs and runs our userspace from the image in a
chroot. The stock system stays fully installed, which is what makes the way
back to stock so simple.

## Boot

```
power on → U-Boot → stock kernel 3.0.35 → upstart (stock PID 1, stays PID 1)
  │
  ├─ (optional) kindling-early.conf on p1, on "starting system_setup" (~13 s)
  │     └─ emergency.sh --early: holds the stock boot while it checks the image
  │
  └─ otherwise: jailbreak bridge job on "framework_ready" (~70 s)
        └─ /mnt/us/emergency.sh
              phase 1 (fast, synchronous): boot.flag? attempts < 3?
                      USB cable or charger in? OTA update running? image there?
                      → any "no": exit, stock carries on
              phase 2 (detached copy in /tmp):
                      apply rootfs.ext3.new (trial) or roll back a failed trial
                      e2fsck, loop-mount rootfs.ext3, pre-flight in the chroot
                      boot.attempts += 1
                      ── point of no return ──
                      stop the Amazon jobs (framework, X, powerd, wifid, …)
                      bind /proc /sys /dev and p4 (→ /mnt/storage)
                      chroot: /etc/runit/1, then 2 (waits), then 3
                      unmount everything, p4 read-only, reboot -f / poweroff -f
```

- **Phase 1 / phase 2.** The jailbreak runs `emergency.sh` synchronously in
  an upstart job that is itself stopped when the Amazon framework stops, so
  the script only does quick checks and then hands over to a detached copy
  of itself. Why upstart stays PID 1 (and runit runs as a "chroot
  supervisor" instead) is explained in
  [RECOVERY.md](RECOVERY.md#the-pid-1-problem-and-the-chosen-design-chroot-supervisor).
- **Early hook (optional).** `scripts/install-early-boot.sh` adds one
  upstart job to p1 so the switch happens before X and the Amazon UI start:
  Code Kindling is up about 15 s after power-on instead of after the stock UI
  has appeared. The bridge path stays as the fallback. Design:
  [EARLY-BOOT.md](EARLY-BOOT.md).
- **Boot good.** The attempt counter (`kindling/boot.attempts`) is cleared
  only by the launcher, once it has run 60 s, drawn a full screen and seen a
  touch. Three boots without that and the switcher renames `boot.flag` to
  `boot.flag.disabled`: stock boots.

### runit stages (inside the image)

`board/kindle/pw2/rootfs-overlay/etc/runit/`:

1. **Stage 1** (`1`): mounts what is missing (`/proc`, `/sys`, `/dev`, `/run`,
   `/tmp`), starts the splash, loads `/etc/modules`, mounts the user storage
   at `/mnt/storage` (and `/mnt/us`), sets the clock from the RTC if it is
   unset, copies `kindling/authorized_keys` to root, creates
   `kindling/wpa_supplicant.conf` on first boot. Never fails.
2. **Stage 2** (`2`): reads the time zone (`KINDLING_TZ`) and execs
   `runsvdir /etc/service`. Service output goes to
   `/run/kindling/runsvdir.log` (RAM).
3. **Stage 3** (`3`): `reboot`/`poweroff` (our `kindling-shutdown`) end
   stage 2; stage 3 stops the services, saves the log tail and returns to the
   switcher, which unmounts and reboots.

### Services

Enabled in `board/kindle/pw2/post-build.sh`:

| Service | Does |
|---|---|
| `kindling-launcher` | the UI: Home, Organize, Settings; starts the reader |
| `kindling-powerd` | battery, charger, frontlight, sleep and wake |
| `dropbear` | SSH/SFTP (off if `KINDLING_SSH=0`) |
| `usb` | the USB port, after `KINDLING_USB_MODE`: Network = `g_ether` (`usb0` = 192.168.15.244, USB name = the device name; internet over USB if enabled), Files = `g_file_storage` with no medium, Nothing = no gadget |
| `wpa_supplicant`, `wpa_actions`, `udhcpc` | WiFi; DHCP only while associated |
| `ntp` | network time (hourly, if `KINDLING_NTP=1`), then writes the RTC |
| `syslogd`, `klogd` | system log in a RAM ring buffer (`logread`) |
| `kindling-logkeeper` | caps the service log, saves `kindling/last-boot.log` |

## The programs

All under `src/`, in C, built by the local Buildroot packages in `package/`.

| Program | What it is |
|---|---|
| `libkindle-eink` | static library: framebuffer, EPDC refresh modes, FreeType text, touch gestures, on-screen keyboard, sleep screens |
| `kindling-launcher` | Home (cover grid, shelves, search), Organize, Get Books, Settings; the "boot good" check |
| `kindling-reader` | the reader, on MuPDF 1.22 (bundled build, static); also the cover, sleep-cover and page-count helpers |
| `kindling-fetch` | Get Books helper: searches free catalogues and downloads books over HTTPS (libcurl + mbedTLS, expat, jsmn) |
| `kindling-powerd` | power daemon replacing Amazon's `powerd` |
| `kindling-splash` | the ASCII boot splash with live boot steps |
| `scripts/emergency.sh` | the boot switcher; runs on the stock side |

### How they talk

```
             status file /tmp/kindling-status  (battery, charging, light, state)
   ┌──────────────────────────────────────────────────────────┐
   │        frontlight control /tmp/kindling-frontlight (0-100) │
   │   ┌──────────────────────────────────────────────────────▶│
   ▼   │                                                        │
 kindling-launcher ── events FIFO /run/kindling-events ◀── kindling-powerd
   │   ▲               ("suspend", "wake")                      ▲
   │   └── activity file /run/kindling-activity (touched) ──────┘
   │
   ├─ fork/exec, waits ─▶ kindling-reader BOOK      (same FIFO, files and screen
   │                                                 while a book is open)
   ├─ background, nice 19 ─▶ kindling-reader --cover BOOK OUTDIR
   │                                                 (covers + title/author)
   └─ background job ─▶ kindling-fetch search|browse|get
```

- **powerd** writes the status file, applies the frontlight level from the
  control file, and suspends on a power-key press or after the idle timeout
  (not while plugged in). Before suspending it writes `suspend` to the events
  FIFO and waits ~1 s so the sleep screen can be drawn; after resume it
  writes `wake`. Any touch, key or change to the activity file resets the
  idle timer.
- **The launcher** draws the sleep screen on `suspend` and redraws
  everything (GC16) on `wake`. To open a book it closes the touchscreen,
  runs `kindling-reader BOOK` in the foreground and waits; meanwhile the
  reader reads the FIFO and draws its own sleep screen. When the reader exits,
  the launcher remaps the framebuffer, redraws and rescans.
- **Covers** are made by the reader in helper mode, one book per process, so
  a broken book can only crash the helper. Home shows typographic covers until
  the real ones arrive.
- **Get Books** runs `kindling-fetch` as a background job, only when the
  owner searches, browses or taps Get. The helper prints result lines on
  stdout and ends with an exit code (no network, TLS, disk, …); the launcher
  parses them. The launcher never links TLS: everything network lives in the
  helper, so a crash or a hung server costs one job, not the UI. Stop kills
  the job.
- **Long work in the reader** (counting pages for a size and typeface, the
  full-screen sleep cover) runs in child processes; a page turn never waits
  for them.

## Storage: `kindling/` on the user partition

Everything that must survive an update lives on p4, because an update
replaces the whole image. `<storage>` is `/mnt/storage` in Code Kindling
(also bound at `/mnt/us`) and `/mnt/us` on stock.

| Path under `<storage>/kindling/` | What |
|---|---|
| `rootfs.ext3`, `.new`, `.old`, `.bad` | the running image; a pending update; the previous image; a rolled-back one |
| `boot.flag`, `boot.flag.disabled` | boot Code Kindling / disabled by the 3-strike guard |
| `boot.attempts`, `update.trial` | boot-loop guard and update trial markers |
| `usb-escape.disabled` | boot Code Kindling even with a cable plugged in |
| `documents.img` | the books: a FAT32 image (label `KINDLING`) loop-mounted over `<storage>/documents` by `kindling-docimg` |
| `documents.migrated` | marker: the one-time move of `documents/` into the image is done |
| `stock-backup.img` | the stock p1 backup |
| `settings.conf` | launcher/powerd/service settings (`KEY=value`) |
| `reader/` | reader settings (`settings.conf`: `SIZE`, `FACE`, `FULL_EVERY`), positions (`<key>.pos`), page-count caches |
| `covers/` | cover cache (`<key>.pgm`, `<key>-sleep.pgm`, `index`) |
| `sources.txt` | Get Books: which sources are on (`<id> on\|off`) |
| `downloads` | Get Books: one line per saved book (`source`, `id`, `url`, path), so results show On shelf |
| `last-book` | the last book opened (for the "book cover" sleep screen) |
| `sleep-slogan` | which graffiti slogan comes next |
| `wpa_supplicant.conf` | saved WiFi networks |
| `wifi.txt` | optional: WiFi networks to import (imported and deleted at launcher start, or with WiFi → Import) |
| `authorized_keys`, `dropbear/` | SSH keys to accept; the SSH host keys |
| `update/` | drop `rootfs.ext3` (+ `.md5`, `emergency.sh`) here for Settings → System → Install update |
| `scripts/` | `*.sh` scripts for Settings → System → Run a script |
| `ntp-synced` | time of the last network time sync |
| `splash.png`, `splash.png.ver` | the boot splash for the early hook / stock `eips` |
| `boot.log`, `boot.log.old` | the switcher's log (capped at 256 KiB) |
| `last-boot.log` | stage 1 log + the last 200 lines of service output |

A book's **key** is a hash of its size and first 64 KiB, so covers and
positions follow a book when it is renamed or moved.

### Settings persistence

- `kindling/settings.conf` is written only by the launcher, one
  `KEY=value` per line, values validated (text values single-quoted).
  Keys: `KINDLING_IDLE_TIMEOUT`, `KINDLING_SSH`, `KINDLING_USB_MODE`
  (`network` default, `files`, `none`), `KINDLING_USB_INET`,
  `KINDLING_AIRPLANE`, `KINDLING_BOOK_LANGUAGES`, `KINDLING_NTP`, `KINDLING_TZ`,
  `KINDLING_SLEEP_SCREEN`, `KINDLING_OWNER_NAME`, `_PHONE`, `_EMAIL`,
  `KINDLING_DEVICE_NAME` (sanitised; `/usr/sbin/kindling-devname` prints the
  effective name for runit stage 1's hostname and the usb service's g_ether `iProduct`).
- Run scripts never source the file: they read one value with
  `/usr/sbin/kindling-setting NAME [DEFAULT]`, which only prints safe
  characters. A service that is switched off is kept down by its own run
  script (`sv down .`), so the choice survives a reboot.
- The reader keeps its own `kindling/reader/settings.conf`; Settings →
  Reading writes the same file.
- Not persisted: the root password (it lives in the image; use
  `authorized_keys`) and anything else written under `/etc`, `/root` or
  `/var` in the image.

## Network

The only traffic is network time (NTP, if on) and what the owner starts in
Get Books: a search, a list, a download. Nothing is sent at boot, on wake or
when a tab opens. Every request is HTTPS with the certificate checked
against the image's CA bundle; a wrong clock therefore shows as a
certificate error. Details: [src/kindling-fetch/README.md](../src/kindling-fetch/README.md).

## Books image and USB drive

`kindling-docimg boot` (run by the launcher's service before the launcher)
keeps the books in `kindling/documents.img`:

- **First boot after the update:** no `documents.migrated` and no image: it
  makes the image (free space minus twice `rootfs.ext3` and 64 MB, at most
  4 GiB), copies `documents/` in, checks every file size, then deletes the
  originals and writes the marker. Not enough room: the books stay a plain
  folder.
- **Every boot:** `fsck.vfat -a`, mount on a staging dir, move in the files
  left in the real `documents/` (added under stock): identical ones are just
  deleted, a name clash keeps both as `name (2).ext`; then mount over
  `documents/`. A broken image leaves the folder in use.

In Files mode the `usb` service loads `g_file_storage` with no medium and
checks the link every 2 s (computer, charger or none). A computer connecting
closes the reader (SIGTERM) and the launcher runs `kindling-usbfiles attach`:
`kindling-docimg umount` (never lazy; busy = refused), then the image path
goes into the gadget's LUN file. `detach` (launcher Stop, the computer
ejecting, the cable going) empties the LUN file and runs `kindling-docimg
mount`. The launcher then rescans the library. A Linux eject empties the LUN
file itself; macOS leaves it set, so the service also reads the image's FAT32
clean bit (`kindling-usbfiles hostclean`): dirty (mounted) then clean again
during one attach counts as an eject. Stop is refused while the bit is dirty
(macOS doesn't lock the medium, so it would be an unsafe removal); the
service's own detaches use `detach --force`. Attach, detach (with its
reason) and refusals are in `logread` (tags `kindling-usbfiles`,
`kindling-usb`).

Runtime state, all under `/run`:

| File | What |
|---|---|
| `/run/kindling-docimg` | `state=mounted\|folder\|unavailable`, `reason=`, `size_mb=`, `free_mb=`, `imported=`, `loop=` (written by `kindling-docimg`) |
| `/run/kindling-usb` | `mode=`, `link=host\|charger\|none\|unknown`, `medium=none\|attached` (written by the usb service) |
| `/run/kindling-nosuspend` | exists while the drive is attached; `kindling-powerd` doesn't suspend (a suspend makes the computer lose the drive) |

When `/run/kindling-usb` changes, the usb service writes the line `usb` to
the events FIFO (`/run/kindling-events`) and the launcher re-reads it.
Details: [src/kindling-launcher/README.md](../src/kindling-launcher/README.md),
[src/kindling-powerd/README.md](../src/kindling-powerd/README.md).

## E-ink refresh

The EPDC driver offers several waveforms; each update picks one
(`kindle_refresh_mode_t` in `src/libkindle-eink/include/kindle-eink.h`):

| Mode | Used for |
|---|---|
| GC16 (full) | screen and page changes in the launcher, dialogs, sleep screen, wake, and every Nth page in the reader |
| GL16 (partial) | reader page turns, single rows, cover tiles, the status bar clock |
| DU | touch feedback, text fields and keys; black and white only |

A refresh is submitted and the program moves on; it only waits for an
update to finish when the next one would overlap it (for example fast page
turns). The reader's "Full refresh every N pages" (default 6) is in Settings
→ Reading.

## Updates and rollback

```
make deploy  ──▶ kindling/rootfs.ext3.new        (upload + md5 check)
Settings → System → Install update:
   kindling/update/rootfs.ext3 ──rename──▶ kindling/rootfs.ext3.new

next boot, emergency.sh:
   rootfs.ext3 → rootfs.ext3.old,  .new → rootfs.ext3,  write update.trial
   image fails e2fsck/mount/pre-flight → .bad, .old restored, stock boots once
   boots but never reaches "boot good" → next boot restores .old
   "boot good" → update.trial and boot.attempts deleted: update kept
                 → rootfs.ext3.old deleted if free space < rootfs.ext3 + 64 MB
```

A `rootfs.ext3.old` is only a rollback target while `update.trial` exists.
After that it is a manual way back, and it goes when the storage (which also
holds `documents.img`) would be too full for the next update. `deploy.sh`
deletes it too when the upload would not fit (image + 16 MiB).

The running image is never written. `deploy.sh` and Install update also
replace `/mnt/us/emergency.sh` when a new one comes with the update, after a
syntax check.

## Logs

| Log | Where |
|---|---|
| Boot switcher | `kindling/boot.log` on storage (survives reboots) |
| Stage 1 | `/run/kindling/boot.log` (RAM) |
| Services | `/run/kindling/runsvdir.log` (RAM, capped at 512 KiB) |
| Previous boot | `kindling/last-boot.log` (stage 1 + last 200 service lines, saved every 5 min and at shutdown) |
| System and kernel | `logread` (syslog ring buffer) |

All of them can be read on the device in Settings → System → Logs.
