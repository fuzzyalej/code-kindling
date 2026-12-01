# Building and deploying Code Kindling

## End to end: build → first-time setup → deploy → recover

### 0. Host prerequisites (once)

* Linux host: aarch64 or x86_64, with git, make, gcc/g++, python3, rsync,
  wget/curl, unzip, ssh, debugfs (e2fsprogs).
* No sudo is needed. The Makefile works around gcc ≥ 15 (C23 default), a
  missing `crypt.h`, and a missing or broken cmake. See `board/host/` and
  `make host-tools`.

```sh
make buildroot-setup                  # clone Buildroot 2024.02.13 into ./buildroot
scripts/extract-modules.sh --from-image device-dump/.../mmcblk0p1.img
                                      # or: scripts/extract-modules.sh  (over ssh from stock)
                                      # -> board/kindle/pw2/stock-modules/, stock-firmware/
scripts/fetch-koreader.sh             # koreader-kindlepw2 -> board/kindle/pw2/koreader/
```

The stock modules, firmware and KOReader are gitignored and copied into the
image when it is built. Without them the build still succeeds, but you get no
EPDC, touch, WiFi or USB networking, and no KOReader.

### 1. Build and test

```sh
make kindle-build      # -> output/images/rootfs.ext3 (ext3, 200 MiB, ~115 MiB used)
make test              # every host test suite (FreeType from pkg-config or Buildroot's host-freetype)
make host-mupdf        # MuPDF 1.22.0 for the host tests -> output/host-mupdf (part of make test)
make test-mupdf-link   # libkindle-eink + MuPDF in one program, one FreeType (part of make test)
make test-reader       # the reader's host tests (src/kindling-reader) against host-mupdf
make qemu-build        # optional: vexpress-a9 kernel + same userspace + qemu-system-arm
make qemu-smoke        # boot it twice (runit as PID 1, and as a child like under upstart);
                       # ssh with the password, then key-only with a fresh key
make qemu-run          # interactive QEMU; ssh -p 2222 root@localhost
```

* The first build takes about 20 min on a 5-core aarch64 machine. Rebuilds
  take 1–2 min.
* `host-mupdf` builds MuPDF with the same options as the image's
  `kindling-mupdf` package (`package/kindling-mupdf/xcflags.mk`): bundled
  third-party libraries, no CJK/Noto fonts, no JavaScript, static. It takes
  the source tarball from Buildroot's download directory (downloading it, and
  `host-lzip` if the host has no `lzip`, on first use). The reader's link
  flags are in `package/kindling-mupdf/README.md`; `make cross-mupdf-link`
  checks them against a built `output/`.
