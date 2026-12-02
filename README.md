# Code Kindling

Code Kindling is a small Linux system for the Kindle Paperwhite 2, built
with Buildroot. It replaces Amazon's software stack (Java, X11 and some 20
daemons) with a few programs written in C for this e-ink screen: a home
screen with your books as covers, an EPUB/PDF/comic reader, power
management and a boot splash. It sits next to the stock firmware rather than
replacing it: the stock system stays on the device, untouched, and you can
always boot back into it.

- **Home**: your books as a cover grid, one tab per shelf (a shelf is a
  folder), search with an on-screen keyboard, and Organize to create, rename
  and delete shelves and move, rename or delete books.
- **Reader** (MuPDF): EPUB, PDF, CBZ, FB2 and XPS. Literata or Inter, text
  sizes, contents, in-book links, and it reopens where you left off.
- **Settings**: WiFi with password entry, SSH on/off, USB usage, internet over USB,
  airplane mode, frontlight, sleep screen (graffiti, book cover or blank),
  reading defaults, battery, time zone and network time, owner details,
  install an update, run a script, logs.
- **SSH and SFTP** (dropbear) over the USB cable, and over WiFi once you add a
  key. Books go in with `scp`, or over USB: set USB usage to Files and the
  Kindle shows up as a drive with just your books. What you see on the
  device is the folders you see over SSH.
- **No cloud, no store, no ads, no telemetry.**

## Status

The owner uses it day to day on one device. Everything listed above runs on
the hardware. Not done yet: MOBI/AZW/AZW3, TXT, CBR and DJVU books (they show
up on Home but say "can't be opened yet"), and sending books over WiFi without
SSH. See [docs/BACKLOG.md](docs/BACKLOG.md).

## Hardware

**Kindle Paperwhite 2 (2013, codename Wario) only.** Developed and tested on
one unit (serial prefix `90D4`) on firmware **5.12.2.2**, with the stock
kernel 3.0.35. Other Kindles, and other firmware versions, are untested; the
build reuses the kernel modules of *your* device, so a different firmware
might work but nobody has checked.

## Before you start: risks and the way back

- The Kindle must be **jailbroken**, with the jailbreak's hotfix/bridge job
  (it runs `/mnt/us/emergency.sh` at every boot) and **USBNetwork** for SSH
  as root. Code Kindling's switcher is that `emergency.sh`.
- The stock root partition is never modified by the normal install. It is
  backed up first (`scripts/backup-stock.sh`), and the install refuses to
  enable Code Kindling without that backup.
- **Back to stock at any time:** plug in the USB cable and hold the power
  button about 20 s. Booting with a cable or charger connected always starts
  stock, which shows up as a USB drive. Delete `kindling/boot.flag` on it.
- Three boots in a row that never reach a working home screen (shown, and
  touched once) switch back to stock by themselves.
- This is a hobby project for a jailbroken device. It can go wrong, and you
  run it at your own risk. Read [docs/RECOVERY.md](docs/RECOVERY.md) before
  the first boot.

## Fast install

You need a Linux computer (x86_64 or aarch64) with `git make gcc g++ python3
rsync wget unzip ssh` and `debugfs` (e2fsprogs); no root needed. The Kindle
runs stock with USBNetwork on and the cable plugged in; give the computer's
side of the USB network `192.168.15.201/24` (for example
`sudo ip addr add 192.168.15.201/24 dev usb0`), so the Kindle answers at
`192.168.15.244`. All scripts take `--ip ADDR` or `KINDLE_IP=` for another
address, and `--dry-run` to only print what they would do.

```sh
git clone https://github.com/fuzzyalej/code-kindling.git && cd code-kindling
make buildroot-setup             # clone Buildroot 2024.02.13 into ./buildroot

scripts/backup-stock.sh          # stock root -> /mnt/us/kindling/stock-backup.img (md5-checked)
ssh root@192.168.15.244 cat /mnt/us/kindling/stock-backup.img > stock-backup.img
                                 # keep a copy off the device
scripts/extract-modules.sh       # your device's kernel modules + WiFi firmware

make kindle-build                # -> output/images/rootfs.ext3 (first build ~20 min)

scripts/setup-first-time.sh      # copy the image, install the switcher, create boot.flag
ssh root@192.168.15.244 sh /mnt/us/emergency.sh --check
                                 # mounts and checks the image; changes nothing
ssh root@192.168.15.244 reboot   # then UNPLUG the cable right away
```

The stock UI shows for a moment, then Code Kindling's splash and the home
screen. **Touch the screen once** so the boot counts as good. Plug the cable
back in and `ssh root@192.168.15.244` (password `kindling`, USB only) works.

Updates later: `make deploy` (builds, uploads, reboots; the device keeps the
previous image and rolls back if the new one doesn't come up).

The full walkthrough, including WiFi, SSH keys, the optional early-boot hook
and uninstalling, is in [docs/INSTALL.md](docs/INSTALL.md).

## Documentation

| Document | What's in it |
|---|---|
| [docs/INSTALL.md](docs/INSTALL.md) | Full install from a stock Kindle, updating, back to stock, uninstall |
| [docs/USING.md](docs/USING.md) | Using the device: Home, shelves, the reader, Settings, adding books |
| [docs/RECOVERY.md](docs/RECOVERY.md) | Every way back, the boot switcher's safety rules, logs |
| [docs/PRINCIPLES.md](docs/PRINCIPLES.md) | Why this exists and the rules it is built by |
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | How it works: boot, storage, programs, refresh, updates |
| [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md) | Repository layout, tests, render shots, the deploy loop |
| [docs/README.md](docs/README.md) | Index of all docs, including references and design history |

## Legal

- This repository contains **no Amazon code**. The build copies the kernel
  modules and firmware from **your own** Kindle
  (`board/kindle/pw2/stock-modules/`, `stock-firmware/`, filled by
  `scripts/extract-modules.sh` and never committed). A built image therefore
  contains proprietary Amazon files: **don't redistribute images**; build
  your own.
- Code Kindling's own code (launcher, reader, powerd, splash, libkindle-eink,
  scripts) is by fuzzyalej under the MIT license, as stated in
  `/usr/share/kindling/CREDITS.txt`. The image also contains many
  open-source projects under their own licenses (listed in that file and in
  Settings → System → Credits). kindling-reader links MuPDF, so the reader
  program as a whole is under the AGPL-3.0+.
- Kindle and Paperwhite are trademarks of Amazon. This project is not
  affiliated with Amazon.
