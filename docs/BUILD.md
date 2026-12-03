# Building Code Kindling

The build reference: host prerequisites, make targets, the repository's
Buildroot tree, services and the boot contract. To install on a Kindle see
[INSTALL.md](INSTALL.md); for tests and the day-to-day loop see
[DEVELOPMENT.md](DEVELOPMENT.md).

## Host prerequisites

* Linux host: aarch64 or x86_64, with git, make, gcc/g++, python3, rsync,
  wget/curl, unzip, ssh, debugfs (e2fsprogs) and the libcrypt runtime.
* No sudo is needed. The Makefile works around gcc ≥ 15 (C23 default), a
  missing `crypt.h`, and a missing or broken cmake. See `board/host/` and
  `make host-tools`.
* The stock kernel modules and firmware of your device, copied with
  `scripts/extract-modules.sh` (over SSH from stock, or
  `--from-image stock-backup.img`) into `board/kindle/pw2/stock-modules/` and
  `stock-firmware/`. They are gitignored and copied into the image when it is
  built. Without them the build still succeeds, but you get no EPDC, touch,
  WiFi or USB networking.

## Reaching the Kindle (USB networking)

The host scripts (`deploy.sh`, `setup-first-time.sh`, the early-boot and
splash installers, ...) talk to the Kindle as root over SSH at
`KINDLE_IP` (default `192.168.15.244`): USBNetwork on stock, the `usb`
service in Code Kindling (USB usage: Network). Give the host side of the cable
`192.168.15.201/24` (`sudo ip addr add 192.168.15.201/24 dev usb0`; the
interface name may differ). If a script says it "cannot reach" the device,
check that, then `ssh root@192.168.15.244`. Details:
[INSTALL.md](INSTALL.md#1-what-you-need).

## Make targets

```sh
make buildroot-setup   # clone Buildroot 2024.02.13 into ./buildroot (+ host-tools)
make kindle-build      # -> output/images/rootfs.ext3 (ext3, 200 MiB, ~115 MiB used)
make kindle-menuconfig # tweak the device config, then: make kindle-savedefconfig
make deploy            # kindle-build + scripts/deploy.sh (KINDLE_IP=..., DEPLOY_ARGS=...)
make test              # every host test suite (see DEVELOPMENT.md)
make host-mupdf        # MuPDF 1.22.0 for the host tests -> output/host-mupdf (part of make test)
make cross-mupdf-link  # the reader's target link line, against a built output/
make qemu-build        # optional: vexpress-a9 kernel + same userspace -> output-qemu/images
make qemu-smoke        # boot it twice (runit as PID 1, and as a child like under upstart);
                       # ssh with the password, then key-only with a fresh key
make qemu-run          # interactive QEMU; ssh -p 2222 root@localhost
make clean             # remove ./output and ./output-qemu
make distclean         # clean + remove ./buildroot and ./.host-tools
```

* The first build takes about 20 min on a 5-core aarch64 machine. Rebuilds
  take 1–2 min.
* **Our packages rebuild only when `git describe` changes.** They are local
  packages (`SITE_METHOD = local`) whose version is the repository's
  `git describe --always --tags --dirty`: commit before `make kindle-build`,
  or force one with `make -C buildroot O=$PWD/output BR2_EXTERNAL=$PWD
  <name>-rebuild all`.
* `host-mupdf` builds MuPDF with the same options as the image's
  `kindling-mupdf` package (`package/kindling-mupdf/xcflags.mk`): bundled
  third-party libraries, no CJK/Noto fonts, no JavaScript, static. It takes
  the source tarball from Buildroot's download directory (downloading it, and
  `host-lzip` if the host has no `lzip`, on first use). The reader's link
  flags are in `package/kindling-mupdf/README.md`.
* `/etc/kindling-release` in the image records the git revision.
  `post-build.sh` rewrites it on every `make kindle-build`. The splash screen
  and the launcher (Settings, `--version`) read it at run time, so they always
  match the image even if their package was not rebuilt. Commit before
  building, or it says `-dirty`.
