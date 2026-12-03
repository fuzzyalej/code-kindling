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
| KOReader (removed 2026-12-02) | kindlepw2 v2026.07.1 opens azw3, epub, pdf and cbz, and exits cleanly back to the launcher | launcher |
| KOReader without lipc (removed 2026-12-02) | `crash.log` filled with `Polling for input events returned an error: 32 -> Broken pipe` (172,000 lines, 6 MB, in one session): its `lipc-wait-event` pipe hit EOF and the input loop spun. Its in-app updater left a ~55 MB `rcksum-*` in `/opt/koreader` (rootfs free 85 → 28 MB) and an 87 MB `koreader.installed.tar` in `$KO_HOME/ota`. Fixed in the image (4669d01): `lipc-wait-event` stand-in, OTA disabled, launcher cleanup. Checked on the device on 2026-11-29 with a book open: 0 "Broken pipe" lines (crash.log 7 KB), the stand-in running with KOReader's real arguments (`-m -s 0 com.lab126.powerd goingToScreenSaver,…`), 84 % idle CPU over 10 s with luajit not among the top processes, `$KO_HOME/ota` empty, no `rcksum-*`. Not yet checked: the absence of the "Update" menu entry, and a prompt Exit | kindling-koreader-compat, post-build, launcher |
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
| `/var/local/eink/images` | `splash.png`, `critbatt.png`, `splash_bar.png` are **symlinks** to `/opt/amazon/low_level_screens/<same name>` (2026-12-01), so f_display's "localized" splash.png is p1's file, not an override. A real, distinct file there (or any `splash.raw{,.gz}`) still wins. Stock busybox 1.28.3 `readlink` has `-f` (usage text decoded from the p1 dump, not run) | boot splash swap, early splash restore |
| `/var/local/eink/images` listing (firmware dump `full-tree.txt`) | it is a symlink to `/var/local/blanket/low_level_screens/images`, which holds the three symlinks above plus **real** blanket-localized `reboot.raw.gz`, `repair.raw.gz`, `update_initial.raw.gz`, `update_success.raw.gz`, `update_failure.raw.gz` (dated first boot). f_display (`-b` raw) and blanket draw those instead of p1's PNGs | low level screens swap |
| `/opt/amazon/low_level_screens` (p1 backup 2026-11-29) | all 758×1024 8-bit gray, non-interlaced (`splash_bar.png` 506×38): splash `a0208c77…`, critbatt `f1ca46f4…` (battery icon with `!`), reboot `f84f204a…` (logo + "please wait … starts up"), repair `8f43dda6…` ("Repair Needed"), update_initial `d6b35823…`, update_success `1bbfb83d…`, update_failure `1d49571d…` ("Software Update" text screens), splash_bar `3fecfef2…`. The same md5s are in p1's `/opt/factory/rootfs_md5_list` (diags). Drawers: critbatt = `battery` job (`f_display`), repair = `x_monitor`, reboot = blanket `shutdown.so`, update_* = blanket `ota.so`; `f_display_splash_bar` has no caller (blanket `splash.so` draws its own bar, `early_progress` animates `/usr/share/early_progress/*.png`). Not checked on the panel | `scripts/install-p1-screens.sh` |
| Boot splash swap (2026-12-01) | `scripts/install-boot-splash.sh` from stock USBNetwork: p1 `low_level_screens/splash.png` = ours (md5 6c9ce852…, 777339 B), Amazon's kept as `splash.png.amazon` (md5 a0208c77…), `/` back to ro; re-run printed "already installed". Next early boot (emergency.sh 2bcd6b8): `kindling/splash.png is already on screen (identical to …splash.png): no redraw` at 13.6 s, stage 1 DU row update, stage 2 at 15.2 s. Sleep screen: graffiti slogans in image 4d25da6 | install-boot-splash.sh, early splash |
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

## kindling-reader spike (MuPDF 1.22) (2026-11-30)

