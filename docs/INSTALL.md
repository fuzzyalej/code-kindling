# Installing Code Kindling

From a stock Kindle Paperwhite 2 to Code Kindling, then updating, going back
to stock and uninstalling. The short version is in the
[README](../README.md#fast-install). Building is covered here only as far as
installing needs it; [BUILD.md](BUILD.md) is the full build reference.

Every host script below takes `--dry-run` (print the remote commands, change
nothing), `--ip ADDR` (or `KINDLE_IP=ADDR`; default `192.168.15.244`) and
`-h` for its full usage.

## 1. What you need

**The Kindle**

- A Kindle Paperwhite 2 (2013). Tested on firmware 5.12.2.2. See
  [README](../README.md#hardware).
- **Jailbroken**, with a jailbreak hotfix/bridge upstart job that runs
  `/mnt/us/emergency.sh` at every boot (`kmc.conf` from the KindleModding
  hotfix, or NiLuJe's `bridge.conf`). That hook is how Code Kindling starts.
- **USBNetwork** (NiLuJe's, from the MobileRead forums), so you can SSH in as
  root over the USB cable. On the tested device it was installed with MRPI
  and is switched on by typing `;un` in the stock search bar.
- Free space on the user storage for two images (~200 MB each) plus the stock
  backup (~350 MB).

Check the hook once you can SSH in:

```sh
ssh root@192.168.15.244 'grep -n -e "start on" -e emergency /etc/upstart/kmc.conf /etc/upstart/bridge.conf 2>/dev/null'
```

You should see `start on framework_ready` and a line running
`/mnt/us/emergency.sh`.

**The computer**

- Linux, x86_64 or aarch64 (the build and the scripts are only used on
  Linux).
- `git make gcc g++ python3 rsync wget unzip ssh`, `debugfs` (e2fsprogs) and
  the libcrypt runtime. No root is needed for the build.
- Disk: a few GB for `buildroot/` and `output/`.

**The USB network.** With USBNetwork on, the Kindle is `192.168.15.244` on
the USB cable. Give your computer's side `192.168.15.201/24`, for example:

```sh
sudo ip addr add 192.168.15.201/24 dev usb0    # the interface name may differ
ssh root@192.168.15.244                        # stock: USBNetwork's root login
```

Code Kindling uses the same addresses, so this setup keeps working after the
switch.

## 2. Back up the stock system

```sh
scripts/backup-stock.sh
ssh root@192.168.15.244 cat /mnt/us/kindling/stock-backup.img > stock-backup.img
```

`backup-stock.sh` reads p1 (the stock root) with `dd` into
`/mnt/us/kindling/stock-backup.img` and checks the md5 against the partition.
It only reads p1. Keep the copy on your computer: if the stock root were ever
damaged, the copy on the Kindle can only be restored from a working shell
(see [RECOVERY.md](RECOVERY.md)).

## 3. Build the image

```sh
make buildroot-setup                     # clone Buildroot 2024.02.13 into ./buildroot
scripts/extract-modules.sh               # over SSH from the stock Kindle
# or, offline from the backup:
scripts/extract-modules.sh --from-image stock-backup.img
make kindle-build                        # -> output/images/rootfs.ext3
```

- `extract-modules.sh` copies the stock kernel modules and WiFi firmware into
  `board/kindle/pw2/stock-modules/` and `stock-firmware/` (gitignored; they
  are Amazon's files). Without them the build still succeeds, but the image
  has no display driver, touch, WiFi or USB networking.
- The first build takes about 20 minutes on a 5-core machine; later ones 1–2
  minutes. Commit your changes before building: the version shown on the
  device is `git describe`, and our own packages are only rebuilt when it
  changes (see [BUILD.md](BUILD.md)).

## 4. Install and first boot

```sh
scripts/setup-first-time.sh --no-flag    # copy the image, install the switcher
ssh root@192.168.15.244 sh /mnt/us/emergency.sh --check
```

`setup-first-time.sh` copies `rootfs.ext3` to `/mnt/us/kindling/`
(md5-checked) and installs `scripts/emergency.sh` as `/mnt/us/emergency.sh`.
If the jailbreak had its own `emergency.sh`, it is kept as
`kindling/emergency.sh.orig`. `--check` mounts and checks the image, runs a
program from it, and unmounts it, without stopping anything: expect
`CHECK OK`.

Then enable Code Kindling and reboot:

```sh
ssh root@192.168.15.244 touch /mnt/us/kindling/boot.flag
ssh root@192.168.15.244 reboot           # and UNPLUG the USB cable right away
```

(Running `setup-first-time.sh` without `--no-flag` creates `boot.flag`
itself, but only if `stock-backup.img` exists.)

What happens: the stock UI comes up, then the switcher stops the Amazon
programs and starts Code Kindling: its splash, then Home.

- **Unplug the cable before the stock UI is up.** A cable or charger connected
  at boot always means "stay on stock" (the USB escape hatch). Plug it back
  in once Home shows. To boot Code Kindling while plugged in, create
  `kindling/usb-escape.disabled` (this gives up the escape hatch).
- **Touch the screen once.** A boot counts as good only after the launcher
  has been up 60 s, drawn a full screen and received a touch. Three boots
  without that fall back to stock (`boot.flag` becomes
  `boot.flag.disabled`).
- Something wrong? `kindling/boot.log` on the USB drive says what the
  switcher did. See [RECOVERY.md](RECOVERY.md).

## 5. After the first boot

**SSH over USB:** `ssh root@192.168.15.244`, password `kindling`. Password
logins work only on the USB cable.

**SSH keys (and SSH over WiFi):** put your public keys in
`kindling/authorized_keys` and reboot:

```sh
scp ~/.ssh/id_ed25519.pub root@192.168.15.244:/mnt/storage/kindling/authorized_keys
ssh root@192.168.15.244 reboot
```

With keys present, dropbear accepts keys only (no passwords) and port 22 opens
on WiFi too. Check that key login works over USB before relying on WiFi. Lost
the key? Boot stock with the cable in and delete `kindling/authorized_keys`
([RECOVERY.md](RECOVERY.md#ssh-key-only-over-wifi-password-over-usb-only)).

**WiFi:** Settings → Network → WiFi, tap a network, type the password. Or
from a computer: put `kindling/wifi.txt` on the storage
(`ssid=`/`psk=` lines, see [USING.md](USING.md#wifi)); it is imported at
the next launcher start.

**Books:** copy them into `documents/` (a folder in it = a shelf), or set Settings → Network → USB usage → Files and drag them onto the KINDLING drive ([USING.md](USING.md#usb-drive-files-mode)):

```sh
scp -r "Science Fiction" root@192.168.15.244:/mnt/storage/documents/
```

Then open Organize → Rescan, or just wait for the next wake. More in
[USING.md](USING.md).

## 6. Optional: start before the Amazon UI (early boot hook)

By default the switch happens when the stock UI is ready (~70 s after power
on), so the stock UI shows briefly. The early boot hook adds one file to p1,
`/etc/upstart/kindling-early.conf`, which starts the switcher before X and the
Amazon UI: Code Kindling is up about 15 s after power on. Install it from
**stock** (boot with the cable in), USBNetwork on, in this order, each step
passing before the next:

```sh
scripts/install-early-boot.sh --check-only  # read-only pre-checks: PASS/FAIL per item
scripts/rehearse-early-gate.sh              # tests the gate on your unit with dummy jobs, no reboot
scripts/install-early-boot.sh               # installs the one file
```

Read [the early boot design](EARLY-BOOT.md) first;
its staged on-device test plan is how it was validated. Remove it with
`scripts/uninstall-early-boot.sh`. If a script says `/` may still be
read-write, run `mntroot ro` on the Kindle (or a clean `reboot`) before
anything else; don't hold the power button.

**Boot splash swap (cosmetic, optional):** `scripts/install-boot-splash.sh`
replaces the stock boot splash on p1 with Code Kindling's (the Amazon one is
backed up next to it), so every boot shows ours from the first frame.
`scripts/uninstall-boot-splash.sh` puts Amazon's back; do that before any
Amazon firmware update.

**Low level screens swap (cosmetic, optional):** `scripts/install-p1-screens.sh`
does the same for the other stock screens on p1 (battery critically low,
restarting, needs repair, software update running/done/failed), with Code
Kindling versions from `assets/low-level-screens/`. The low-battery screen
is the one you are most likely to see (any boot with a nearly empty
battery); the others are stock-only and mostly overridden by Amazon's
localized copies ([details](EARLY-BOOT.md), "Branding"). From stock with
USBNetwork:

```sh
scripts/install-p1-screens.sh --check-only     # read-only: what it would do
scripts/install-p1-screens.sh                  # install (Amazon's kept as *.png.amazon)
```

`scripts/uninstall-p1-screens.sh` puts Amazon's back; like the splash swap,
do that before any Amazon firmware update.

**Early logo swap (cosmetic, optional):** the first logo of a boot
(≈4.4 s, before p1 is even mounted) is drawn from a file in a hidden FAT
next to p1, not by the splash swap above. `scripts/install-wfm-splash.sh`
puts our splash there too, so the Amazon logo no longer shows at all. It
works from Code Kindling (WiFi or USB) or from stock USBNetwork, needs
`python3` on the computer, and keeps Amazon's file on the device
(`kindling/wfm-backup/`) and on the computer (`~/kindling-backup/wfm/`):

```sh
scripts/install-wfm-splash.sh --check-only     # read-only: what it would do
scripts/install-wfm-splash.sh                  # source: the device's kindling/splash.png
scripts/install-wfm-splash.sh --render         # or: render the splash here (gcc), same picture
```

`scripts/uninstall-wfm-splash.sh` puts Amazon's back. Choosing a language
in the Amazon UI (or a factory reset) puts Amazon's back by itself: re-run
the installer afterwards. Details: [RECOVERY.md](RECOVERY.md).

## 7. Updating

From the computer, with the Kindle on Code Kindling (or stock) and reachable
over SSH:

```sh
make deploy                                   # build, upload, reboot
make deploy KINDLE_IP=10.0.0.42 DEPLOY_ARGS="--no-reboot"
scripts/deploy.sh --no-build                  # upload the image you already built
```

`deploy.sh` uploads the image to `kindling/rootfs.ext3.new` (md5-checked),
updates `/mnt/us/emergency.sh` if yours is newer, and reboots. Flags:
`--no-build`, `--no-reboot`, `--no-switcher`, `--rootfs PATH`, `--ip ADDR`,
`--dry-run`.

Without a computer at hand: copy `rootfs.ext3` (and optionally its
`rootfs.ext3.md5`, and an `emergency.sh`) into `kindling/update/` on the
device, then Settings → System → Install update.

Either way the new image boots **on trial**: if it fails its checks it is
moved aside as `rootfs.ext3.bad` and the previous one comes back at once; if
it boots but never reaches "boot good" (60 s up, a touch), the next boot rolls
back to `rootfs.ext3.old`. To return to the previous build by hand:
`mv rootfs.ext3.old rootfs.ext3` in `kindling/`, then reboot.

**What survives an update:** everything in `kindling/` and your books. Not
the root password (it is in the image: use `authorized_keys`) or any other
change made under `/etc`, `/root` or `/var` on the device.

## 8. Back to stock

- **For now:** Settings → Boot to stock Kindle (deletes `kindling/boot.flag`
  and reboots). To come back, create `kindling/boot.flag` again (USB drive or
  stock SSH) and reboot.
- **From a shell:** `rm /mnt/storage/kindling/boot.flag && reboot` (in Code
  Kindling), or `rm /mnt/us/kindling/boot.flag` (on stock).
- **When nothing responds:** plug in the cable, hold power ~20 s; stock comes
  up as a USB drive; delete `kindling/boot.flag`.

## 9. Uninstalling

**Before deleting `kindling/`, copy your books out.** They live in
`kindling/documents.img`, so deleting `kindling/` deletes them. Either use
Files mode (Settings → Network → USB usage) and copy the drive's contents to
your computer, or copy `kindling/documents.img` to your computer and open or
mount it there (it is a plain FAT image).

1. Boot stock (cable in at boot), USBNetwork on.
2. If you installed them: `scripts/uninstall-early-boot.sh`,
   `scripts/uninstall-boot-splash.sh` and `scripts/uninstall-p1-screens.sh`.
   These are the only changes ever made to p1.
3. Copy `kindling/stock-backup.img` off the device if you don't have a copy.
4. Delete `/mnt/us/emergency.sh` and `/mnt/us/kindling/`. If
   `kindling/emergency.sh.orig` exists (the jailbreak's own script), move it
   back to `/mnt/us/emergency.sh` first.

Your books do not stay: they are in `kindling/documents.img` (see the warning above), and stock doesn't see them in `documents/`.