* SSH into the image: without keys, root logs in with the password
  `kindling`, **over the USB cable only**. With keys in
  `<storage>/kindling/authorized_keys`, key-only over USB and WiFi. Details:
  [RECOVERY.md](RECOVERY.md#ssh-key-only-over-wifi-password-over-usb-only).

## What survives an update

The whole rootfs image is replaced, so nothing saved under `/etc`, `/root`
or `/var` in the image survives. Persistent state lives on the user
partition (`/mnt/us` = `/mnt/storage`, `kindling/`; the full list is in
[ARCHITECTURE.md](ARCHITECTURE.md#storage-kindling-on-the-user-partition)):

| State | File on storage |
|---|---|
| Saved WiFi networks | `kindling/wpa_supplicant.conf` (wpa_supplicant `-c`; see below) |
| SSH host keys | `kindling/dropbear/` |
| SSH authorized keys | `kindling/authorized_keys` (copied in by stage 1) |
| Settings | `kindling/settings.conf`, `kindling/reader/settings.conf` |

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

The frontlight level is saved by powerd to `kindling/frontlight` and
restored at start (the control file itself is in `/tmp`).

Not persisted (by design): the root password. `passwd` writes
`/etc/shadow` in the image, so a changed password resets to `kindling` at
the next update. Use `kindling/authorized_keys` instead. A
`/etc/runit/1.local` hook is also lost at the next update.

## Layout

| Path | What |
|------|------|
| `configs/kindle_pw2_defconfig` | device config. Edit it directly, or use `make kindle-menuconfig` and then `make kindle-savedefconfig` |
| `configs/kindle_pw2_qemu_defconfig` | **generated** (`make qemu-defconfig`): the device config plus `board/qemu/qemu.fragment` |
| `external.desc`, `external.mk`, `Config.in`, `package/` | BR2_EXTERNAL tree `CODE_KINDLING`: runit, libkindle-eink, kindling-powerd, kindling-launcher, kindling-splash, kindling-mupdf, kindling-reader, kindling-reader-fonts |
| `src/` | our C code. The packages build it with `SITE_METHOD = local` |
| `board/kindle/pw2/rootfs-overlay/` | copied verbatim into the rootfs: runit stages, `/etc/sv/*`, wpa_supplicant.conf, ... |
| `board/kindle/pw2/stock-addons/` | files for the STOCK root, not the image: `kindling-early.conf` (installed by `scripts/install-early-boot.sh`) |
| `board/kindle/pw2/post-build.sh` | stock modules and firmware, runit wiring, enabling services, font symlink |
| `board/qemu/` | QEMU overlay (eth0, serial getty), `run-qemu.sh`, `smoke-test.sh` |
| `board/host/` | host-compiler and `crypt.h` workarounds |
| `scripts/` | `emergency.sh` (boot switcher), `setup-first-time.sh`, `backup-stock.sh`, `extract-modules.sh`, `deploy.sh`, `install-early-boot.sh` / `uninstall-early-boot.sh` (optional p1 hook; `--check-only` pre-checks), `rehearse-early-gate.sh` (gate rehearsal before installing it), `install-boot-splash.sh` / `uninstall-boot-splash.sh` (optional p1 splash swap); `lib/` holds their shared helpers |

## Cross compiler

* `output/host/bin/arm-buildroot-linux-gnueabi-gcc`, also available as
  `arm-linux-gnueabi-gcc`
* sysroot: `output/staging`
* CMake toolchain file: `output/host/share/buildroot/toolchainfile.cmake`
* ABI: **softfp** (`-mcpu=cortex-a9 -mfpu=neon -mfloat-abi=softfp`),
  glibc 2.38, loader `/lib/ld-linux.so.3`. This matches stock FW 5.12.2.2. Why glibc 2.38 works on kernel 3.0.35 is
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
  syslogd, klogd, kindling-logkeeper, usb, dropbear, wpa_supplicant,
  wpa_actions, udhcpc, ntp. kindling-powerd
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
  when dropbear stops (Settings → Network → SSH off). `kindling-firewall` uses
  `iptables` if the image has one, otherwise the stock binary via
  `chroot /proc/1/root /usr/sbin/iptables`; it never flushes the stock rules
  or changes their policy. Host tests: `tests/scripts/ssh-firewall.sh`.
* Services a setting can switch off keep themselves down: their run script
  reads the setting with `/usr/sbin/kindling-setting` and, when it is off,
  runs `sv down .` and sleeps, so the choice survives a reboot. dropbear
  (`KINDLING_SSH=0`), ntp (`KINDLING_NTP=0`), and wpa_supplicant,
  wpa_actions and udhcpc (`KINDLING_AIRPLANE=1`). Host tests:
  `tests/scripts/net-services.sh`, `wifi-services.sh`, `clock-services.sh`.
* SFTP: gesftpserver provides `/usr/libexec/sftp-server` for dropbear, so
  `scp` (SFTP mode, the OpenSSH ≥ 9 default) and `sftp` work.
* To change the list, edit `SERVICES` in `post-build.sh`, or pass `name` /
  `-name` through `BR2_ROOTFS_POST_SCRIPT_ARGS` (the QEMU config drops the
  wifi and usb services this way).

## Boot contract (with `scripts/emergency.sh`)

* The switcher chroots in and runs `/etc/runit/1`, then `2`, then `3`, while
  the stock upstart stays PID 1.
* **Stage 1** is idempotent and always exits 0. It:
  * mounts only what is missing
  * starts `kindling-splash` in the background (the ASCII splash; its boot
    steps fill in live, see [src/kindling-splash/README.md](../src/kindling-splash/README.md))
  * loads modules listed in `/etc/modules`
  * binds `/mnt/storage` onto `/mnt/us` (the stock path)
  * installs `authorized_keys`
  * reports `kindling-splash --step runit ok` as its last step
* **Stage 2** sends service output to `/run/kindling/runsvdir.log` (tmpfs,
  capped by kindling-logkeeper) and execs `runsvdir`. It does **not** touch
  `boot.attempts`: only kindling-launcher's "boot good" (60 s up + full
  refresh + touch) deletes it, together with `update.trial`. Then, if less
  than `rootfs.ext3` + 64 MB is free on the storage, it also deletes
  `rootfs.ext3.old` so the next update fits (`deploy.sh` does the same
  before uploading when the image + 16 MiB doesn't fit).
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
