# Verified device facts (Kindle PW2, serial 90D4…, FW 5.12.2.2)

Checked over USBNetwork SSH on stock, 2026-11-29. Use this to settle the
"needs on-device verification" items in the other docs.

| Item | Value | Used by |
|------|-------|---------|
| Kernel | 3.0.35-lab126 #2 PREEMPT (Dec 2021) | everything |
| Stock libc / ABI | glibc 2.20, soft-float (`/lib/ld-linux.so.3`) | toolchain |
| Our userspace on stock kernel | `emergency.sh --check` OK: busybox + `kindling-launcher --version` run in the chroot (glibc 2.38) | TOOLCHAIN.md |
| Stock e2fsck vs our image | `kindling: clean`, rc 0 | emergency.sh |
| USB cable detection | `max77696-charger/online` = 1 with the USB cable plugged in; `max77696-uic/online` is empty (unusable). Value when unplugged not yet checked | USB escape |
| OTA job when idle | `/sbin/status ota-update` → `ota-update stop/waiting` | OTA guard |
| PATH in an ssh shell | `/usr/bin:/bin` (no `/sbin`); emergency.sh appends `/sbin:/usr/sbin` | emergency.sh |
| Power key | `max77696-onkey`, `/dev/input/event0`, KEY_POWER | powerd |
| Touch | `cyttsp4_mt`, `/dev/input/event1`, MT protocol B | libkindle-eink |
| Frontlight | `/sys/class/backlight/max77696-bl`, max_brightness 4095 (0 when read); `/sys/devices/virtual/misc/frontlight` is a misc char device (10:162), not a sysfs value | powerd |
| Framebuffer | `mxc_epdc_fb`, 8 bpp, stride 768, virtual 768×4096 (visible 758×1024) | libkindle-eink |
| Suspend states | `/sys/power/state`: `standby mem` | powerd |
| devtmpfs | not in `/proc/filesystems` (stage 1 falls back to mdev; under the chroot /dev is bound from stock) | runit stage 1 |
| Loop devices | `/dev/loop/0`–`16` exist; stock uses 0, 2–7 | emergency.sh |
| p4 mounts | raw vfat `/dev/loop/0` on `/mnt/base-us`; FUSE `fsp` on `/mnt/us` | emergency.sh |
| p2 | stock mounts `/dev/mmcblk0p2` rw at `/usr/share/nh` | (note only) |
| USB networking | NiLuJe USBNetwork 0.22.N via MRPI (`;log mrpi`); toggle `;un`; host side: NetworkManager profile `kindle-usbnet` (192.168.15.201/24 on usb0) | dev workflow |

## Running Code Kindling on the device (2026-11-29)

Checked with Code Kindling booted (chroot under stock upstart), over USB
networking.