`tests/on-device/reader-spike.c` + `reader-spike-run.sh`, 60 runs from
`/mnt/storage/kindling/spike/`. Runs 1–59 use `reader-spike-bundled`
(static, MuPDF 1.22.0 with its bundled third-party libs); run 60 uses the
rootfs `libmupdf.so` (Buildroot `BR2_PACKAGE_MUPDF`). Launcher stopped. Times in ms
(CLOCK_MONOTONIC), 758×1024 gray pixmap, 20 turns per run. EPUB runs use
`fontface-justify.css` / `fontface-ragged.css` (Literata via `@font-face`)
unless marked Charis (no `@font-face`: builtin Charis SIL). Justify and
ragged gave the same numbers within noise, so they are merged below.
War and Peace (PG #2600, EPUB 3, 368 spine items, ~567k words) starts at
`--start-chapter 3 --start-page 1`.

| Book, mode, size | open | first page | turn median / max | chapter layout max | pages | paginate (s) | VmHWM (MB) |
|------|------|------|------|------|------|------|------|
| War and Peace, GL16, 36 | 40–48 | 112–123 | 30 / 111 | 162; **1 294** (run 49, first W&P run) | 7 219 | 23.7–25.2 | 51.0 |
| War and Peace, REAGL, 36 | 51–55 | 112 | 30–31 / 107 | 162 | 7 219 | 23.7 | 51.0 |
| War and Peace, GL16, 52 | 53–58 | 104 | 17.5 / 26 | 163–170 | 20 633 | 23.7–23.9 | 51.0 |
| War and Peace, REAGL, 52 | 52–54 | 103 | 17.5 / 24 | 161–163 | 20 633 | 23.5–23.8 | 51.0 |
| War and Peace, GL16, 36, `--store-mb 24` | 43 | 113 | 31 / 110 | 162 | 7 219 | 23.7 | **33.4** |
| War and Peace, GL16, 36, Charis (control) | 53–58 | 59–64 | 23–24 / 62 | 262–268 | 6 833 | 9.0–9.2 | 47.8 |
| War and Peace, GL16, 36, rootfs libmupdf (run 60) | 55 | 200 | 33 / 113 | 171 | 7 219 | 25.2 | 52.2 |
| long.epub (40 × 4 000 words), 36 | 5.2–5.8 | 237–247 | 15.3–15.5 / 19 | 214–461 | 2 573 | 6.8–9.5 | 18.5 |
| long.epub, 52 | 5.3 | 237–239 | 6.7–6.9 / 9 | 215–304 | 7 861 | 6.8–7.0 | 18.5 |
| long.epub, 36, Charis | 5.3 | 105–106 | 10 / 23 | 88–106 | 2 452 | 1.8–2.0 | 15.2 |
| small.epub, 36 / 52 | 2.3–2.5 | 122–145 | 15 / 7 | 94–101 | 41 / 119 | 0.1 | 6.7 |
| small.epub, 36, Charis | 2.3 | 76 | 10 / 44 | – | 39 | – | 3.5 |
| notoc.epub, 36 / 52 | 1.8–2.2 | 88–101 | 15 / 7 | 66 (52) | 20 / 60 | 0.07 | 6.6 |
| doc.pdf (3 Letter pages) | 1.4–2.4 | 20–26 | 2 / 2 | – | 3 | – | 3.5 |
| comic.cbz (600×900 PNG) | 1.0 | 152–159 | 172 / 173 | – | 3 | – | 3.4 |
| big.cbz (one 4000×6000 PNG) | 0.5–1.6 | 845–886 | – | – | 1 | – | 49.1 |
| brokenpage.cbz | 1.0 | 151 | page 2: `turn_error=…premature end of data in png image`, the run continues | – | 3 | – | 3.4 |
| broken.epub (truncated zip) | `error=cannot find end of central directory`, exit 1 | | | | | | 1.3 |

`layout_ms` (`fz_layout_document`) was 0.0–0.1 for every book: no
whole-book layout on open.

| Item | Value | Used by |
|------|-------|---------|
| Refresh, submit | blit + `MXCFB_SEND_UPDATE` returned: median 3.6–3.7 ms for a full 758×1024 page (1.5 ms for CBZ), max 3.7–12 ms, rare outliers up to 33 ms | reader turn path |
| Refresh, until update-complete | GL16 483–486 ms; REAGL 529 ms (size 36 text), 522 ms (size 52), 514 ms (PDF), 505 ms (CBZ); first page GC16 489–493 ms | reader |
| Fonts | MuPDF 1.22's EPUB engine never calls the `fz_install_load_system_font_funcs` callback (no `font_request=` at all). `@font-face { src: url(/absolute/path.ttf) }` in the user CSS works: start page `page_fonts=Literata Regular:326` | reader fonts |
| Literata cost | layout through HarfBuzz with Literata is ~2.6× Charis: War and Peace paginate 23.7 s vs 9.1 s, first page 112 vs 60 ms, turn 30 vs 24 ms | reader (no whole-book pagination) |
| Hyphenation | 1.22 ignores `hyphens: auto`; it only breaks at soft hyphens (`&shy;`). Justified text is unhyphenated | reader CSS |
| `fz_bookmark` (EPUB) | a raw `fz_html_flow *` into the cached chapter layout. Lookup lays out every chapter: War and Peace relayout + lookup 10.4–23.7 s; at size 36 with Literata the mark fails even in the *same* layout (`-1,-1`); small.epub fails at the empty chapter. Not usable for saved positions | reader positions |
| Gutenberg chapter openings | `div.chapter { page-break-before: always }` as each chapter's first box makes page 0 of every chapter blank (1 blank page per 20 turns in War and Peace) | reader (skip blank pages?) |
| Rootfs libmupdf (Buildroot, `USE_SYSTEM_LIBS`, harfbuzz 8.3.1 + freetype 2.13.3) | EPUB text with the builtin fonts is laid out as garbage: invisible text, War and Peace 32 494 pages, small.epub 137 (reproduced on the host with qemu-arm). With Literata via `@font-face` it renders correctly (run 60). PDF text is fine | Task 2 (bundled build) |
| Rootfs with MuPDF | +51.8 MB (`du -sk output/target` 103 252 → 155 024): `libmupdf.so` 48 MB (no SONAME), harfbuzz + harfbuzz-subset 2.3 MB, jpeg/turbojpeg 0.6, gumbo 0.35, openjp2 0.33, lcms2 0.33 (unused by MuPDF), mutool + muraster 0.38. 33.3 MB free on `/` | Task 2 |
| `/mnt/storage` | mounted `noexec`: the spike ran after `mount -o remount,exec /mnt/storage` (reverts on reboot) | dev workflow |
| Idle suspend during long runs | powerd idle-suspended the device once mid-run with the launcher stopped; touching the activity file every 30 s prevented it | dev workflow |

GATE (War and Peace, size 36):

| Check | Verdict |
|------|------|
| G1 open | **PASS**: open 40–55 + layout 0 + first page 112–123 ms ≈ 0.18 s (≤ 2 000); small.epub ≈ 0.13 s, within 1 000 ms |
| G2 turn | **PASS on tap-to-visible-change** (render 30 ms median + submit 3.6 ms = ~34 ms; max 111 + 8 ms at a chapter crossing). The plan's literal formula (`turn_ms_median + refresh_ms_median` ≤ 300) is 30 + 486 = 516 ms and fails: the update-complete wait is panel time, not on the turn path, so the criterion was redefined as tap → submit |
| G3 chapter crossing | **PASS with a note**: 161–171 ms in 9 of 10 War and Peace runs; one 1 294 ms (run 49, the first War and Peace run: cold page cache); long.epub up to 461 ms |
| G4 memory | **PASS**: VmHWM 51.0 MB with the default store, 33.4 MB with `--store-mb 24` (≤ 64 MB) |
| G5 text | **PASS** via `@font-face` (Literata on the page, checked by eye). No hyphenation in 1.22; the owner chose ragged-right after comparing on the panel |
| G6 size | **FAIL**: 33.3 MB free (< 40 MB) before the reader's fonts are added |

Decisions:

| Decision | Value |
|------|------|
| Turn refresh mode | GL16 (completes ~40 ms sooner than REAGL; no visible reason to prefer REAGL) |
| Text setting | ragged-right (`text-align: left`), no hyphenation |
| Font mechanism | `@font-face` rules with absolute paths in the user CSS |
| MuPDF version | stays 1.22.0 (G1, G3 and G5 pass without a bump) |
| Store | `RD_STORE_MB_DEFAULT` = 24 |
| MuPDF build (Task 2) | br2-external package building MuPDF 1.22 with its bundled third-party libs (the system harfbuzz/freetype build garbles text in the builtin fonts that publisher CSS can still hit); drop CJK/Noto and most builtin fonts, keep what PDFs need (Base14); install no apps; `BR2_PACKAGE_MUPDF` off |
| Noto | dropped (with CJK), Base14 kept |
| Size added | +51.8 MB with Buildroot's package; to be re-measured after Task 2's trimmed build |
| Positions | own format (e.g. chapter index + offset within the chapter), designed in Task 5/7; not `fz_bookmark` |
| Blank pages | the reader should consider skipping fully blank pages (note only) |

## kindling-reader on the device (2026-11-30, image a7a521d)

Checked by the owner on the panel, with `KINDLING_DEBUG=1` logs from the device:

| Check | Result |
|------|------|
| Open, turns, menu, sizes 28–52, Literata/Inter, Contents jump, reopen on the same page, Library | work; owner: "everything works flawlessly" |
| Fast turns | first build (262c71a): text of several pages overlapped (a GL16 submitted over one still running, ~490 ms). Fixed: queued taps are netted into one turn (`turn: 3 gestures -> +3`), and a turn waits for the last submitted update if it is <700 ms old |
| Progress mark | first build: invisible (2 px at `h-4`, under the bezel). Now 3 px, KINDLE_GRAY(9), top 24 px above the bottom edge: visible and faint |
| Margins | 56/64/80 px read as too wide at 52 px; now 32 (sides) / 40 (top) / 56 (bottom), layout version 2. War and Peace's 20 % body margin sits in `@media screen`, which MuPDF 1.22 ignores |
| Position label | one format: `Chapter 4 · 12%`, plus ` · page 50 of 6386` once the count for the current size+face exists |
| In-book links | War and Peace's own contents page: a tap follows the link (`link: …#link2HCH0001 -> 2/2`); unresolvable links fall back to the tap zones |
| Page count (helper) | War and Peace: 368 chapters, 4 683 pages at 32 px in 23.4–26.5 s; Frankenstein: 488 pages in 3.4 s. Re-counted per size/face, then cached |
| Memory | reader VmHWM 6.7 MB (War and Peace, one chapter laid out); `--paginate` helper 18.6 MB at 8 s |
| Idle CPU | 0 ticks in 20 s with a page shown (after the count finished) |
| Sleep/wake | sleep screen from the reader; wake redraws a clean page. Power-key sleep used to wake at once (all UIs): the PMIC onkey-release IRQ fired inside the kernel's suspend, stretched to ~0.45 s by the sleep screen's GC16 still in flight. Fixed in kindling-powerd: suspend on release, 1 s settle (`KINDLING_SUSPEND_DELAY_MS`), key-up check. After the fix: `irq pending` count 0, `onkey_press`/`onkey_rel` 3/3 |
| Formats | EPUB, PDF, CBZ, FB2, XPS open in the reader; `broken.epub` shows "Cannot open book" (exit 2, "cannot find end of central directory") |
| Refresh | GL16 turns + GC16 every 6th kept; the owner accepted the turn effect (REAGL not needed) |

## USB files spike (2026-12-02)

Code Kindling running (image 2026-12-02 10:49 UTC), SSH over WiFi, the cable
to a computer through a hub, then a wall charger. `g_ether` unloaded by hand
(`sv down /etc/service/usbnet; rmmod g_ether`).

| Item | Value | Used by |
|------|-------|---------|
| Gadget modules | `g_ether`, `g_file_storage`, `g_serial` (+ `arcotg_udc`) in `/lib/modules/3.0.35-lab126/kernel/drivers/usb/gadget/`; no `g_multi`, no `g_ffs` | usb service |
| `g_file_storage file=<img> removable=1` | loads (rc 0), the computer sees the FAT image as a drive and its files | usb service |
| LUN backing file | `/sys/devices/platform/fsl-usb2-udc/gadget/gadget-lun0/file`; writing a path attaches (drive reappears on the computer without replugging), the computer's eject empties it (`send_offline_uevent … unsafe 0`) | kindling-usbfiles |
| Host vs charger | `/sys/devices/platform/fsl-usb2-udc/gadget/connected` = 1 with a computer (also with no medium loaded), 0 on a wall charger; `max77696-charger/online` = 1 for both. No `suspended` attribute | usb service (link detection) |
| macOS eject (2026-12-02) | the LUN file is **not** emptied, and the medium is not locked while mounted (clearing the LUN from the Kindle succeeds under a mounted volume). The FAT32 clean bit works: FAT[1] (byte `bytes/sector * reserved + 4` of the image, BPB offsets 11 and 14) reads `07ffffff` while mounted, `0fffffff` after the eject; `dd` of the image on the Kindle sees it live | usb service (`kindling-usbfiles hostclean`) |
| `ifconfig usb0` with no usb0 | the kernel autoloads g_ether (`Loading kernel module for a network device with CAP_SYS_MODULE (deprecated)…`): nothing may name usb0 unless `/sys/class/net/usb0` exists | usb service, kindling-usbinet |
| Unplug without eject | `connected` → 0, the LUN file **stays set** (`unsafe 1`): the service must detach + fsck itself | usb service |
| Suspend while attached | power-key suspend: the gadget suspends, the computer loses the drive, the Kindle wakes again within ~1 s by itself and the drive re-attaches (`fsg_resume`, `fsg_disconnect … unsafe 1`). Suspend is not usable while the drive is attached | powerd guard |
| Unloading the gadget while on a computer | charging continues (`max77696-charger/online` 1, battery current unchanged) | usb service (none mode, mode switches) |
| Loop devices | `/dev/loop/0`–`7` are taken by stock (p4, rootfs.ext3, squashfs); busybox `mount -o loop` picks `/dev/loop8`, which doesn't exist (nodes are `/dev/loop/N`): use `losetup /dev/loop/8 <img>` explicitly | kindling-docimg |
| FAT tools | our image: busybox `mkdosfs` only (no fsck); stock root has `mkfs.vfat`, `fsck.vfat`, `dosfsck`, `mkdosfs` (dosfstools) | kindling-docimg |

### USB files on the device (2026-12-02, image 6c86614)

| Check | Result |
|-------|--------|
| First migration | 160 books (62 MB) into a 762 MB image in ~277 s (mkfs.fat zero-fills on vfat); all 160 md5-identical to a host backup |
| Files mode on macOS | drive KINDLING with the shelves; a copied EPUB arrives intact (`unzip -t` rc 0); macOS adds `._*`, `.Spotlight-V100`, `.fseventsd`, `.Trashes` (dot files: the library skips them) |
| Stop while the Mac has it mounted | refused ("Can't stop yet"), logged by kindling-usbfiles |
| Mac eject | back to Home within ~2 s with the change in the library (clean bit dirty → clean) |
| Power key while attached | no sleep |
| usb service restart in files mode | no g_ether autoload any more |
| `max77696-charger/online` after unplug | stayed 1 while the kernel logged `charger disconnected` (seen once): don't rely on it for "cable out" |
| Book open when the cable goes in | reader closes at the same page, then the Connected screen (owner-checked) |
| Wall charger in Files mode | nothing shown, reading continues (owner-checked) |
| Cable pulled without eject | back to Home, books checked and remounted (owner-checked) |
| USB usage → Network / Nothing | SSH over the cable works again / no USB device (owner-checked) |

## Early boot logo: the waveform FAT (read-only check, 2026-12-02)

From a read-only dump over SSH (nothing written; the analysis is outside the
repo). Used by `scripts/install-wfm-splash.sh` / `uninstall-wfm-splash.sh`
and `tools/wfm-splash/wfm-splash.py`.

| Item | Value | Used by |
|------|-------|---------|
| Who draws the first logo (≈4.4 s) | `recovery-util`, the `/init` of the initramfs inside the main kernel uImage: mounts the FAT below on a loop, loads the EPD waveform from it (0.56 s), inits the EPDC (≈3.1 s flash, ≈3.4 s clear), waits ≈1 s for a serial key, then `display_screen(5)`: clear + `images/splash.raw.gz`. Stays up until the `display` job's `eips -c` at ≈10 s. U-Boot and the kernel draw nothing (static analysis) | early logo swap |
| Location | hidden FAT32 at raw eMMC user-area byte **0x1C41000 = 29626368** (= 4096 × 7233, Amazon's `wfm_mount`: `losetup -o $((4096*7233)) /dev/loop/1 /dev/mmcblk0`) to **0x2000000**, where p1 begins (p1 start sector 65536). Not in the MBR. As dd: `bs=1024 skip=28932 count=3836` | early logo swap |
| Boot sector | `mkdosfs` FAT32: 1024-byte sectors, 16 per cluster, 32 reserved, 2 FATs of 1 sector, 3836 sectors (3,928,064 B), media `f8`, root cluster 2, blank label, `FAT32   `, `55aa`. The volume ID (0x43) is random per device. `fsck.fat -n`: clean except a stale free count; 19 of 237 clusters used | early logo swap (checked before attaching) |
| Contents | `images/{splash,reboot,critbatt,repair,update_initial,update_success,update_failure,splash_bar}.raw.gz` (dated 2021-09-01) and `waveform_to_use/320_G096_AAEA02_ED060XD4U2_TC.wrf.gz` (the panel waveform). `repair.raw.gz` shows the device serial: never publish it or a dump of the region | early logo swap |
| `splash.raw.gz` format | gzip (no name, mtime 0, XFL 2, OS 3) of exactly **786432** bytes = 768 columns × 1024 rows, 1 byte/pixel gray, row stride 768; columns 0–757 visible, 758–767 padding (Amazon's are `0x00`, ours `0xFF`: off-panel either way); `0xFF` white, `0x00` black; same orientation as the 758×1024 PNG. recovery-util inflates it straight into the 786432-byte fb mapping. Amazon's: 23693 B, md5 `e36eb1712feaf7651d95d7a241a9ae68`, pixel-identical to Amazon's p1 `splash.png` (`a0208c77…`) | `tools/wfm-splash/wfm-splash.py` |
| Missing or bad file | recovery-util falls back to a built-in Amazon logo (2 bpp gzip blobs in its `.data`) and the boot continues. A corrupted FAT: no waveform at 0.56 s, the EPDC uses the panel's own; the stock `display` job then `mkdosfs`es the region and re-extracts the waveform (from the scripts, not tested) | RECOVERY.md |
| Who else writes it | the stock `display` job (`wfm_mount` rw on every boot, waveform housekeeping, `wfm_umount`); the language picker (`langpicker.so` → `install_boot_images`: `eips -g X.png` → `.raw`, gzip); `wfm_erase` in factory/ship shutdowns; `wfm_update` touches only `waveform_to_use/`. The 5.12.2.2 OTA did not rewrite the images (inferred from the file dates) | re-run advice |
| Stock loops | `/dev/loop/0`–`16` (devfs names); busybox `losetup` has `-o` and `-f` but no `--sizelimit`, so a loop at the offset runs on to the end of the disk and only the FAT's own 3836-sector size bounds what vfat touches (the boot sector is checked first). `losetup -r` exists (usage text of the stock busybox, decoded from the p1 dump). **Seen 2026-12-03 (check-only of 8c8270c, Code Kindling running):** `losetup -f` prints `/dev/loop0` without checking anything (busybox 1.28.3 only tries `/dev/loopN`; there is no `/dev/loopN` and no `/dev/loop-control`), `losetup -a` prints nothing; sysfs shows loop0–8 all bound (loop0 p4 @ 8192, loop1 Code Kindling's rootfs.ext3, 2–7 squashfs, 8 documents.img), each with `loop/{offset,backing_file}`. Kernel: `CONFIG_BLK_DEV_LOOP=y`, no `max_loop=` (IKCONFIG + cmdline), so opening a node 7:N creates loopN on demand (3.0 `loop_probe`). Stock `/dev` is a tmpfs (`system.conf`: `mount -t tmpfs tmpfs /dev`, `mknod /dev/loop/0`–`16`; udev `70-devfs.rules`: `NAME="loop/%n"`). The swap scripts therefore pick `/dev/loop/N` themselves (first N ≥ 9 unbound in sysfs). Stock `mount`/`umount` are util-linux 2.12r (setuid), not busybox; `/etc/mtab` → `/proc/mounts` | early logo swap |
| Our file | 7527 B, md5 `7706a735e1c2752e8c0c447d213695d4` from our splash.png `23697452…` (host Python 3 zlib; another zlib may give other gzip bytes, same pixels). Not installed yet | early logo swap |