* SSH: without keys, root logs in with the password `kindling`, **over the
  USB cable only** (the stock firewall drops new connections on WiFi). Put
  your public keys in `/mnt/us/kindling/authorized_keys` (stage 1 installs
  them at every boot) to switch dropbear to **key-only** and open port 22
  (and ping) on wlan0: SSH then works over WiFi and USB. Details and
  lock-out recovery: [RECOVERY.md](RECOVERY.md#ssh-key-only-over-wifi-password-over-usb-only).
* `/etc/kindling-release` in the image records the git revision
  (`git describe --always --tags --dirty`). `post-build.sh` rewrites it on
  every `make kindle-build`. The splash screen and the launcher (Settings,
  `--version`) read it at run time, so they always match the image even if
  their package was not rebuilt. Commit before building, or it says `-dirty`.

### 2. First-time setup (Kindle on the stock OS, jailbroken, USBNetwork SSH up)

```sh
scripts/backup-stock.sh               # dd p1 -> /mnt/us/kindling/stock-backup.img (verified)
scripts/setup-first-time.sh --no-flag # copy rootfs.ext3 + install /mnt/us/emergency.sh
ssh root@192.168.15.244 sh /mnt/us/emergency.sh --check
                                      # mounts and verifies the image without touching stock
ssh root@192.168.15.244 touch /mnt/us/kindling/boot.flag && ssh root@192.168.15.244 reboot
```

On the next boot the switcher stops the Amazon services, loop-mounts the image
and chroots into runit. The splash appears, then the launcher. Over USB, Code
Kindling answers at `192.168.15.244`. Give the host side `192.168.15.201/24`.

**Unplug the USB cable before that reboot** (or while the stock UI is still
up): with a cable or charger connected at boot the switcher deliberately
stays on stock (the USB escape hatch, see below). Plug it back in once Code
Kindling is up. To have Code Kindling boot while plugged in, create
`/mnt/us/kindling/usb-escape.disabled` (this disables the escape hatch).

**Touch the screen once** after each boot: a boot only counts as good (and
clears `kindling/boot.attempts`) once the launcher has run 60 s, drawn a full
screen and received a touch. Three boots without that fall back to stock.

### 3. Deploy a new build

```sh
make deploy                           # = make kindle-build + scripts/deploy.sh
make deploy KINDLE_IP=10.0.0.42 DEPLOY_ARGS="--no-reboot"
```

`deploy.sh` streams the image to `/mnt/us/kindling/rootfs.ext3.new` (via
`.part`, md5-checked). It refreshes `/mnt/us/emergency.sh` if it changed
(after `sh -n` / `busybox sh -n`, and md5-checked on the device before it is
renamed into place), then reboots.

The live `rootfs.ext3` is loop-mounted read-write while Code Kindling runs, so
it is never overwritten. Instead, at the next boot `emergency.sh` swaps
`.new` into place before mounting it and keeps the old image as
`rootfs.ext3.old`, and writes `kindling/update.trial`. If the new image
fails the checks (stock `e2fsck -p`, mount, runit stages, pre-flight exec),
it is renamed to `rootfs.ext3.bad`, the old image is restored, and stock
boots once. If it boots but never reaches "boot good" (launcher up 60 s,
screen drawn, a touch), the next boot rolls back to `rootfs.ext3.old` the
same way. The same command works whether the device is running stock or
Code Kindling.

### 3b. Optional: switch before the Amazon UI starts (early boot hook)

Kindle on STOCK with USBNetwork, in this order (each step must pass before
the next):

```sh
scripts/install-early-boot.sh --check-only  # 1. read-only pre-checks: PASS/FAIL + expected values
scripts/rehearse-early-gate.sh              # 2. the gate on your unit, two dummy jobs, no reboot
                                            #    (--dry-run shows it; --cleanup if interrupted)
scripts/install-early-boot.sh --dry-run     # 3. shows every remote command
scripts/install-early-boot.sh               #    (first reboot: emergency.sh without the marker)
scripts/uninstall-early-boot.sh             # to go back to the bridge-only path
```

This adds one upstart task to the stock root (p1),
`/etc/upstart/kindling-early.conf`, and changes nothing else there. It runs
`emergency.sh --early` on `starting system_setup`, before dbus, X, lab126
and the framework. Code Kindling then starts about 14–16 s after power-on,
and the stock UI never shows. Read
[the early boot design](specs/2026-11-29-early-boot-design.md) first and
follow its staged on-device test plan once: pre-checks → gate rehearsal →
install with emergency.sh lacking the `KINDLING_EARLY_API=1` marker → no
flag → broken image → USB escape → happy path → uninstall.

All three scripts survive a dropped ssh session: the device side always puts
`/` back to read-only, and the host then reports what is really on p1. If one
says `/` may still be read-write, run `mntroot ro` on the device (or a clean
`reboot`); don't hold the power button until it is read-only.

**What survives an update.** The whole rootfs image is replaced, so nothing
saved under `/etc`, `/root` or `/var` in the image survives. Persistent state
lives on the user partition (`/mnt/us` = `/mnt/storage`, `kindling/`):

| State | File on storage |
|---|---|
| Saved WiFi networks | `kindling/wpa_supplicant.conf` (wpa_supplicant `-c`; see below) |
| SSH host keys | `kindling/dropbear/` |
| SSH authorized keys | `kindling/authorized_keys` (copied in by stage 1) |
| Sleep timeout etc. | `kindling/settings.conf` |
| KOReader settings, history | `kindling/koreader/` (`KO_HOME`) |

WiFi networks: `/etc/wpa_supplicant/wpa_supplicant.conf` in the image is only
the template. Stage 1 creates `kindling/wpa_supplicant.conf` from it on first
boot. If no storage file exists yet, stage 1 first migrates, once, any
networks an older image had saved in `/etc`. It takes them from the running
rootfs, or from `kindling/rootfs.ext3.old` (loop-mounted read-only), and
writes `kindling/.wpa_supplicant.migrated`. To forget all networks, delete
`kindling/wpa_supplicant.conf` and reboot. A fresh file is created from the
template; nothing is migrated again. If the storage is not mounted,
wpa_supplicant falls back to the template path in the rootfs (logged), and
anything saved then is lost at the next update. The FAT partition has no Unix
permissions, so the file is readable by anyone with the USB drive. It holds
only `psk=<64 hex>` (the PBKDF2 key, never the passphrase), but that key is
enough to join that network: treat the drive accordingly.

Not persisted (by design): the frontlight control file (`/tmp`; powerd
adopts the hardware brightness at start, independent of the rootfs), the launcher's SSH on/off toggle (`sv down`, back on at every
boot), and the root password. `passwd` writes `/etc/shadow` in the image, so a
changed password resets to `kindling` at the next update. Use
`kindling/authorized_keys` instead. A `/etc/runit/1.local` hook is also lost
at the next update.