| Item | Value | Used by |
|------|-------|---------|
| Suspend/resume | `echo mem > /sys/power/state` works: the kernel logs "Freezing user space processes", resume takes ~0.7 s, `g_ether` re-enumerates on the host afterwards | powerd |
| Idle suspend over USB | an idle suspend while connected over USB networking killed the SSH session; powerd no longer idle-suspends while `charger_online=1` (`KINDLING_IDLE_WHEN_PLUGGED=1` restores it). The power key still suspends | powerd |
| KOReader | kindlepw2 v2026.07.1 opens azw3, epub, pdf and cbz, and exits cleanly back to the launcher | launcher |
| KOReader without lipc | `crash.log` filled with `Polling for input events returned an error: 32 -> Broken pipe` (172,000 lines, 6 MB, in one session): its `lipc-wait-event` pipe hit EOF and the input loop spun. Its in-app updater left a ~55 MB `rcksum-*` in `/opt/koreader` (rootfs free 85 → 28 MB) and an 87 MB `koreader.installed.tar` in `$KO_HOME/ota`. Fixed in the image (4669d01): `lipc-wait-event` stand-in, OTA disabled, launcher cleanup. Checked on the device on 2026-11-29 with a book open: 0 "Broken pipe" lines (crash.log 7 KB), the stand-in running with KOReader's real arguments (`-m -s 0 com.lab126.powerd goingToScreenSaver,…`), 84 % idle CPU over 10 s with luajit not among the top processes, `$KO_HOME/ota` empty, no `rcksum-*`. Not yet checked: the absence of the "Update" menu entry, and a prompt Exit | kindling-koreader-compat, post-build, launcher |
| Touch / UI | touch works; the launcher UI is fast | launcher, libkindle-eink |
| Touch calibration | `cyttsp4_mt` EVIOCGABS range x 0..757, y 0..1023 (= display, so scaling is 1:1). tests/on-device/test-touch-calibrate taps, target → mapped: TL (40,40)→(46,55), TR (717,40)→(712,49), BL (40,983)→(36,989), BR (717,983)→(708,981), centre (379,512)→(370,521). All within ~15 px of the target (finger size); no swap/invert needed, KINDLE_TOUCH_* flags stay unset | libkindle-eink |
| scp | OpenSSH ≥ 9 `scp` uses SFTP and failed with `sh: /usr/libexec/sftp-server: not found`; the image now ships gesftpserver there (dropbear's `SFTPSERVER_PATH`) | dropbear |
| udhcpc on wlan0 | with no WiFi network associated it logged "broadcasting discover" forever; it now runs only while `wpa_state=COMPLETED` (`wpa_actions` service, `wpa_cli -a`) | udhcpc |
| KUAL (`.azw2`) on stock | stock reports the KUAL book as "not signed" on this FW: the MobileRead kindlet developer keys (MKK) are not active. Irrelevant to Code Kindling, which needs no kindlets | (note only) |
| WiFi | wpa_supplicant + udhcpc work in the chroot; wlan0 gets an IP via DHCP | wpa_supplicant, udhcpc |
| Stock firewall | the stock kernel-wide iptables rules stay active under the chroot: `INPUT` policy DROP; ACCEPT all on `usb0` and `lo`; on `wlan0` only `RELATED,ESTABLISHED` (tcp), `ESTABLISHED` (udp) and ICMP `RELATED,ESTABLISHED`. So SSH over WiFi is dropped unless a rule is added | kindling-firewall |
| iptables | the image has none; the stock `/usr/sbin/iptables` (-> `xtables-multi`) runs from the chroot as `chroot /proc/1/root /usr/sbin/iptables`; `-I INPUT -i wlan0 -p tcp --dport 22 -j ACCEPT` worked live. `-C` support not yet checked (kindling-firewall falls back to delete-then-insert if `-C` is unsupported) | kindling-firewall |

## Early boot pre-checks on the device (2026-11-30, staged plan steps 1-2)

Stock FW 5.12.2.2 booted with the USB escape, USBNetwork on.

| Item | Value | Used by |
|------|-------|---------|
| `install-early-boot.sh --check-only` | 45 pass, 0 fail: upstart 0.6.6; md5 of init.exe, initctl, busybox 1.28.3, mntroot, setsid, system_setup.conf, devcap.conf, dbus.conf, system_setup_after_shpm.conf, system_monitor.conf, filesystems_userstore.conf, userstore match the dumps; known third-party jobs bridge.conf, usbnet-preinit.conf, usbnet.conf; no Amazon job uses `start on starting`; / ro; no FAT-failure flags; no OTA pending | early boot |
| dropbear command length | an exec command over MAX_CMD_LEN (9000 bytes) resets the session (`Connection reset by peer`); `remote_exec` now sends scripts >= 2 KB on stdin | scripts/lib/remote.sh |
| devcap | one-shot: devcap-daemon emits `devcap_ready`, logs "Stopping DevCap", exits; `status devcap` is `stop/waiting` after boot | early boot C1 |
| busybox timeout | `timeout -t 2 -s KILL` kills the shell under it after 2 s, rc 137 | the hook's 45 s bound |
| Stock boot milestones (`/tmp/milestones`) | system_setup done `sys99` 13.3 s, X start/ready 15.6/21.0 s, framework start 33.4 s, `framework_ready` (bridge hook) 71.7 s | early boot timing |
| eips | `/usr/sbin/eips -f -g` draws `opt/amazon/low_level_screens/splash.png` and our `kindling/splash.png` upright and not inverted (rc 0, `update_mode=FULL, wave_mode=2 inverted=0`; checked by eye). Not on an ssh shell's PATH | early splash (Q6) |
| Gate rehearsal (`rehearse-early-gate.sh`) | 39 pass, 0 fail with dummy jobs on the real init: `start on starting X` holds X in start/starting (pre-start not run); `stop --no-wait` while held → stop/starting → stop/waiting, no pre-/post-start ("started" never happens); start again after a held stop works; the timeout's SIGKILL releases the held job (21 s with a 20 s timeout); the holder stopping the target from inside then exiting → stop/waiting, no pre-start; 450 status calls in the stop transition never printed nothing; `.conf.tmp` ignored, renamed `.conf` loaded by inotify; cleanup left no files and / ro | early boot (Q1-Q4) |

## Early boot on the device (2026-11-30, staged plan steps 3-7)

Hook installed on p1 (`/etc/upstart/kindling-early.conf`, md5 48a0726a55e5d99289af395fca5bf011) with `scripts/install-early-boot.sh`; `/` back to ro, upstart loaded it by inotify.

| Step | Result |
|------|--------|
| 3. installed, emergency.sh without the marker | no `early:` lines; `kindling-early stop/waiting` after boot; stock `sys99` 12.7 s (13.3 s before); bridge at `up=68.9` as before |
| 4. marker back, no boot.flag | `early: hook fired` at `up=13.15`, `no boot.flag` 10 ms later; `sys99` 13.20 s (hook runs while system_setup is held: Q1 on a real boot); `framework_ready` 65.3 s |
| 5. flag + 8 MB random rootfs.ext3 | hook draws our splash at 13.0 s, e2fsck rc=8, `the handoff chose stock` at 13.33, stock splash restored; `sys99` 13.38 s; bridge `already attempted this boot (lock: early)`; no boot.attempts, no leaked mounts/loops |
| 6. USB cable in at boot (twice) | `USB/charger connected at boot (max77696-charger/online=1)` at `up=12.84`: the charger reads 1 by 12.8 s (Q5); deleting and recreating `kindling/boot.flag` from the USB drive works |
| 7. happy path | hook 12.9-13.5 s, e2fsck clean, pre-flight ok, the hook stops system_setup while holding it (`stop --no-wait` rc 0 → `stop/starting` → `stop/waiting`), runit stage 1 at 14.4-14.8 s, **stage 2 at 14.8-15.3 s (late path: ~77 s)**. system_setup, devcap, dbus, x, lab126_gui, framework, volumd all `stop/waiting`; no dbus-daemon/Xorg/cvm/lipc-daemon/pillowd/volumd/wifid (stock udevd runs: it starts before the hook). governor `ondemand`. Splash: `splash already up, 5 step row(s) updated (DU)` (eips left our exact pixels: no second flash). Memory 33 MB used (late path 37.5 MB). SSH over WiFi key-only within ~30 s of power-on. Update applied inside the early hook (rootfs.ext3.new → trial → cleared). User view: Kindle logo twice (~2 s each), ASCII splash ~2 s, launcher; no Amazon progress bar or stock UI |
| WiFi cold start (Q7) | first early boots: associated but every 4-way handshake failed (`WRONG_KEY`; stored PSK verified correct). Cause: wpa_supplicant started the moment wlan0 appeared, before the AR6003 firmware's WMI was ready (`ath6kl: wmi is not ready` 0.3 s later, firmware banner `ar6003 hw 2.1.1 sdio fw 3.4.0.225.3.SMARTPHONE api 4` 0.5 s later); it kept failing until restarted. Reproduced by unloading the driver and letting the service load it. Fix (583ee1a): load ath6kl_sdio with stock wifim's parameters (`recovery_enable=1 suspend_mode=1 board_data_file=/opt/ar6k/target/AR6003/hw2.1.1/bin/AR6003_wfo_calfile.bin`), wait for the firmware banner + 2 s, then start wpa_supplicant: COMPLETED on the first handshake at boot |
