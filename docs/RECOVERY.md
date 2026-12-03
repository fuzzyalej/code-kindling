# Code Kindling: boot-switching and recovery

This document covers `scripts/emergency.sh` (the dual-boot switcher), how it
fails safe, how to get back to stock, and the on-device checks still needed.

## TL;DR recovery

**To get back to stock: plug in USB, hold power 20 s; the Kindle boots stock
in USB drive mode; delete `kindling/boot.flag`.**

**Before deleting `kindling/` (or reformatting the drive), copy your books out.**
They are in `kindling/documents.img`, not in `documents/`: deleting
`kindling/` deletes them. Copy the image to your computer and open or mount
it there, or use USB usage: Files and copy the drive's contents.

| Situation | What to do |
|---|---|
| Anything (no SSH, frozen, blank screen, no touch) | **Plug in the USB cable, hold power ~20 s.** With a cable or charger connected at boot the switcher always stays on stock (USB escape hatch), so the Kindle comes up in stock USB drive mode. Delete `kindling/boot.flag` from the drive, eject. |
| Code Kindling hangs, crashes, or has no working display/touch | Hold power ~20 s to force a reboot. A boot only counts as good once the launcher has run 60 s, drawn a full screen and received a touch; after **3** boots that didn't get there the switcher renames `kindling/boot.flag` to `boot.flag.disabled` by itself and stock boots. |
| You want stock back now | Settings → Boot to stock Kindle. From Code Kindling SSH: `rm /mnt/storage/kindling/boot.flag && reboot`. From stock SSH: `rm /mnt/us/kindling/boot.flag`. |
| A new image (deploy.sh) misbehaves | Reboot (hold power 20 s if needed) **without touching the screen**: its first boot never reached "boot good", so the next boot restores `rootfs.ext3.old` automatically (`update.trial`). |
| Stock rootfs (p1) broken | Code Kindling and the switcher never write p1 (only the optional host-run install scripts below add or swap a few files), so this should not happen through them. If it does: the usual recovery, `idme --postmode diags && reboot` into diags (p2) and `dd if=/mnt/us/kindling/stock-backup.img of=/dev/mmcblk0p1 bs=1M`, **needs a working shell, which a broken p1 usually doesn't give you** (circular). Keep a copy of `kindling/stock-backup.img` **off the device** (copy it to your computer right after `backup-stock.sh`: `ssh root@192.168.15.244 cat /mnt/us/kindling/stock-backup.img > stock-backup.img`; stock has no SFTP server for `scp`) and be prepared to restore via the Kindle's USB download/serial recovery mode, which is outside this project. |
| Remove Code Kindling completely | See [INSTALL.md](INSTALL.md#9-uninstalling): from stock, run `scripts/uninstall-early-boot.sh`, `scripts/uninstall-boot-splash.sh`, `scripts/uninstall-p1-screens.sh` and `scripts/uninstall-wfm-splash.sh` if you installed them (the last one before deleting `kindling/`: its backup is in `kindling/wfm-backup/`), keep a copy of `kindling/stock-backup.img`, then delete `/mnt/us/emergency.sh` and `/mnt/us/kindling/`. If the jailbreak came with its own `emergency.sh`, `setup-first-time.sh` kept it as `kindling/emergency.sh.orig`; move it back. |
| Locked out of SSH (key-only mode, key lost or wrong) | Plug in USB, hold power ~20 s (stock, USB drive mode). Delete or fix `kindling/authorized_keys` on the drive. Without it, stage 1 also removes `/root/.ssh/authorized_keys` at the next Code Kindling boot, and dropbear goes back to root password login (`kindling`), **over the USB cable only**. |
| SSH over WiFi doesn't answer | Only works in key-only mode (`kindling/authorized_keys` present): check `cat /run/kindling/ssh-mode` (`key`) and `kindling-firewall status` (`open`) over USB. Otherwise the stock firewall drops new connections on wlan0. |
| Early boot hook installed and misbehaving (stock boot delayed, odd early switch) | Rename `/mnt/us/emergency.sh` from USB drive mode: the hook and the bridge then do nothing. Remove the hook with `scripts/uninstall-early-boot.sh` (stock SSH), `mntroot rw; rm -f /etc/upstart/kindling-early.conf; mntroot ro` (stock shell) or `chroot /proc/1/root /bin/sh -c 'mntroot rw; rm -f /etc/upstart/kindling-early.conf; mntroot ro'` (Code Kindling shell). See [the early boot design](EARLY-BOOT.md#manual-recovery). |
| Boot splash swapped (`scripts/install-boot-splash.sh`): the Code Kindling splash also shows on stock boots, or you want the Amazon splash back | Cosmetic only: nothing boots differently. Undo with `scripts/uninstall-boot-splash.sh` (stock SSH): it copies `/opt/amazon/low_level_screens/splash.png.amazon` back over `splash.png`, checks the md5, then deletes the backup. By hand from a stock shell: `cd /opt/amazon/low_level_screens; mntroot rw; cp splash.png.amazon splash.png.tmp && mv splash.png.tmp splash.png && sync; md5sum splash.png splash.png.amazon` (same md5 twice, `a0208c77…` on FW 5.12.2.2) `&& rm splash.png.amazon; mntroot ro` (from Code Kindling's shell: inside `chroot /proc/1/root`). **Undo it before any Amazon OTA update.** If `splash.png.amazon` is gone too, take `splash.png` out of the p1 backup on a PC: `debugfs -R "dump /opt/amazon/low_level_screens/splash.png splash.png" stock-backup.img`, then copy it back as above. |
| Low level screens swapped (`scripts/install-p1-screens.sh`): our critbatt/reboot/repair/update screens, or you want Amazon's back | Cosmetic only. Undo with `scripts/uninstall-p1-screens.sh` (stock SSH): for every `/opt/amazon/low_level_screens/<name>.png.amazon` it copies the backup back over `<name>.png`, checks the md5, then deletes the backup. By hand from a stock shell, per screen (e.g. `critbatt`): `cd /opt/amazon/low_level_screens; mntroot rw; cp critbatt.png.amazon critbatt.png.tmp && mv critbatt.png.tmp critbatt.png && sync; md5sum critbatt.png critbatt.png.amazon` (same md5 twice) `&& rm critbatt.png.amazon; mntroot ro`. Amazon's md5s on FW 5.12.2.2 (also in p1's `/opt/factory/rootfs_md5_list`): critbatt `f1ca46f4…`, reboot `f84f204a…`, repair `8f43dda6…`, update_initial `d6b35823…`, update_success `1bbfb83d…`, update_failure `1d49571d…`. **Undo it before any Amazon OTA update.** Without a backup: `debugfs -R "dump /opt/amazon/low_level_screens/<name>.png <name>.png" stock-backup.img` on a PC. |
| Early logo swapped (`scripts/install-wfm-splash.sh`): our splash at ≈4.4 s, or you want Amazon's first logo back | Cosmetic only: nothing boots differently, and even a missing or broken `splash.raw.gz` only makes `recovery-util` draw its built-in Amazon logo. Undo with `scripts/uninstall-wfm-splash.sh` (from Code Kindling or stock SSH; `--from FILE` takes the host copy, `~/kindling-backup/wfm/splash.raw.gz.amazon`). By hand, only after the boot finished (the `display` job mounts this FAT at ≈10 s), from a stock shell or inside `chroot /proc/1/root`, **never with Amazon's `wfm_mount`** (it uses the fixed `/dev/loop/1` and can `mkdosfs` it): pick a free loop yourself (**not** `losetup -f`: busybox 1.28.3 only tries `/dev/loopN` and names a `/dev/loop0` that doesn't exist, while stock's nodes are `/dev/loop/N` and loop0–8 are all in use): `ls /sys/block/loop9/loop` must fail (no such directory = free; else try 10, 11, …), `ls -l /dev/loop/9` must show `b` and `7, 9`; then `L=/dev/loop/9; losetup -o 29626368 $L /dev/mmcblk0; cat /sys/block/loop9/loop/offset /sys/block/loop9/loop/backing_file` (must print `29626368` and `/dev/mmcblk0`; otherwise `losetup -d $L` and stop), `mkdir -p /tmp/w && mount -t vfat $L /tmp/w && cp /mnt/base-us/kindling/wfm-backup/splash.raw.gz.amazon /tmp/w/images/splash.raw.gz.tmp && mv /tmp/w/images/splash.raw.gz.tmp /tmp/w/images/splash.raw.gz && sync; md5sum /tmp/w/images/splash.raw.gz` (`e36eb171…` on FW 5.12.2.2)`; umount /tmp/w; losetup -d $L`. **Never `dd` into the region**: p1 starts at the very next byte. A language change in the Amazon UI or a factory reset rewrites this file with Amazon's own (and `wfm_erase` in factory/ship shutdowns erases the region, which the stock `display` job then re-creates): re-run `scripts/install-wfm-splash.sh` afterwards if you want ours back. |
| Early boot hook: stock hangs at the Amazon splash on **every** boot, cable or not | The hook's gate was never released. Nothing in software reaches this state (USB drive mode, USB networking and WiFi all start after the gate): only the serial console. The hook is bounded (45 s SIGKILL, no FUSE) to make this impossible, and `scripts/rehearse-early-gate.sh` checks the mechanism on your unit before you install; **run it first**. |
| Early boot hook: Code Kindling stopped starting early, boot.log says `user partition suspect` | Stock reported the FAT on p4 as damaged (`/var/local/system/FSCK_FAIL_STARTUP`, `/var/local/USERSTORE_READONLY`, or `/mnt/base-us` mounted read-only). Early mode stays on stock (and the bridge does not switch that boot) so the stock side can deal with it. Back up the drive, let stock repair it (or `dosfsck` it on a PC), then from stock SSH remove the flag file once the drive is healthy. |
| `/` (p1) may be read-write after an interrupted install/uninstall/rehearsal | `mntroot ro` from a stock shell, or a clean `reboot`. **Don't hold the power button** while it is read-write (p1 is `barrier=0,data=writeback`). The scripts trap signals and always try to remount read-only themselves; they tell you when they couldn't confirm it. |
| WiFi forgets networks / wrong networks | Saved networks live in `kindling/wpa_supplicant.conf` on the drive and survive updates. Delete it (from Code Kindling: `rm /mnt/storage/kindling/wpa_supplicant.conf && reboot`; from stock USB drive mode: delete `kindling/wpa_supplicant.conf`) to reset to "no networks". Then add them again in Settings → Network → WiFi or with `kindling/wifi.txt`. `kindling/last-boot.log` shows whether stage 1 created or migrated it, or fell back to the rootfs because storage was not mounted. |
| What happened? | Read `/mnt/us/kindling/boot.log` (switcher, capped at 256 KiB + `.old`; every line has `up=<seconds since boot>`, early-hook lines start with `early:`) and `kindling/last-boot.log` (stage 1 + last 200 lines of service output). |

By design, **booting with a cable or charger plugged in gives stock**. If you
want Code Kindling while charging, create `kindling/usb-escape.disabled` (this
also disables the escape hatch, so only the 3-boot guard and SSH remain).

Note: while `/mnt/us/emergency.sh` exists, the jailbreak hotfix **skips its own
self-repair** (permissions, gandalf/KMC fixups), because its pre-start does
`return 0` right after running us. If the hotfix needs re-applying, temporarily
rename `emergency.sh` and reboot once.

## SSH: key-only over WiFi, password over USB only

The stock kernel's netfilter rules stay active under the switcher (see
[DEVICE-FACTS.md](DEVICE-FACTS.md)). They accept everything on `usb0` and
`lo` but only RELATED/ESTABLISHED traffic on `wlan0`. Code Kindling leaves
them in place (stock services expect them when the switcher falls back to
stock), and only adds two rules of its own:

* **No `kindling/authorized_keys`**: dropbear allows root password login
  (`kindling`), and wlan0 stays closed, so SSH works **over the USB cable
  only**.
* **`kindling/authorized_keys` present and non-empty**: stage 1 copies it to
  `/root/.ssh/authorized_keys`. The dropbear service then starts with `-s`
  (no password logins) and runs `kindling-firewall open`, which inserts
  `INPUT -i wlan0 -p tcp --dport 22 -j ACCEPT` and an ICMP echo-request
  ACCEPT (checked with `-C` first, so it never adds duplicates). SSH then
  works over WiFi and USB, **with keys only**.
* `sv down dropbear` (the launcher's SSH toggle) runs the service's `finish`
  script, which runs `kindling-firewall close` (`-D` for both rules). The
  same happens at stage 3.
* The image has no iptables binary. `kindling-firewall` uses the stock one
  through the stock root: `chroot /proc/1/root /usr/sbin/iptables`. When
  runit is PID 1 (QEMU, direct boot), `/proc/1/root` is our own root, so it
  logs `no iptables` and does nothing.
* The mode in use is in `/run/kindling/ssh-mode` (`key` / `password`). The
  launcher shows it in Settings → Network (SSH row) and in System
  information.
* SSH can be switched off in Settings → Network → SSH (`KINDLING_SSH=0`,
  kept across reboots). To get it back without the UI, boot stock with the
  cable in and delete the `KINDLING_SSH=0` line from `kindling/settings.conf`.

To add keys: put them (one per line, OpenSSH format) in
`kindling/authorized_keys` on the USB drive (`/mnt/us/kindling/authorized_keys`
from stock, `/mnt/storage/kindling/authorized_keys` from Code Kindling), then
reboot or `sv restart dropbear`. If you edit the storage file from Code
Kindling, also copy it to `/root/.ssh/authorized_keys`. Before relying on WiFi, check over USB that key login works:
`ssh -i ~/.ssh/id_ed25519 root@192.168.15.244`.

## How the switch happens

```
upstart (PID 1)
 └─ framework_ready ─▶ kmc.conf / bridge.conf pre-start
       └─ /bin/sh /mnt/us/emergency.sh            ← phase 1, synchronous, ~ms
            flag? lock? attempts<3? rootfs.ext3(.new/.old)?
            USB cable/charger? OTA pending/running?  -> stay stock
            copy self to /tmp/kindling/emergency.sh
            setsid sh /tmp/kindling/emergency.sh --handoff &   ; exit 0
                 └─ phase 2 (detached supervisor, never PID 1)
                      USB? OTA? (again)
                      restore .old after an interrupted rollback
                      update.trial + attempts>=1 → roll back to .old
                      rootfs.ext3.new → rootfs.ext3 (+ update.trial)
                      free loop device?  /sbin/e2fsck -p (rc>=4 → stock)
                      loop-mount rootfs.ext3 rw at /tmp/kindling/root
                      verify /etc/runit/{1,2} executable, /bin/sh present
                      pre-flight: chroot sh -c 'exit 0', kindling-launcher --version
                      USB? OTA? (last look)
                      boot.attempts += 1
                      ── point of no return for stock ──
                      stop framework lab126_gui x wifid powerd cmd todo archive rcm
                           otav3 dpmd appmgrd otaupd tmd volumd pillow webreader mesquite
                      kill leftover wpa_supplicant (and Xorg once x is stopped)
                      bind /proc /sys /dev (/dev/pts) and p4 → <root>/mnt/storage
                      chroot <root> /etc/runit/1
                      chroot <root> /etc/runit/2      (runsvdir; waits)
                      chroot <root> /etc/runit/3      (stops services, returns)
                      kill what is left in <root>, unmount all below <root>
                      (newest first), umount -d <root>, remount p4 ro, sync
                      reboot -f | poweroff -f          (per <root>/run/runit/)
```

### The PID-1 problem and the chosen design: chroot supervisor

`emergency.sh` runs as a child of upstart. That rules out:

* **switch_root**: it only works as PID 1 and needs an initramfs root.
* **pivot_root + exec runit**: pivot_root works in any process, but the
  exec'd runit would still *not* be PID 1. `runit(8)` refuses to run unless it
  is PID 1, and upstart (the real PID 1) would keep its cwd/root inside the old
  root. Undoing a failed pivot back to a working stock system is also very
  hard.
* **Replacing PID 1**: upstart can only re-exec *itself* (`telinit u`), not
  some other init.

So upstart **stays PID 1** and just idles once the Amazon jobs are stopped.
The detached `emergency.sh --handoff` process does runit(8)'s job: it runs the
three stage scripts in a chroot, one after another. Consequences:

* Orphaned processes inside the chroot re-parent to upstart, which reaps them. No zombies.
* The other worker's stages already tolerate this: they don't need PID 1,
  and they accept /proc, /sys, /dev and /mnt/storage being mounted already.
* **Shutdown/reboot from inside Code Kindling must use the syscall forms**:
  `reboot -f` / `poweroff -f` (busybox; `reboot(2)` works fine from a chroot).
  Plain `reboot`/`poweroff`/`halt` signal PID 1, which is upstart, and do NOT
  shut down. Code Kindling's `/sbin/reboot` and `/sbin/poweroff`
  (`kindling-shutdown`) record the request in `/run/runit/{reboot,poweroff}`
  and make runsvdir exit; the supervisor runs stage 3 (with
  `KINDLING_SUPERVISED=1`, so it only stops services and returns), then
  cleans up from outside the chroot and does `reboot -f` / `poweroff -f`.
  `reboot -f` from inside Code Kindling skips all of that (p4 stays dirty);
  use plain `reboot`.
* Binds rather than `mount --move`: upstart in the old root still needs its own
  /proc, /sys and /dev.
* p4 is bound from `/mnt/base-us` (the raw vfat mount on FW 5.x) when it is
  mounted, else from `/mnt/us` (the FUSE `fsp` view). The image is loop-mounted
  from the same place. This keeps both off FUSE when possible, so stopping
  Amazon jobs can't pull the storage out from under the loop device.

### Why phase 2 is detached

From the hotfix source (`KindleModding/Hotfix`, `src/kmc/hotfix/kmc.conf`,
derived from NiLuJe's `bridge.conf` r17398):

```
start on framework_ready
stop on stopping framework
pre-start script
    ...
    if [ -f "/mnt/us/emergency.sh" ] ; then
        [ -x ... ] || chmod +x ...
        /bin/sh "/mnt/us/emergency.sh"
        return 0
    fi
```

* It runs in **pre-start**, synchronously. Pre-start only blocks this one job,
  but whatever emits `framework_ready` may be waiting on it too.
* `stop on stopping framework`: our own `stop framework` makes upstart stop
  the bridge job. Had we still been inside pre-start, upstart would kill our
  process group in the middle of the switch.

So phase 1 does only cheap checks, starts phase 2 with `setsid` (falling back
to `nohup`, then to plain `&`; phase 2 ignores HUP/TERM itself), and returns 0
right away. Phase 2 runs from a **tmpfs copy** of the script, because sh
reads scripts lazily and `/mnt/us` may disappear.

Because the hook fires on `framework_ready`, the stock UI shows briefly before
the switch.

### Optional: the early boot hook (one file on p1)

`scripts/install-early-boot.sh` adds `/etc/upstart/kindling-early.conf` to the
stock root. That is the only file Code Kindling ever puts on p1, and nothing
else there is changed (apart from the optional boot splash and low level
screens swaps below). It is a `task` started on `starting system_setup`:
p4, /var/local, display, touch and the battery check are ready, and nothing of
the Amazon UI stack (dbus, X, lab126, powerd, volumd, framework) has started.
Upstart holds `system_setup` until the task ends. The task runs `timeout -t 45
-s KILL sh /mnt/base-us/emergency.sh --early` (the raw vfat mount, never the
FUSE view), but only if that file contains the line `KINDLING_EARLY_API=1`.
emergency.sh then either returns (stock boots as if the file did not exist),
or runs the same checks as always in a detached handoff while the hook
process holds the gate; when the handoff is ready, **the hook process itself**
does `stop --no-wait system_setup` (so the stop can only hit a held job) and
exits. The Amazon UI then never starts, and Code Kindling's stage 1 runs
about 14–16 s after power-on instead of after `framework_ready`.

* The bridge path stays as the fallback. The per-boot lock keeps the two
  from both switching. Early stay-on-stock decisions (USB, OTA, a FAT stock
  flagged as damaged, broken image, hook timeout) are final for that boot.
  Only when early mode can't work (gate not held or its status unavailable,
  stop without effect, e2fsck too slow for the hook's 20 s wait) does it hand
  the boot back to the bridge.
* Once `system_setup` may have been stopped, every outcome is Code Kindling,
  stock resumed (`start --no-wait system_setup` instead of restarting the 18
  services), or `reboot -f`, with the boot counter kept so the 3-strike guard
  still advances. A hung stage 1 is killed after 120 s and stock resumes.
  Every `initctl` call of the hook is cut off after 5 s; a stop that a
  stalled upstart processes late, after stock seemed to go on, is watched
  for and ends in `reboot -f` (or stock resumed) too.
* Before installing: `scripts/install-early-boot.sh --check-only` (read-only
  pre-checks) and `scripts/rehearse-early-gate.sh` (the gate mechanism on
  your unit, with two harmless dummy jobs, no reboot), then the staged test
  plan in the design doc.
* Design, event graph, failure-mode table, timings and the on-device test
  plan: [EARLY-BOOT.md](EARLY-BOOT.md).

### Optional: the boot splash swap (one file replaced on p1)

The stock upstart `display` job draws
`/opt/amazon/low_level_screens/splash.png` at ≈10.5 s, long before anything of
ours runs (`f_display splash`; a localized
`/var/local/eink/images/splash.{raw,raw.gz,png}` would win over it, the
installer warns if one exists. On stock, `splash.png` there is just a symlink
to the low_level_screens file: that is not an override and is not warned
about). `scripts/install-boot-splash.sh` (stock SSH)
puts our ASCII splash (`kindling/splash.png`, 758×1024 8-bit gray, written by
`kindling-early-splash`; or `--png FILE`) in that file's place, so every boot
shows the Code Kindling splash from the first frame instead of 2–3 s later.
When p1's copy is byte-identical to `kindling/splash.png`, the early hook
does not draw it a second time (no extra flash at ≈12.6 s); after an image
update changed the splash, it does, until the installer is re-run.

* The Amazon file is backed up **once** as `splash.png.amazon` next to it
  (never overwritten afterwards; a first install refuses a `splash.png` that is
  not the known Amazon one unless `--force`). The swap itself is temp file +
  md5 + rename + sync + md5, with `mntroot rw … ro` (also on failure or a
  dropped session). Same `--check-only` / `--dry-run` as the early hook
  installer; re-running is a no-op when the md5 matches.
* emergency.sh, when early mode hands a boot back to stock, redraws
  `splash.png.amazon` in preference to `splash.png`, so that path still looks
  stock. The stock boot itself (USB cable in, `boot.flag` absent) now shows
  our splash, with Amazon's spinner (`early_progress`: `animator` on
  `/usr/share/early_progress/*.png`; `splash_bar.png` is not drawn by
  anything) over it, until the Amazon UI's own splash takes over (≈22 s):
  cosmetic.
* p1 keeps a copy: after an image update changes `kindling/splash.png`
  (`splash.png.ver`), re-run the installer to refresh it.
* Undo: `scripts/uninstall-boot-splash.sh` (restores from the backup, md5
  checked, then removes the backup), or by hand: see the TL;DR table. **Undo
  it before any Amazon OTA update**: an update that checks or patches p1
  files may refuse a modified `splash.png`.

### Optional: the low level screens swap (six files replaced on p1)

`scripts/install-p1-screens.sh` (stock SSH) does the same for the other
stock screens in `/opt/amazon/low_level_screens`: `critbatt.png` (battery
critically low), `reboot.png` (restarting), `repair.png` (needs repair) and
`update_initial/success/failure.png` (Amazon OTA), with Code Kindling
versions from `assets/low-level-screens/` (generated, committed, same
758×1024 8-bit gray format). `splash_bar.png` is left alone (nothing draws
it). Where and when each one shows: [EARLY-BOOT.md](EARLY-BOOT.md),
"Branding". In short: `critbatt` at any boot with a nearly empty battery
(before the early hook, so also on the way into Code Kindling); the others
only on stock, and only where blanket has no localized copy in
`/var/local/eink/images` (on FW 5.12.2.2 it has one for `reboot`, `repair`
and `update_*`, so those usually still look like Amazon's; the installer
says so).

* Same rules as the splash swap: each Amazon file is backed up **once** as
  `<name>.png.amazon` (never overwritten; a first install refuses a file
  that is not the known Amazon one unless `--force`); uploads md5-checked
  in `/tmp`; per file temp + md5 + rename + sync + md5; one `mntroot rw …
  ro` for all six, also on failure or a dropped session (trap; the device
  is then asked what it has). `--check-only` / `--dry-run`; a re-run only
  touches files that differ, and does nothing (no remount) when all match.
  A failure half-way leaves the earlier screens installed (with their
  backups) and the rest untouched: re-run.
* Undo: `scripts/uninstall-p1-screens.sh` restores every backup (md5
  checked, then the backup is removed); it reminds you if the splash swap is
  still installed. **Undo both swaps before any Amazon OTA update.** These
  files are listed in p1's `/opt/factory/rootfs_md5_list` (used by the
  factory diagnostics), so a check against it will flag them while swapped.

### Optional: the early logo swap (one file replaced in the waveform FAT)

The very first picture of a boot (≈4.4 s) comes from `recovery-util`, the
initramfs `/init`, which draws `images/splash.raw.gz` from a hidden FAT32
just before p1 (raw eMMC byte 0x1C41000; [DEVICE-FACTS.md](DEVICE-FACTS.md),
"Early boot logo"). `scripts/install-wfm-splash.sh` puts our splash there,
converted by `tools/wfm-splash/wfm-splash.py`. It runs from Code Kindling
over SSH (the device side runs in the stock root via `chroot /proc/1/root`;
nothing of Amazon's runs then, so nothing else can touch the FAT) or from
stock USBNetwork.

* Filesystem level only: a free loop device at the FAT's offset
  (`/dev/loop/N`, the first N ≥ 9 that sysfs shows unbound; never busybox's
  `losetup -f`; proved by sysfs and by reading the boot sector through the
  loop; only that loop is ever detached), `mount -t vfat`,
  temp file + md5 + `mv` + sync + md5, `umount` and `losetup -d` also on
  failure or a dropped session (trap), then attached and mounted read-only
  again to compare the md5. No raw write anywhere; the only `dd` is the
  optional read-only image of the region (`bs=1024 skip=28932 count=3836`,
  the arithmetic asserted on the host and on the device). Amazon's
  `wfm_mount` / `wfm_umount` / `wfm_erase` are never called.
* Refuses: while the stock `display` job runs or the FAT is mounted or a
  loop is already attached at the offset, during an OTA, when p1 does not
  start at 0x2000000, when the region's boot sector is not the FAT we know
  (checked before anything is attached), and on a first install over a
  file that is not Amazon's known one (`--force`).
* Amazon's file is backed up **once** on the user storage
  (`kindling/wfm-backup/splash.raw.gz.amazon`, never overwritten) and
  fetched to the host (`~/kindling-backup/wfm/`, a differing host copy is
  kept), together with the region image `wfm-region-0x1c41000.img`
  (`--no-region-backup` skips it). Both happen before the FAT is changed.
  Keep the region image private: it contains `repair.raw.gz`, which shows
  the device serial.
* `--check-only` attaches and mounts read-only only; `--dry-run` prints the
  plan. Re-running is a no-op when the md5 matches.
* Undo: `scripts/uninstall-wfm-splash.sh` (the device backup, else the host
  copy, or `--from FILE`); by hand: the TL;DR table. The backups are kept.
* Amazon's language picker rewrites the file (`install_boot_images`), and a
  factory reset probably does too; re-run the installer afterwards. An OTA
  update did not touch it (the files are dated 2021-09-01, older than the
  installed firmware), but uninstalling it before an OTA costs nothing.

## Safety contract

| Condition | Behaviour | Test (`tests/scripts/run.sh`) |
|---|---|---|
| `/mnt/us/kindling` missing (USB mass storage, not mounted) | exit 0, nothing logged | `t_no_kindling_dir` |
| `boot.flag` missing | exit 0 | `t_flag_missing` |
| already tried this boot (`/tmp/kindling/attempted`) | exit 0 | `t_lock_prevents_retry` |
| `boot.attempts >= 3` | rename flag → `boot.flag.disabled`, delete counter, exit 0 | `t_attempts_exhausted` |
| no `rootfs.ext3`, `.new` or `.old` | exit 0 | `t_rootfs_missing` |
| USB cable / charger connected (`max77696-uic` or `max77696-charger` `online`=1; `lipc-get-prop com.lab126.powerd isCharging` only if neither node exists), unless `kindling/usb-escape.disabled` | exit 0 / unmount + exit 0, checked in phase 1, at handoff start and right before the counter | `t_usb_escape_precheck`, `t_usb_escape_lipc_fallback`, `t_usb_escape_handoff` |
| OTA pending or running (`/var/local/UPDATE_PWBIN`, `/mnt/us/update*.bin`, `status ota-update` ≠ `stop/waiting`) | stay on stock (same three checkpoints) | `t_ota_stays_stock` |
| no free loop device (every `/sys/block/loop*` bound) | log it, exit 0, mount not attempted | `t_loop_devices` |
| stock `/sbin/e2fsck -p` on the image (with `E2FSCK_CONFIG` → `broken_system_clock = 1`, since the RTC may be behind the image timestamps) returns ≥ 4 | exit 0, image not mounted (fresh update rolled back) | `t_e2fsck` |
| loop mount fails (corrupt image) | exit 0, **no service stopped**, counter untouched | `t_mount_fails` |
| `/etc/runit/1` or `2` missing / not executable | unmount, exit 0, no service stopped | `t_init_missing`, `t_stage2_not_exec` |
| pre-flight `chroot <root> /bin/sh -c 'exit 0'` or `kindling-launcher --version` fails | unmount, exit 0, no service stopped | `t_preflight` |
| bind mount fails **after** stop | kill processes in the root, unmount everything below it (newest first, lazy if busy), restore hostname, `start` services (reverse order: x before framework) | `t_fail_after_stop_bind`, `t_cleanup_leaks` |
| runit stage 1 fails (maybe after mounting /run, /tmp, ...) | same cleanup, `start` services | `t_fail_after_stop_stage1`, `t_cleanup_leaks` |
| framework not running after restart | `reboot -f` (counter guards loops) — **never while `ota-update` runs** | `t_restart_fails_reboots`, `t_ota_bail_never_reboots` |
| happy path | services stopped *after* all checks, counter +1, stages 1→2→3, then supervisor: kill leftovers, unmount all, `umount -d`, `remount,ro` p4, `reboot -f` (or `poweroff -f` if requested) | `t_happy_path`, `t_shutdown_poweroff` |
| stage 2 ends within 60 s (`/proc/uptime`) and the counter was cleared (images from before the launcher hook) | counter restored | `t_stage2_dies_fast`, `t_uptime_guard` |
| power lost mid-rollback (only `.bad` + `.old`) | `.old` restored, boots | `t_rollback_power_loss` |
| `update.trial` present and `boot.attempts ≥ 1` | new image → `.bad`, `.old` restored | `t_update_trial` |

The script never uses `set -e`. Every command is checked by hand, and every path
ends in `exit 0`. Log: `/mnt/us/kindling/boot.log`, timestamped. Over 256 KiB it
is rotated to `boot.log.old`.

### boot.attempts contract

* File: `kindling/boot.attempts` on p4, holding one decimal integer. Missing or garbage counts as 0.
* **emergency.sh** increments it after mounting, checking and pre-flighting
  the image, and **before** stopping any service. If it can't write the
  counter, it aborts rather than risk an unguarded loop.
* **Only kindling-launcher clears it** ("boot good", `src/kindling-launcher/bootgood.c`):
  once the launcher process has run for ≥ 60 s (monotonic clock), has
  completed at least one full-screen refresh (EPDC reports it done) and has
  received at least one touch gesture, it deletes
  `/mnt/storage/kindling/boot.attempts` and `/mnt/storage/kindling/update.trial`
  and syncs. Runit stage 2 no longer touches it. So a launcher crash loop, a
  dead display, dead touch input or a hang all count as failed boots.
* Consequence: a boot in which nobody touches the screen is not "good". Three
  such boots in a row (e.g. rebooting over SSH without touching the device)
  fall back to stock. Over SSH you can mark the boot good by hand:
  `rm -f /mnt/storage/kindling/boot.attempts /mnt/storage/kindling/update.trial`.
* Backstop for older images (whose stage 2 deleted the counter at once): if
  stage 2 ends less than 60 s after it started (`KINDLING_MIN_UPTIME`, measured
  with `/proc/uptime` because the RTC is not reliable at boot) and the counter
  was cleared, the supervisor writes it back. With current images this never
  changes anything, since the launcher can't clear it before 60 s.
* At the next boot, if the counter is ≥ 3, the flag is disabled and the counter
  removed. Re-enabling = rename `boot.flag.disabled` back to `boot.flag`.
* A device that hangs hard (kernel panic, frozen stage 1) is also covered: each
  forced reboot raises the counter, and the 4th boot is stock.

### Update trial contract

* `deploy.sh` uploads `rootfs.ext3.new`. The handoff renames it to
  `rootfs.ext3` (old one → `rootfs.ext3.old`) before mounting anything,
  writes `kindling/update.trial` and resets `boot.attempts`.
* "Boot good" deletes `update.trial` together with the counter.
* Next handoff: `update.trial` present **and** `boot.attempts ≥ 1` → the new
  image never reached "boot good": `rootfs.ext3` → `rootfs.ext3.bad`,
  `rootfs.ext3.old` → `rootfs.ext3`. A newer `rootfs.ext3.new` waiting at that
  point is applied on top, keeping the known-good image as `.old`.
* If the new image fails before services are stopped (e2fsck, mount, runit
  stages, pre-flight), the rollback happens in the same handoff.
* Power lost between the two rollback renames leaves only `.bad` + `.old`:
  the next handoff restores `.old`.

### Shutdown contract (p4 is FAT)

* Stage 3 runs with `KINDLING_SUPERVISED=1`: it stops all services, saves the
  log tail (`kindling-logkeeper --once`), syncs and **returns**.
* The supervisor then reads `<root>/run/runit/poweroff` (written by
  `kindling-shutdown`; absent = reboot), kills every process whose root is in
  the new root (TERM, then KILL), unmounts every mount below the new root
  (from `/proc/mounts`, newest first, `umount -l` if busy), `umount -d` the
  image, drops its own file descriptors on the log, `mount -o remount,ro` p4
  (`/mnt/base-us`), syncs and does `reboot -f` / `poweroff -f`. If an
  `ota-update` job is running it waits for it first.
* When the remount fails (something still holds a file open) it is logged in
  `boot.log` and the reboot goes ahead; stock fscks p4 at boot anyway
  (`/var/local/system/vfat_bootup` is never cleared by Code Kindling, so stock
  always runs `mntus --fsck`).
* PID-1 mode (QEMU, or a future cold boot) is unchanged: runit runs stage 3,
  which unmounts and returns; runit reboots/halts.

### Logs

* `kindling/boot.log`: the switcher and the runit stage scripts (not service
  output). Rotated to `boot.log.old` at 256 KiB.
* Service output goes to `/run/kindling/runsvdir.log` (tmpfs), capped at
  512 KiB by the `kindling-logkeeper` service. Every 5 minutes (if it
  changed) and at stage 3 it writes `kindling/last-boot.log` = stage 1 log +
  last 200 lines of service output (tmp file + rename).

## Assumptions that needed on-device verification

The checklist used before the first switch. Code Kindling has booted this
way on the owner's PW2 since 2026-11-29, and the measured results are in
[DEVICE-FACTS.md](DEVICE-FACTS.md); on another unit or firmware, run through
it again.

| # | Assumption | How to check (stock SSH) |
|---|---|---|
| A1 | The installed job is `kmc.conf` or `bridge.conf`, with `start on framework_ready` and `/bin/sh /mnt/us/emergency.sh` in pre-start | `cat /etc/upstart/kmc.conf /etc/upstart/bridge.conf 2>/dev/null \| grep -n -e 'start on' -e emergency` |
| A2 | `/mnt/us` is mounted by `framework_ready` (expected: framework itself needs it) | `grep -e ' /mnt/us ' -e base-us /proc/mounts` |
| A3 | With USB plugged in at boot the USB escape keeps stock (and/or /mnt/us is exported, so the flag is invisible) | boot with USB plugged; `boot.log` shows `USB/charger connected at boot` or no new entry |
| A3b | **Which power_supply node reads 1 when plugged**: `max77696-uic/online` (USB host) and/or `max77696-charger/online` (charger) | `for f in /sys/class/power_supply/*/online; do echo "$f $(cat $f)"; done` plugged into a PC, into a wall charger, and unplugged; `lipc-get-prop com.lab126.powerd isCharging` |
| A4 | `/mnt/base-us` is the raw vfat mount of p4, and `/mnt/us` is FUSE `fsp` | `cat /proc/mounts` |
| A5 | Stock `mount -o loop` finds a free loop device (`/dev/loop/N` naming; stock binds 0, 2-7) and the kernel has ext3 | `sh /mnt/us/emergency.sh --check`; `cat /sys/module/loop/parameters/max_loop; ls /sys/block \| grep loop` |
| A5b | Stock `/sbin/e2fsck` (1.41.10) accepts the image and is quick. Verified on the host (stock binary + libs in the ARM QEMU VM): an image built with our mkfs options checks clean (rc 0), an ext4-default one is refused (rc 8), and with the clock behind the image's timestamps plain `-p` fails (rc 4) — hence the switcher's `E2FSCK_CONFIG` with `broken_system_clock = 1` (rc 0) | `printf '[options]\n\tbroken_system_clock = 1\n' >/tmp/e.conf; time E2FSCK_CONFIG=/tmp/e.conf /sbin/e2fsck -p /mnt/us/kindling/rootfs.ext3` (rc 0/1, a few seconds) |
| A5c | `status ota-update` prints `ota-update stop/waiting` when idle | `status ota-update` |
| A5d | Stopping `x` and `wifid` does not trigger `x_monitor` or a reboot, and `start x` + `start lab126_gui` + `start framework` brings stock back on the bail path | after a bail (e.g. `--check`-style failure after stop), stock UI returns |
| A5e | `mount -o remount,ro /mnt/base-us` succeeds at shutdown (nothing else holds p4 files open) | after a `reboot` from Code Kindling, `boot.log` has no `remount,ro ... failed` |
| A6 | `setsid` (or `nohup`) exists in stock busybox | `which setsid nohup` |
| A7 | `/tmp` is a writable tmpfs | `grep ' /tmp ' /proc/mounts` |
| A8 | Stopping the 16 jobs leaves no watchdog that reboots the device or restarts framework | after the switch: `ps`, `uptime` stays climbing |
| A9 | `stop volumd` does not unmount `/mnt/base-us`/`/mnt/us` (the loop and the bind hold it busy anyway) | after the switch: `cat /mnt/storage/kindling/boot.log` |
| A10 | Upstart `status framework` prints `start/running` while it runs | `status framework` |

## On-device test procedure (plan Task 3, Steps 4–5)

Prerequisites: jailbroken PW2 on stock firmware, USBNetwork/SSH reachable at
`192.168.15.244`, `make` has produced `output/images/rootfs.ext3`.

### 0. Back up and dry-run (no reboot)

```sh
scripts/backup-stock.sh                       # dd p1 -> kindling/stock-backup.img, md5-verified
ssh root@192.168.15.244 cat /mnt/us/kindling/stock-backup.img > ~/kindle-p1-backup.img
scripts/setup-first-time.sh --no-flag         # copies rootfs + emergency.sh, NO flag
ssh root@192.168.15.244 'cat /etc/upstart/kmc.conf /etc/upstart/bridge.conf 2>/dev/null | grep -n -e "start on" -e emergency; cat /proc/mounts; which setsid nohup; status framework'
ssh root@192.168.15.244 'sh /mnt/us/emergency.sh --check; tail -n 20 /mnt/us/kindling/boot.log'
```

Expected: `CHECK OK: ... mounts and has runit stages`. `--check` mounts,
verifies and unmounts the image. It never stops a service and never touches the
counter, so it is safe on a live stock system. Fill in the A1–A10 table above.

### Step 4: flag absent → stock boots

```sh
ssh root@192.168.15.244 'rm -f /mnt/us/kindling/boot.flag; reboot'
# unplug USB, wait for stock home screen, re-plug, re-enable USBNetwork
ssh root@192.168.15.244 'tail -n 5 /mnt/us/kindling/boot.log; ls /tmp/kindling 2>&1'
```

Pass: the stock UI comes up as before. `boot.log` has a fresh
`no boot.flag; continuing stock boot` line, which also proves A1/A2: the bridge
runs us and /mnt/us is mounted. `/tmp/kindling` does not exist.

Optional failure-mode check (plan Review Focus #1, corrupt image):
```sh
ssh root@192.168.15.244 'cd /mnt/us/kindling && mv rootfs.ext3 rootfs.good && dd if=/dev/urandom of=rootfs.ext3 bs=1M count=8 && touch boot.flag && reboot'
# UNPLUG the cable right after the reboot starts: with it in at boot, the USB
# escape keeps stock and the image is never looked at (the check would pass
# without testing anything). Re-plug once the stock home screen is up.
# expect: stock boots; boot.log shows "e2fsck rc=8" and "ABORT: e2fsck reported
# uncorrectable errors in .../rootfs.ext3 (rc=8)" (stock e2fsck 1.41.10 on
# garbage: bad superblock magic, exit 8; the image is never mounted);
# boot.attempts unchanged (it may exist from earlier boots)
ssh root@192.168.15.244 'cd /mnt/us/kindling && tail -n 5 boot.log; ls; mv -f rootfs.good rootfs.ext3; rm -f boot.flag'
```

### Step 5: flag present, with rootfs → Code Kindling

```sh
scripts/setup-first-time.sh                   # creates boot.flag (backup exists)
ssh root@192.168.15.244 reboot                 # then UNPLUG USB during boot
```

Expected timeline: stock UI appears, then within a few seconds it is
replaced by Code Kindling, while the Amazon jobs are stopped. Re-plug USB:
the Code Kindling usb service (USB usage: Network) brings up `usb0` at 192.168.15.244.

```sh
ssh root@192.168.15.244 'cat /proc/1/comm; ls /mnt/storage/kindling; tail -n 30 /mnt/storage/kindling/boot.log'
```

Pass:
* SSH works and the shell is Code Kindling's busybox. `/proc/1/comm` is
  `init` (upstart).
* `boot.attempts` reads `1` until you have touched the screen and the
  launcher has been up 60 s; then it is **absent** ("boot good").
* `boot.log` shows `boot attempt 1/3`, the 16 `stop` lines, `runit stage 1`, `runit stage 2`.
* `ps` shows no `cvm`/`X`/`lab126` processes.

Then test the exits:
```sh
ssh root@192.168.15.244 'kill -HUP $(pidof runsvdir)'   # stage 3 → expected poweroff/reboot
# or: ssh root@192.168.15.244 reboot   (not reboot -f: that skips the clean unmount)
```

Boot-loop guard check: reboot 3× without touching the screen (or with
`sv down kindling-launcher`). Expect `boot.attempts` to climb 1→2→3, and on
the 4th boot stock with `boot.flag.disabled`.

USB escape check: with the flag set, plug the cable in, hold power 20 s.
Expect stock in USB drive mode and `USB/charger connected at boot` in
`boot.log`.

If anything goes wrong at any point: hold power 20 s, then follow **TL;DR recovery**.

## Host-side tests

```sh
tests/scripts/run.sh                 # busybox sh if available, else dash/sh
TEST_SH=dash tests/scripts/run.sh
```

`run.sh` also runs `tests/scripts/boot-splash.sh` (the boot splash swap:
install/uninstall against a fake p1 through the stub `ssh`, the one-time
backup, bad PNGs, dropped sessions, and emergency.sh preferring
`splash.png.amazon` when it redraws the stock splash),
`tests/scripts/p1-screens.sh` (the low level screens swap: all six screens,
partial installs, backups, failures half-way, uninstall, and that the
committed PNGs are in the stock format and not stale) and
`tests/scripts/early-boot.sh`. That file tests the early
boot hook: the job's script under `sh -e` against missing, unmarked, broken
and hanging emergency.sh files, every early-mode failure row (including the
review's S1/S2 reproductions: `status` failing after the stop, the gate
released before the stop), the install/uninstall scripts against a fake
device through a stub `ssh` (also with the session dropping or hanging up
mid-way), `--check-only`, and `scripts/rehearse-early-gate.sh` against a
small upstart model (`stubs/_fakejobs`). The gate model (`stubs/_gate`)
holds `system_setup` exactly while phase 1's PID lives. `busybox sh
tests/scripts/run.sh` and `TEST_SH=dash` run it under the other shells.

`emergency.sh` reads every path from `KINDLING_*` env vars (`KINDLING_US`,
`KINDLING_BASEUS`, `KINDLING_RUNDIR`, `KINDLING_MNT`, `KINDLING_PROC_MOUNTS`,
`KINDLING_PROC`, `KINDLING_SYSFS`, `KINDLING_UPTIME_FILE`, `KINDLING_VAR_LOCAL`,
`KINDLING_E2FSCK`, `KINDLING_KILL`, `KINDLING_DETACH`, `KINDLING_SETTLE_SECS`,
`KINDLING_MIN_UPTIME`, ...). External commands (`mount umount stop start
status chroot setsid reboot poweroff sync hostname killall lipc-get-prop`)
come from PATH and are stubbed in `tests/scripts/stubs/`; the stubs keep a
fake `/proc/mounts`, can fail `umount` (to exercise the lazy paths), fake
`/proc/<pid>/root`, uptime, power_supply and OTA state. The device is never
contacted. The same file also checks the runit overlay scripts, runit stage 3
in supervised mode and `kindling-logkeeper`.