### 4. Recover

The full table is in [RECOVERY.md](RECOVERY.md). In short:

* **To get back to stock: plug in USB, hold power 20 s; the Kindle boots
  stock in USB drive mode; delete `kindling/boot.flag`.** (Booting while a
  cable or charger is connected always gives stock, by design, unless
  `kindling/usb-escape.disabled` exists.)
* **Back to stock from a working system:** delete
  `/mnt/us/kindling/boot.flag`, then `reboot`. The launcher's "Boot to stock
  Kindle" setting does the same.
* **Hangs at boot / no display / no touch:** hold power for about 20 s.
  After 3 boots that never reached "boot good" the switcher disables
  `boot.flag` by itself.
* **Previous build:** `mv rootfs.ext3.old rootfs.ext3` in `/mnt/us/kindling`
  (from stock or Code Kindling, then reboot).
* **Logs:**
  * `/mnt/us/kindling/boot.log` (switcher + runit stage scripts, capped)
  * `/mnt/us/kindling/last-boot.log` (stage 1 log + last 200 lines of
    service output; the full output is `/run/kindling/runsvdir.log` in RAM)
  * `logread` on the device (syslog ring buffer)
* **Stock p1 broken:** `idme --postmode diags`, reboot, then `dd` back
  `stock-backup.img`, which needs a shell on a working p1 (see
  RECOVERY.md); keep a copy of `stock-backup.img` off the device.

## Layout

| Path | What |
|------|------|
| `configs/kindle_pw2_defconfig` | device config. Edit it directly, or use `make kindle-menuconfig` and then `make kindle-savedefconfig` |
| `configs/kindle_pw2_qemu_defconfig` | **generated** (`make qemu-defconfig`): the device config plus `board/qemu/qemu.fragment` |
| `external.desc`, `external.mk`, `Config.in`, `package/` | BR2_EXTERNAL tree `CODE_KINDLING`: runit, libkindle-eink, kindling-powerd, kindling-launcher, kindling-splash, kindling-koreader-compat |
| `src/` | our C code. The packages build it with `SITE_METHOD = local` |
| `board/kindle/pw2/rootfs-overlay/` | copied verbatim into the rootfs: runit stages, `/etc/sv/*`, wpa_supplicant.conf, ... |
| `board/kindle/pw2/stock-addons/` | files for the STOCK root, not the image: `kindling-early.conf` (installed by `scripts/install-early-boot.sh`) |
| `board/kindle/pw2/post-build.sh` | stock modules and firmware, KOReader (OTA updater disabled), runit wiring, enabling services, font symlink |
| `board/qemu/` | QEMU overlay (eth0, serial getty), `run-qemu.sh`, `smoke-test.sh` |
| `board/host/` | host-compiler and `crypt.h` workarounds |
| `scripts/` | `emergency.sh` (boot switcher), `setup-first-time.sh`, `backup-stock.sh`, `extract-modules.sh`, `fetch-koreader.sh`, `deploy.sh`, `install-early-boot.sh` / `uninstall-early-boot.sh` (optional p1 hook; `--check-only` pre-checks), `rehearse-early-gate.sh` (gate rehearsal before installing it) |

## Cross compiler

* `output/host/bin/arm-buildroot-linux-gnueabi-gcc`, also available as
  `arm-linux-gnueabi-gcc`
* sysroot: `output/staging`
* CMake toolchain file: `output/host/share/buildroot/toolchainfile.cmake`
* ABI: **softfp** (`-mcpu=cortex-a9 -mfpu=neon -mfloat-abi=softfp`),
  glibc 2.38, loader `/lib/ld-linux.so.3`. This matches stock FW 5.12.2.2
  and KOReader `kindlepw2`. Why glibc 2.38 works on kernel 3.0.35 is
  explained in [TOOLCHAIN.md](TOOLCHAIN.md).
* Code running on the 3.0 kernel must tolerate ENOSYS for syscalls newer
  than 3.0, for example `getrandom`.

## Adding a package to the BR2_EXTERNAL tree

1. Create `package/<name>/Config.in` with `config BR2_PACKAGE_<NAME>`
   (and `select` its dependencies).
2. Create `package/<name>/<name>.mk`. For code in `src/<name>`, copy
   `package/kindling-powerd/kindling-powerd.mk`. It shows:
   * `SITE = $(BR2_EXTERNAL_CODE_KINDLING_PATH)/src/<name>` and
     `SITE_METHOD = local`
   * `$(KINDLING_MAKE_ENV)`: the cross CC/AR/CFLAGS passed as environment
   * `$(KINDLING_FREETYPE_FLAGS)` and `$(KINDLING_GIT_VERSION)` from
     `external.mk`

   Start the build with `make clean`, because host test builds leave
   objects in `src/`. For third-party code, see `package/runit/`.
3. Add a `source` line to the top-level `Config.in`, and
   `BR2_PACKAGE_<NAME>=y` to `configs/kindle_pw2_defconfig`.
4. Iterate on one package with
   `make -C buildroot O=$PWD/output BR2_EXTERNAL=$PWD <name>-rebuild all`,
   or just run `make kindle-build`.

## Services

* runit service directories live in `rootfs-overlay/etc/sv/<name>/`.
* `post-build.sh` enables services in `/etc/service`. The list is:
  syslogd, klogd, kindling-logkeeper, usbnet, dropbear, wpa_supplicant,
  wpa_actions, udhcpc. kindling-powerd
  and kindling-launcher are added automatically once their binaries exist.
* WiFi DHCP: `udhcpc` only runs while wpa_supplicant reports
  `wpa_state=COMPLETED`; otherwise it sleeps quietly. `wpa_actions`
  (`wpa_cli -a /etc/wpa_supplicant/action.sh`) restarts it on CONNECTED /
  DISCONNECTED, and so does the launcher after switching networks.
* WiFi config: `wpa_supplicant -c /mnt/storage/kindling/wpa_supplicant.conf`
  (`update_config=1`, so `wpa_cli save_config` writes back there: tmp file +
  rename, which vfat supports). See "What survives an update" above.
* SSH login mode (`etc/sv/dropbear/run`): a non-empty
  `/root/.ssh/authorized_keys` means `dropbear -s` (key-only) plus
  `kindling-firewall open` (tcp/22 + ping on wlan0); otherwise password
  logins and `kindling-firewall close`. The `finish` script closes the port
  when dropbear stops (launcher SSH toggle). `kindling-firewall` uses
  `iptables` if the image has one, otherwise the stock binary via
  `chroot /proc/1/root /usr/sbin/iptables`; it never flushes the stock rules
  or changes their policy. Host tests: `tests/scripts/ssh-firewall.sh`.
* SFTP: gesftpserver provides `/usr/libexec/sftp-server` for dropbear, so
  `scp` (SFTP mode, the OpenSSH ≥ 9 default) and `sftp` work.
* To change the list, edit `SERVICES` in `post-build.sh`, or pass `name` /
  `-name` through `BR2_ROOTFS_POST_SCRIPT_ARGS` (the QEMU config drops the
  wifi and usbnet services this way).

## Boot contract (with `scripts/emergency.sh`)

* The switcher chroots in and runs `/etc/runit/1`, then `2`, then `3`, while
  the stock upstart stays PID 1.
* **Stage 1** is idempotent and always exits 0. It:
  * mounts only what is missing
  * starts `kindling-splash` in the background (the ASCII splash; its boot
    steps fill in live, see [src/kindling-splash/README.md](../src/kindling-splash/README.md))
  * loads modules listed in `/etc/modules`
  * binds `/mnt/storage` onto `/mnt/us` (KOReader's home)
  * installs `authorized_keys`
  * reports `kindling-splash --step runit ok` as its last step
* **Stage 2** sends service output to `/run/kindling/runsvdir.log` (tmpfs,
  capped by kindling-logkeeper) and execs `runsvdir`. It does **not** touch
  `boot.attempts`: only kindling-launcher's "boot good" (60 s up + full
  refresh + touch) deletes it, together with `update.trial`.
* **`reboot` / `poweroff`** (kindling-shutdown) record the request in
  `/run/runit/` and end stage 2. Avoid `reboot -f` (skips the clean unmount
  of the FAT partition).
* **Stage 3** stops services and saves the log tail. Under the switcher
  (`KINDLING_SUPERVISED=1`) it returns; the switcher kills what is left in
  the root, unmounts everything, remounts p4 read-only and does `reboot -f`
  / `poweroff -f`. Otherwise (not PID 1, not supervised) it unmounts storage
  and does that itself.
* **The image** must stay readable by the stock `e2fsck` 1.41.10 (run before
  every mount): `BR2_TARGET_ROOTFS_EXT2_MKFS_OPTIONS` disables newer ext4-era
  features and `post-image.sh` fails the build if one slips in.
* **`/sbin/init`** also works as PID 1 (QEMU or a direct boot, via
  `runit-init`), and emulates runit when it is not PID 1.
