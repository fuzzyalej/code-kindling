# Early boot takeover ("option C"): design

Status: implemented, host-tested and running on the developer's device since
2026-11-30 (staged test plan steps 1-7 passed). An independent safety review
(2026-11-29) found two bugs that could leave one boot with no UI (S1, S2),
four functional issues (F1-F4) and five minor ones (M1-M5); all are fixed
here (see [Review findings](#review-findings-and-what-changed)). Before
installing: the read-only pre-checks (`install-early-boot.sh --check-only`),
then the runtime gate rehearsal with dummy jobs
(`scripts/rehearse-early-gate.sh`), then the [staged test plan](#on-device-test-plan-staged).

## Summary

* **Hook point:** the stock upstart event `starting system_setup`. At that
  moment /var/local, p4 (`/mnt/base-us` and `/mnt/us`), the EPDC display,
  touch, udev, the firewall and the low-battery check are all done, and
  **none** of dbus, X, lab126, powerd, volumd, wifid, pillow or the framework
  exist. They all descend from `started system_setup`.
* **Technique: a gate, not a cleanup.** One small upstart task on p1,
  `/etc/upstart/kindling-early.conf` (`start on starting system_setup`,
  `task`). Upstart does not let `system_setup` run while a task started by its
  `starting` event is still running. The task runs
  `timeout -t 45 -s KILL sh /mnt/base-us/emergency.sh --early`. emergency.sh
  either returns (stock goes on exactly as without the file), or **the hook
  process itself** stops `system_setup` while it still holds it, so the stop
  can only ever hit a held job. Then the Amazon UI stack never starts, and
  Code Kindling runs.
* **All logic stays on p4** (`emergency.sh --early`, a new mode that reuses
  every existing check). The p1 file has no logic: one bounded command, then
  `exit 0`. It only runs emergency.sh if that file contains the exact line
  `KINDLING_EARLY_API=1`.
* **Fallbacks:** the jailbreak's bridge job (`framework_ready`) still runs
  emergency.sh as before. A per-boot lock makes sure the two paths never both
  switch. If early mode itself can't work (the gate isn't held, or the stop
  has no effect), it drops the lock and leaves this boot to the bridge path.
* **No path leaves neither OS up.** Once `system_setup` may have been
  stopped, every outcome is either Code Kindling running, or stock resumed
  (`start --no-wait system_setup`), or as a last resort `reboot -f`; the boot
  counter is kept, so the 3-strike guard advances on repeated failures. This
  includes a stop that a stalled upstart processes late (watched for; rows
  24, 24a). Exceptions: the handoff itself killed after "ready" (row 26),
  and a stop that upstart sits on while answering the handoff's `status`
  calls for `EARLY_SETTLE` s (24a, not expected); both need a hard reset
  and leave the counter advanced.
* **Expected gain:** Code Kindling's stage 1 starts about 14 to 16 s after
  the kernel starts. Today it starts at `framework_ready` + settle + stopping
  18 jobs, which was about 67 s + 5 to 10 s on the dumped stock boot. No X, no
  Java and no stock UI flash. The Code Kindling splash is up about 2 s after
  the Amazon splash, instead of after the stock home screen.

## Why

Today `emergency.sh` runs from the jailbreak's `bridge.conf` (`start on
framework_ready`). By then the whole Amazon stack is up: the splash with its
progress bar, X/blanket/awesome, about 20 lab126 daemons and the Java
framework. The switcher then stops 18 of those jobs. That takes a long time,
the stock home screen flashes up, and the stop list is an ad-hoc list of jobs
that are already running. The goal is to take over before any of that
starts. That needs one file on p1, the first change of the "never modify p1"
rule, so that change is kept minimal, dumb and removable.

## The stock boot, measured

Sources: the stock rootfs image (`device-dump/firmware-dump/mmcblk0p1.img`,
FW 5.12.2.2, read with `debugfs`), its `/etc/upstart/*.conf` and helpers
(`functions`, `userstore`, `display`, `battery`, `monitor_functions`), and the
dmesg of a stock boot (`device-dump/firmware-dump/dmesg.txt`). Each stock
daemon logs one harmless `undefined instruction` line (a CPU feature probe)
when it starts. Those lines give a per-process timeline, in kernel seconds
since boot. The time spent in U-Boot before t=0 is not visible.

Facts from the image:

* `/sbin/init` is a shell wrapper that runs `/sbin/init.exe`, **upstart
  0.6.6** (the version string in both `init.exe` and `initctl`).
  `/etc/init` is a symlink to `/etc/upstart`. `initctl` supports `--no-wait`.
* busybox **1.28.3**: `timeout [-t SECS] [-s SIG] PROG ARGS` (the decoded
  usage text of the stock binary; the stock `shutdown.conf` also uses
  `timeout -t 150 ...`). `usleep` and `setsid` exist (`/bin/usleep` and
  `/usr/bin/setsid`).
* `/usr/sbin/mntroot rw|ro` is the stock way to remount `/`. It runs
  `mount -o remount,rw|ro /`, and the stock jobs `modules.conf` and
  `system_setup_after_shpm.conf` use it.
* The stock jobs use only these stanzas: `start/stop on`, `env`, `export`,
  `script` blocks, `exec`, `respawn`, `task`, `emits`, `console
  output|none`, `expect fork`, `normal exit`, `description`, `version`.

### Event graph (job → what it does → what it emits)

Times are kernel seconds from the dmesg. "after X" means started on that
event.

```
startup
└─ system            /dev tmpfs + nodes (loop/0..16), / ro, /var tmpfs; exec udevd (6.6 s);
   │                 post-start: udevadm trigger/settle, hwclock
   started system ─┬─ syslog, console, cron, recevent, sshd
                   ├─ network (task): hostname, lo, iptables-restore /etc/sysconfig/iptables
                   └─ +started syslog: system_cramfs_loopbacks → squashfs /dev/loop/2..7
                                       → emits mounted_fs_loopbacks
mounted_fs_loopbacks → modules (task, 8.4–8.6 s): fsl_otg_arc, ehci_hcd, fuse
                       → loaded_fuse, loaded_ppp_async, loaded_fakekey, loaded_modules_dependencies
started system + loaded_fuse + started syslog → filesystems (milestone only)
started filesystems → filesystems_keys (n/a on wario) ; fuelgauge
started filesystems_keys → filesystems_nh (p2 → /usr/share/nh, 8.9 s) → mounted_nh → n_setup → n_ready
                         → filesystems_var_local (p3 → /var/local, 9.3 s) → mounted_varLocal | migrate_DB
mounted_varLocal + loaded_modules_dependencies
     ├─ display (task): waveform check, modprobe mxc_epdc_fb (the kernel already loaded it at 3.1 s),
     │                  f_display splash = eips -c; sleep 1; eips -f -g splash.png   ◀ Amazon splash ≈10–11 s
     │                  (our ASCII splash instead once scripts/install-boot-splash.sh swapped splash.png; see Branding)
     │                  → display_ready
     ├─ touch (task): cyttsp4 (10.1–11.2 s) → loaded_touch
     └─ prereg
started filesystems_var_local → filesystems_userstore: /etc/upstart/userstore start
                                  = mntus [--fsck] mount → /dev/loop/0 vfat on /mnt/base-us,
                                  mount /mnt/us (fsp FUSE), modprobe g_file_storage (11.4 s)
                                  → mounted_userstore
                              → iohwlogs, printklogs
display_ready + mounted_userstore → battery (task): low-battery wait / poweroff → battery_ready
                                  (f_display critbatt when low: ours after scripts/install-p1-screens.sh)
started filesystems_userstore + started filesystems_var_local → filesystems_setup
battery_ready + loaded_touch + loaded_ppp_async + loaded_fakekey + started filesystems_setup
   → system_setup  (pre-start only: clear the "system" monitor counter)        ≈12.5 s
     ▲▲▲ GATE: kindling-early.conf runs on "starting system_setup" ▲▲▲
started system_setup ─┬─ devcap (devcap-daemon 12.7 s) → devcap_ready
                      └─ system_setup_after_shpm
devcap_ready → dbus → dbus_ready → lipcd (13.2 s), demd, perfd,
                                   home_wait (puts cpu0 back to "ondemand" once Home is up)
display_ready + devcap_ready → early_progress (spinner over the splash)
started system_setup_after_shpm + started demd → lab126
   → powerd, volumd, cmd, wifid, todo, archive, rcm, otav3, otaupd, dpmd, appmgrd,
     dynconfig, usbnetd, testd, stackdumpd, wandwrapper (13.5–14.5 s); deviced, phd, tmd
started dbus + started dynconfig → x (lxinit/blanket/awesome, 19.6–20.6 s) → lxinit_ready
   → x_setup → x_setup_ready; + blanket_loaded_langpicker → langpicker → langpicker_ready
n_ready + langpicker_ready → lab126_gui (≈21.8 s) → emits start_splash → splash (progress bar)
   → contentpackd, kb (22.2 s), pillow (23.0 s); contentpack_font_ready
     → framework (cvm 26.9 s), webreader
started framework → framework_setup: waits for FrameworkStarted
   → framework_ready (≈67 s on this boot: passwdlg 66.3 s, dmld 67.2 s)
      → bridge.conf (→ /mnt/us/emergency.sh), dmld, scanner, stored, kfx*, ...
```

Not shown: monitors that only start on failures (`system_monitor`,
`x_monitor`, `lab126_gui_monitor`), and jobs that are started explicitly
(`ota-update`, `wifim`, `wifis`, `wand`, `shutdown`, ...).

### What is ready when

| Need | Provided by | Ready before `starting system_setup`? |
|---|---|---|
| `/var/local` (p3) | filesystems_var_local pre-start | yes (`started filesystems_var_local` is in filesystems_setup's condition) |
| p4: `/mnt/base-us` (vfat on loop0) + `/mnt/us` (fsp) | filesystems_userstore pre-start | yes (`started filesystems_setup` needs `started filesystems_userstore`) |
| `/tmp` (tmpfs via /var) | system pre-start | yes |
| udev, `/dev/input/*`, loop nodes | system (exec + post-start settle) | yes |
| EPDC framebuffer + waveform | kernel (3.1 s) + display | yes (`battery_ready` needs `display_ready`) |
| touch (cyttsp4) | touch | yes (`loaded_touch`) |
| low-battery check | battery | yes (`battery_ready`) |
| firewall (`iptables-restore`), hostname, lo | network | yes (`started system`, ~6.6 s) |
| fuse, ehci, otg modules | modules | yes |
| dbus, lipc, lab126 daemons, powerd, volumd, wifid, X, pillow, framework | below `started system_setup` | **no, none of them** |

## Choice of hook point

Requirements: p4 is mounted (flag and image), /dev and the modules are ready,
the display works (for our splash), and nothing of the UI stack has started.

| Candidate | Problem |
|---|---|
| `started filesystems_userstore` / `mounted_userstore` | display, touch and the battery check may still be running in parallel. A low battery would no longer power off cleanly before our boot. |
| `display_ready and mounted_userstore` (battery's own condition) | Runs at the same time as the battery task. Nothing would hold `system_setup` back, so the UI stack would race us. |
| **`starting system_setup`** | **Everything above is done, and nothing of the UI exists yet. It is the single root of the whole Amazon userspace (`devcap`, `system_setup_after_shpm` → `dbus` → `lab126`/`x` → ... → `framework`).** |
| `starting x` / `starting lab126_gui` | dbus, lipcd, lab126 and its ~15 daemons (powerd, volumd, wifid, ...) already run. We would need to stop them again, which is the bridge path's problem in a smaller form. |
| `framework_ready` (today) | Everything runs, and the stock UI is on screen. |

`system_setup` is a pure "state" job: a pre-start only, no main process. Its
pre-start just clears the stock "system" reboot counter. Holding or stopping
it changes nothing else.

### Gate, not cleanup

Two techniques were compared:

* **(b) Let jobs start, then stop them.** This is what the bridge path does
  now, only earlier. It races upstart (jobs half-started, monitors
  triggered), still needs a stop list, and gains little.
* **(a) Hold the chain at its root (chosen).** In upstart, the `starting JOB`
  event is blocking. The job stays in `start/starting` until every job
  started by that event has reached its goal, and for a `task` that means it
  has finished. So while `kindling-early` runs, `system_setup` cannot start,
  and nothing below it can either. **Phase 1 (the process inside the task)**
  then runs `stop --no-wait system_setup` itself, while it holds it. In
  upstart's job state machine (`job.c`), changing the goal of a job that is
  in `starting` only records the goal. When the blocking event finishes,
  `job_next_state()` goes from STARTING with goal STOP to STOPPING, and then
  to WAITING. The pre-start never runs and `started system_setup` is never
  emitted, so no other job starts. `stopping system_setup` and `stopped
  system_setup` **are** emitted; that is harmless: only `dbus.conf` reacts
  (`stop on stopping system_setup`), and dbus is not running at the gate.
  `--no-wait` matters: a waiting `stop` would stall against the very task
  that holds the job (until its deadlines or the 45 s kill).

Both upstart behaviours are standard (the 0.6 init(5) "starting" semantics
and the job state machine) and were checked in the upstart 0.6.6 source by
the review. No Amazon job uses `start on starting`, but NiLuJe's USBNetwork
(installed on this device) does: `usbnet-preinit.conf` is `start on starting
volumd`, a job with a pre-start, so the blocking `starting` event has run on
this very init at every boot (field evidence for Q1, re-review N2). Holding
a job and **stopping it while held** has **not been run on this device**.
Hence the runtime rehearsal (`scripts/rehearse-early-gate.sh`, two inert dummy jobs, no
reboot) before installing, and the design does not depend on them blindly:

* Phase 1 stops `system_setup` only if `status` shows it held
  (`start/starting`), and then confirms the goal changed (`stop/starting`).
  The handoff then lets the *settled* state decide: goal start (stock is
  booting: unmounted, then watched `EARLY_SETTLE` s for a stop that upstart
  processes late (N1); none: counter back, and since early mode doesn't work
  here the lock is dropped and the bridge switches at `framework_ready`);
  `stop/*` (Code Kindling, unless `devcap` / `system_setup_after_shpm` run,
  i.e. the stack started anyway: then `reboot -f`); no status at all
  (resume stock).
* Bail after the stop uses `start --no-wait system_setup`: stock continues
  from where it was held. The hook runs again, sees the lock and returns at
  once.

### Stock jobs still running under Code Kindling

| | bridge path (today) | early path |
|---|---|---|
| system (udevd), syslog, console, cron, recevent, network (done) | running | running |
| fsp (FUSE for /mnt/us), g_file_storage module | running / loaded | running / loaded |
| dbus, lipcd, devcap, demd, perfd, dynconfig, deviced, phd, usbnetd, stackdumpd, testd, ... | **still running** (not in the stop list) | never started |
| NiLuJe USBNetwork's `usbnet-preinit` / `usbnet` (`starting` / `started volumd`) | ran at boot; stopped with volumd | never started (Code Kindling has its own `usb` service); in stock outcomes they run as before |
| 18 stopped jobs (framework ... mesquite) | started, then stopped | never started |
| ath6kl (WiFi) | loaded by wifid | not loaded; Code Kindling's wpa_supplicant service runs `modprobe ath6kl_sdio` itself |
| cpu0 governor | `ondemand` (home_wait) | stock leaves it at `performance` → **emergency.sh sets `ondemand` 20 s after stage 1** (`early_governor`) |

The firewall (network.conf, `started system`) and the hostname are set before
the gate, so Code Kindling's SSH-over-WiFi rules (RECOVERY.md) behave the
same. Code Kindling's `usb` service already unloads `g_file_storage`
before loading `g_ether`.

## The p1 file: `board/kindle/pw2/stock-addons/kindling-early.conf`

```
description "Code Kindling early boot hook (runs /mnt/base-us/emergency.sh --early)"
version "kindling-early 2"

start on starting system_setup

task
console none

script
    /usr/bin/timeout -t 45 -s KILL /bin/sh -c '[ -f /mnt/base-us/emergency.sh ] && grep -q -x KINDLING_EARLY_API=1 /mnt/base-us/emergency.sh && exec /bin/sh /mnt/base-us/emergency.sh --early' </dev/null >/dev/null 2>&1 || true
    exit 0
end script
```

(Version 1 read `/mnt/us`, the FUSE view; see below.)

* `task`: the gate. No `respawn`, no `stop on`. A `stop on stopping
  system_setup` would make upstart kill our own handoff.
* **Everything that touches p4**, including the `[ -f ]` and the `grep`, runs
  inside `timeout -t 45 -s KILL`, the busybox 1.28 syntax. Outside the
  timeout there is only `|| true` and `exit 0`. Upstart 0.6 runs scripts with
  `sh -e`.
* **p4 through the raw vfat mount, not FUSE.** `/mnt/base-us` is the vfat
  filesystem itself; `/mnt/us` is the `fsp` FUSE view on top. On Linux 3.0, a
  process whose FUSE request the daemon has already read waits
  *uninterruptibly*: SIGKILL only takes effect when `fsp` answers. That is
  the one way to defeat the 45 s bound, so neither the hook nor phase 1 ever
  touches `/mnt/us` (emergency.sh sets `US=/mnt/base-us` in early mode, and
  both phases log through the same driver). `/mnt/us/emergency.sh` is the
  same file, so renaming it from USB drive mode still disables the hook.
* busybox 1.28 `timeout` forks a daemonized watcher that, at the deadline,
  sends the signal to **one PID** (the one that exec'd the program), not the
  tree. That PID is phase 1, the process that holds the gate, so killing it
  ends the task. The handoff is detached (setsid) and survives, which is
  what the protocol below expects.
* `grep -x KINDLING_EARLY_API=1`: an old Code Kindling switcher, the
  jailbreak's own `emergency.sh` or any other script never gets `--early`.
  (An older switcher would treat `--early` as a bridge run, and stop nothing
  while the UI keeps starting.)
* If `timeout` is missing, or a future busybox rejects `-t`, the command
  fails and emergency.sh is not run: no-op, and the bridge path stays.
* Worst-case delay to stock **at the gate**: 45 s (the SIGKILL). Phase 1
  itself gives up after `EARLY_WAIT` (20 s) + `EARLY_CONFIRM` (3 s), measured
  with `/proc/uptime`, and each of its `initctl` calls is cut off after 5 s;
  in practice the decision takes a few seconds. After a
  successful stop, the bail path is bounded by runit stage 1, which early
  mode runs under `timeout -t 120 -s KILL` (see failure row 21).
* Only stanzas the stock jobs use. `scripts/lib/upstart-check.sh` checks the
  file, and the same checker accepts all 99 `.conf` files of the current p1
  backup unchanged (96 Amazon jobs, the jailbreak's `bridge.conf`, NiLuJe's
  `usbnet.conf` and `usbnet-preinit.conf`).

## emergency.sh `--early` (phase 1) and `--handoff --early` (phase 2)

The rule that fixes review finding S2: **only the process that holds the
gate ever stops the gate job.** Phase 1 runs inside the `kindling-early`
task, so `system_setup` is held for exactly as long as phase 1 lives. The
handoff (detached) does the slow work and only *asks*; phase 1 stops
`system_setup`, confirms, answers and exits (which releases the gate). The
handoff never acts on `system_setup` except to resume stock after a
failure. Messages are one-line files in `/tmp/kindling` (tmpfs), written
atomically (tmp + `mv`).

```
kindling-early task = phase 1 (holds system_setup)   detached handoff (setsid)
─────────────────────────────────────────────────    ─────────────────────────────────────────────
T0 = uptime; use /mnt/base-us (never FUSE)
precheck: kindling dir, boot.flag, lock,
  attempts<3, image present, USB, OTA,
  FAT flags (FSCK_FAIL_STARTUP, USERSTORE_READONLY,
  /mnt/base-us ro)  → lock "early: stayed on stock", exit
lock "early"; copy self to /tmp/kindling
early.hook = "PID T0"
spawn ──────────────────────────────────────────▶   EXIT trap: request "stock" unless "go"
poll early.request until T0 + EARLY_WAIT (20 s)      no early.hook → stay stock (nothing to take over)
  │                                                  re-check flag/USB/OTA/FAT
  │                                                  hook still waiting? (F1: else leave at once)
  │                                                  draw kindling/splash.png with eips (bg)
  │                                                  hook still waiting? recover/trial/apply update
  │                                                  loop free? hook still waiting? e2fsck -p
  │                                                    (killed at T0 + EARLY_WAIT + 1: N7)
  │                                                  hook still waiting? mount, runit stages,
  │                                                  pre-flight chroot sh / launcher --version
  │                                                  last USB/OTA/FAT look; hook still waiting?
  │                                                  boot.attempts += 1 (tmp + sync + mv)
  │◀──────────────────────────── early.request ────  "ready"
status (retried ≤ 1 s) = start/starting?
  no status → answer "released no-status"
  other     → answer "released not-held …"
< 18 s left before the 45 s kill? → "released late"
stop --no-wait system_setup   (we hold it)
poll ≤ EARLY_CONFIRM (3 s) for stop/starting
  (every initctl call: timeout -t 5 -s KILL)
answer "stopped …" | "unconfirmed rc=… …" ───────▶  wait for the answer, or for phase 1 to be gone
exit 0 → gate released                              wait for phase 1 to exit, then ≤ EARLY_SETTLE (10 s)
  (stop/starting → stop/waiting: nothing starts)      for system_setup to settle; the settled state decides:
                                                       goal start  → answer "released …": undo, counter
                                                                     back (lock dropped if not held /
                                                                     no status → bridge)
                                                                     else (a stop was sent, or phase 1
                                                                     gone without answering): unmount,
                                                                     watch EARLY_SETTLE s for a late
                                                                     stop (N1) → stop/* = bail (reboot -f
                                                                     if the stack started); none: undo,
                                                                     counter back + lock dropped after a
                                                                     clear answer, both KEPT if phase 1 is
                                                                     gone or its stop was cut off (rc 137)
                                                       stop/*      → devcap / system_setup_after_shpm
                                                                     running? → reboot -f (counter kept)
                                                                     else → Code Kindling:
                                                                     bind /proc /sys /dev /dev/pts p4
                                                                     runit 1 under timeout 120 s
                                                                     (KINDLING_EARLY_SPLASH=1 only if
                                                                     eips really drew), cpu0 → ondemand
                                                                     runit 2 ... 3, unmount, reboot -f
                                                       no status   → answer "released …": undo;
                                                                     else bail: start --no-wait
                                                                     system_setup (rc 0 trusted), else
                                                                     reboot -f (counter kept)
no request by T0 + 20 s: answer "released timeout",
  exit 0 (stock boots; the late handoff sees the
  answer and leaves before touching the image)
handoff says "stock": answer "released stock", exit 0
```

* **Phase 1 is bounded by itself**: ≤ `EARLY_WAIT` + `EARLY_CONFIRM` + a few
  `status` calls ≈ 24 s, from `/proc/uptime` deadlines (iteration counts are
  only a backstop). It never waits for anything else. **Every `initctl`
  call in early mode** (`status`, `stop`, `start`, both phases) runs under
  `timeout -t 5 -s KILL` (`IC_LIMIT`), so a stalled upstart costs at most
  5 s per call instead of hanging phase 1 until the hook's 45 s SIGKILL
  (re-review N1). The SIGKILL stays the backstop for anything else.
* **Late-stop guard (N1).** busybox `timeout` kills only the `initctl`
  process: a stop request it had already sent can still be processed by
  upstart later, after the handoff has looked at the gate. So phase 1 sends
  the stop only while at least 2 × `IC_LIMIT` + `EARLY_CONFIRM` + 5 = 18 s
  are left before the hook's kill: the stop and the last confirming
  `status` take ≤ 5 s each, the confirmation ≤ `EARLY_CONFIRM` + 1 s
  (whole-second deadlines), and 4 s cover the log lines, the answer and the
  hook's timer starting a little before phase 1 reads `T0`. So it always
  confirms and answers before that kill. Otherwise it answers
  `released late` and stock boots (normally the stop goes out by `T0` +
  ~21 s, far from the `T0` + 27 s limit).
  And whenever a stop was sent (`stopped`, `unconfirmed`) or phase 1 died
  after "ready" without answering, but the gate settled with goal start, the
  handoff unmounts and watches the gate for `EARLY_SETTLE` more seconds: a
  late `stop/*` → `bail` (`reboot -f` if devcap / system_setup_after_shpm
  run, else resume stock). Without this, a stop landing late left
  `system_setup` stopped next to a half-started stack, with neither OS up
  (re-review case x1b; `t_n1_late_stop`).
* **A failing `status` is retried for about 1 s** before phase 1 gives up,
  and that is answered as `released no-status`, not "not held" (N5).
* **The handoff knows whether phase 1 still waits**: `early.answer` is empty
  and `kill -0 <PID from early.hook>` succeeds. If phase 1 dies without
  answering, the settled gate state decides as above (a stop issued just
  before dying shows up as `stop/waiting`; goal start is watched for a late
  stop first).
* **The counter is written before "ready"**, so nothing slow sits between
  the request and the stop. It goes back **only** when the gate job was seen
  with goal start (stock definitely booting) after a clear answer from
  phase 1. After a stop, every failure keeps it (S1); so do phase 1 dying
  after "ready" without an answer and a stop cut off by its timeout
  (`unconfirmed rc=137`): the stop may still be in flight, it is not a clean
  "no", so repeats trip the 3-strike guard (N1).
* **Bail after the stop (`bail`, early branch):** kill processes in the
  chroot, unmount everything (newest first), restore the hostname, then
  `start --no-wait system_setup` and redraw the stock splash (in the
  background). **No other job is started by hand**: upstart starts them
  itself, in order. It then polls up to `EARLY_SETTLE` for goal start; if
  `status` never answers but `start` returned 0 it trusts that; otherwise
  `reboot -f`, never while an OTA runs. If the stack had already started
  (devcap running), it goes straight to `reboot -f`: `start` would not
  bring dbus back. The counter guards against loops.
* **Lock (`/tmp/kindling/attempted`), shared with the bridge path:**

| Early outcome | Lock | Bridge at `framework_ready` |
|---|---|---|
| no kindling dir / no flag / attempts ≥ 3 / no image | none (nothing to retry) | same checks, same result |
| USB, OTA or suspect FAT at boot | `early: stayed on stock (...)` | **no switch** (the escape is respected even if the cable is pulled) |
| image/pre-flight failure, USB/OTA/FAT during the checks, hook timeout (`released timeout` / `released late`), hook died after "ready" without answering (counter kept) | `early` | no switch (broken image: no retry) |
| Code Kindling running | `early` | never fires (no framework) |
| failure after the stop, or a late stop (stock resumed or rebooted) | `early` | no switch |
| gate not held / no status at phase 1's check / stop had no effect (goal still start, no late stop within `EARLY_SETTLE`) | **removed**, counter restored | **switches the old way** |
| e2fsck still running when phase 1 stopped waiting (killed, N7) | **removed**, nothing counted | **switches the old way** (e2fsck without a time limit) |

### Branding

* The Amazon `display` job always draws `splash.png` (≈10–11 s), before
  the gate.
* Before that, at ≈4.4 s, comes the **first** logo of every boot, and it
  is not from p1 at all: `recovery-util` (the `/init` of the initramfs built
  into the kernel uImage) draws `images/splash.raw.gz` from a hidden FAT32,
  Amazon's "waveform partition", at raw eMMC byte 0x1C41000 (29626368) up
  to p1 (0x2000000), and it stays up through kinit and the p1 boot until
  the `display` job clears the screen at ≈10 s. Format and layout:
  [DEVICE-FACTS.md](DEVICE-FACTS.md), "Early boot logo". Optional early
  logo swap: `scripts/install-wfm-splash.sh` puts our splash there (from
  Code Kindling over SSH, or from stock USBNetwork; the device side always
  runs in the stock root, via `chroot /proc/1/root` from Code Kindling).
  `tools/wfm-splash/wfm-splash.py` converts the 758×1024 splash PNG
  (the device's `kindling/splash.png`, `--png FILE`, or `--render`: built
  on the host from `src/kindling-splash`, the identical picture) into the
  768×1024 8-bit raw + gzip. Filesystem level only: a **free** loop at the
  offset, picked by the script, not by busybox `losetup -f` (on the device
  that only tries `/dev/loopN` and names a nonexistent `/dev/loop0`):
  `/dev/loop/N`, the first N ≥ 9 that sysfs shows unbound, the node made
  with `mknod b 7 N` on the tmpfs `/dev` only if missing (and removed
  again); never Amazon's `wfm_mount`, which hard-codes `/dev/loop/1` and
  runs `mkdosfs` on it if its mount fails. The loop is proved unbound before
  the attach and, after it, at the offset, backed by `/dev/mmcblk0`, of the
  expected size, and showing the boot sector; the trap only ever detaches
  the loop the script attached, `mount -t vfat`, temp
  file + md5 + `mv` + sync + md5, `umount` + `losetup -d` (trap: also on
  failure or a dropped session), then read back read-only. It refuses while
  the stock `display` job runs (it mounts this FAT on every boot), while
  the FAT is mounted or a loop sits at the offset, during an OTA, or when
  the boot sector is not the FAT we know (checked before anything is
  attached). Amazon's file is backed up once on the user storage
  (`kindling/wfm-backup/splash.raw.gz.amazon`, plus a read-only `dd` image
  of the region) and fetched to the host before the FAT is touched. A
  missing or broken file is not fatal: `recovery-util` falls back to a
  built-in Amazon logo and the boot goes on. Amazon rewrites the file on a
  language change and probably on a factory reset: re-run the installer
  afterwards. Undo: `scripts/uninstall-wfm-splash.sh`
  ([RECOVERY.md](RECOVERY.md)). With both swaps installed, the `display`
  job's `eips -c; sleep 1` still gives one white flash at ≈10 s between
  the two (identical) pictures; removing it would need a p1 change.
* Optional boot splash swap: `scripts/install-boot-splash.sh` replaces
  `/opt/amazon/low_level_screens/splash.png` on p1 with our
  `kindling/splash.png` (same format) and keeps the Amazon one as
  `splash.png.amazon`. Then the ≈10.5 s frame is already ours. The
  handoff compares the files (`cmp -s`, busybox 1.28 has it; else md5sum)
  and, if p1's splash.png is byte-identical to `kindling/splash.png`, no
  real localized `/var/local/eink/images/splash.*` exists (f_display would
  have drawn that; on stock `splash.png` there is a symlink to p1's
  splash.png, which does not count) and no charger is online (the battery job may have left
  `critbatt.png` up), skips its eips redraw but still counts the splash as
  drawn: stage 1 gets `KINDLING_EARLY_SPLASH=1` (DU row updates only), and a
  stock outcome redraws `splash.png.amazon`. Undo with
  `scripts/uninstall-boot-splash.sh`; see [RECOVERY.md](../RECOVERY.md).
* Code Kindling's stage 1 now runs `kindling-early-splash` in the
  background. It renders `kindling/splash.png` on p4 with
  `kindling-splash -o …png` (new: a dependency-free 8-bit grayscale PNG
  writer, same format as the stock 758×1024 splash.png), and only re-renders
  when the image version changes (`splash.png.ver`).
* At the next early boot, the handoff draws it with the stock
  `eips -f -g kindling/splash.png` as soon as it starts (≈12.6 s). That is
  before e2fsck, in the background, and never waited on for more than 5 s.
* If the outcome is stock, the stock splash is redrawn
  (`/var/local/eink/images/splash.png` if present and not just a link to
  p1's splash.png (it is one on stock), as `f_display` does, else
  `/opt/amazon/low_level_screens/splash.png.amazon` if the swap is installed,
  else `/opt/amazon/low_level_screens/splash.png`). The splash job and
  early_progress never run in early mode: they start on `start_splash` and
  `devcap_ready`, below the gate.
* emergency.sh passes `KINDLING_EARLY_SPLASH=1` into stage 1. Stage 1's
  `kindling-splash` finds its own picture already on screen and only updates
  the boot-step rows (DU), so there is no second full-screen flash, and the
  screen goes from our splash straight to the launcher. Without a PNG (the
  first boot after install), stage 1 draws the splash with one GC16.
* Optional low level screens swap, the boot splash swap's sibling:
  `scripts/install-p1-screens.sh` puts Code Kindling versions of the other
  stock screens in `/opt/amazon/low_level_screens` on p1 (Amazon's kept as
  `<name>.png.amazon`, never overwritten; undo with
  `scripts/uninstall-p1-screens.sh`, **before any Amazon OTA**). Sources:
  `assets/low-level-screens/<name>.txt`, rendered by
  `tools/low-level-screens/gen-screens.py` with the splash's own 12×24 font
  at the splash's position (x=31, y=92), committed as `<name>.png`
  (758×1024 8-bit gray, the stock format; `tests/scripts/p1-screens.sh`
  fails when a PNG is stale). Who draws what (FW 5.12.2.2, from the p1 dump):

  | Screen | Says | Drawn by | Seen |
  |---|---|---|---|
  | `critbatt.png` | battery critically low, charge it | `battery` task, `f_display critbatt`, before `battery_ready` (so before the gate); blanket's shutdown module also has a critbatt screen | **every boot path**, Code Kindling's early boot included, when the battery is < 4 % or ≤ 3460 mV. `/var/local/eink/images/critbatt.png` is a symlink to p1's file, so ours shows |
  | `reboot.png` | please wait, restarting | blanket's shutdown module (`showScreen reboot`, also OTA's reboot) | stock only (shutdown/reboot from the Amazon UI) |
  | `repair.png` | needs repair | `x_monitor` (`f_display repair`) after X failed past its reboot limit, then a cust_service shutdown | stock only |
  | `update_initial.png`, `update_success.png`, `update_failure.png` | update running / done / failed | blanket's OTA module (`otaSplash*`) | stock only, during an Amazon OTA |
  | `splash_bar.png` (506×38) | an empty progress bar | `f_display_splash_bar`, which **nothing calls** in FW 5.12.2.2 (blanket's splash draws its own bar; `early_progress` animates `/usr/share/early_progress/*.png`) | never: **left alone**. Swapping a file nothing draws would only add p1 writes, and its fill geometry (x=125, y=857) would sit on our splash's `--==[ booting ]==--` row |

  `f_display` and blanket prefer a localized
  `/var/local/eink/images/<name>.{raw,raw.gz,png}` (that directory is a link
  to `/var/local/blanket/low_level_screens/images`, regenerated by blanket
  when the language is set). On this device it holds blanket's own
  localized `reboot`, `repair` and `update_*` `.raw.gz` (real files), so
  those four of ours show only where that copy is missing; the installer
  warns per screen. Only `critbatt` (a symlink there) is sure to show.
  Neither the localized copies nor `emergency.sh` are touched: emergency.sh
  draws only splash.png(.amazon), and with a charger online it already
  assumes critbatt may be on screen and redraws our splash.
* Boot steps (`[*]` rows of the ASCII art): emergency.sh records the ones it
  finishes (`splash_step`: storage, rootfs, e2fsck, amazon) in
  `KINDLING_SPLASH_STEPS`, which `in_root` hands to stage 1; stage 1 and the
  launcher's run script report the rest (`kindling-splash --step`). See
  [src/kindling-splash/README.md](../../src/kindling-splash/README.md).

## Failure modes

Each row has a host test in `tests/scripts/early-boot.sh` (function in the
last column). "Counter" is `kindling/boot.attempts`.

| # | Failure | Outcome | Recovery | Test |
|---|---|---|---|---|
| 1 | hook not installed / removed / wiped by an OTA | bridge path exactly as today | — | (bridge suite, `run.sh`) |
| 2 | hook file unparsable | upstart ignores it. The installer asks upstart (`status kindling-early`) and removes the file if it was not loaded | re-run installer | `t_install` (upstart rejects), `t_job_stanzas` |
| 3 | `emergency.sh` missing | hook is a no-op in milliseconds; stock (the bridge is a no-op too) | — | `t_job_runs` |
| 4 | emergency.sh without the exact `KINDLING_EARLY_API=1` line (old, foreign, marker indented or commented) | not run by the hook; the bridge runs it as today | `scripts/deploy.sh` installs a current one | `t_job_runs` |
| 5 | emergency.sh syntax error / exits non-zero | hook exits 0; stock continues (the bridge behaves as today) | fix emergency.sh over USB | `t_job_runs` |
| 6 | emergency.sh phase 1 hangs | each `initctl` call is cut off after 5 s (N1); otherwise the SIGKILL at 45 s releases the gate; stock continues ≤ 45 s late. **Exception:** a process in uninterruptible sleep can't be killed; the hook and phase 1 therefore never use FUSE (see the p1 file). A gate never released has no software recovery (serial only): that is what the rehearsal checks first | rename emergency.sh over USB | `t_job_runs` (hang) |
| 7 | `timeout` missing / busybox ≥ 1.30 syntax / `timeout -s KILL` doesn't kill | hook no-op; bridge path. The installer refuses such a device (it measures the kill: rc 137 within 3 s, F4) | — | `t_job_runs`, `t_install` |
| 8 | p4 / kindling dir not visible | exit 0; the bridge may try later | — | `t_job_runs`, `t_early_flag_missing` |
| 9 | no `boot.flag` | stock | — | `t_early_flag_missing` |
| 10 | counter ≥ 3 | flag → `boot.flag.disabled`, stock | rename it back | `t_early_stays_stock_final` |
| 11 | USB cable / charger at boot | stock, lock written: the bridge does not switch later. volumd starts normally, so **USB drive mode works** | delete `kindling/boot.flag` from the drive | `t_early_stays_stock_final` |
| 12 | OTA pending / running | stock, lock written | let it finish | `t_early_stays_stock_final` |
| 13 | stock FAT state suspect: `/var/local/system/FSCK_FAIL_STARTUP`, `/var/local/USERSTORE_READONLY`, or `/mnt/base-us` mounted `ro` (F2) | stock, lock written (the stock framework deals with it first); also re-checked before the point of no return | let stock handle it; see RECOVERY.md | `t_early_fat_suspect` |
| 14 | USB plugged between phase 1 and the handoff, or during the checks | request stock, image unmounted, stock splash redrawn | — | `t_early_stays_stock_final` |
| 15 | bad image: no free loop, e2fsck rc ≥ 4, mount fails, runit stages missing, pre-flight fails | request stock within seconds, nothing stopped, counter untouched; a fresh update is rolled back; no bridge retry | deploy a good image | `t_early_image_broken` |
| 16 | handoff never spawns, dies, or takes > 20 s | phase 1 answers `released timeout` and returns. The late handoff sees the answer at its next check and leaves **before** touching, mounting or counting anything (F1); no splash redraw over the starting stock UI. An e2fsck still running then is SIGKILLed (it runs under `timeout` until `T0 + EARLY_WAIT + 1`, N7): stock, no rollback of a fresh update, nothing counted, and the lock is dropped, so the bridge path (framework_ready) checks the image without a time limit and switches this boot (an e2fsck too slow for the early window would otherwise be killed at every boot) | (next boot is normal) | `t_early_hook_timeout`, `t_early_concurrent`, `t_n7_e2fsck_bounded` |
| 17 | phase 1 times out just as the handoff says "ready" | phase 1's answer wins (no stop); handoff: counter back, unmounted | — | `t_early_hook_timeout` |
| 18 | `system_setup` not held when phase 1 looks (`status` ≠ `start/starting`), or `status` fails for ~1 s (retried, N5: answered `released no-status`, not "not held") | no stop; counter back, unmounted, lock dropped → bridge path switches at framework_ready | — | `t_early_gate_not_held`, `t_n5_status_retry` |
| 19 | `stop --no-wait` has no effect or fails (goal stays start) | `unconfirmed`; system_setup starts; after `EARLY_SETTLE` s without a late stop (N1), same as 18. If the stop was cut off by its 5 s timeout (`rc=137`): counter and lock kept instead (it may still be in flight; row 24a) | — | `t_early_stop_ignored`, `t_n1_late_stop` |
| 20 | **`status` fails right after the stop (S1)** | phase 1 keeps polling (≤ 3 s), the handoff polls the settled state (≤ 10 s); a transient failure changes nothing: Code Kindling runs, counter kept. If `status` never answers again: resume stock (`start --no-wait`, trusted if rc 0), else `reboot -f`; counter kept | — | `t_early_s1_status_after_stop` |
| 21 | failure after the stop (bind, runit stage 1 fails or **hangs**: killed after 120 s) | cleanup, `start --no-wait system_setup` only; the hook re-runs, sees the lock, returns; stock resumes from the gate. Counter kept (failed boot) | — | `t_early_fail_after_stop` |
| 22 | … and system_setup does not come back | `reboot -f` (not during an OTA); the counter guards | hold power 20 s / USB escape | `t_early_fail_after_stop` |
| 23 | **gate released before the stop (S2; impossible with 0.6.6 semantics: the stop comes from the process that holds it)** | the stop hits a started job: `devcap` / `system_setup_after_shpm` running → no Code Kindling next to the stack; `reboot -f`, counter kept | the counter guards | `t_early_s2_released_before_stop` |
| 24 | phase 1 SIGKILLed / dies after "ready" without answering | the settled state decides: `stop/waiting` → Code Kindling (or `reboot -f` if the stack runs); goal start → watched `EARLY_SETTLE` s for a late stop (row 24a), then stock with the **counter kept** and the lock kept (N1); stuck (never exits) → handoff gives up after the 45 s bound, nothing stopped, counter kept | the counter guards | `t_early_hook_timeout`, `t_n1_late_stop` |
| 24a | **upstart stalls while phase 1 stops (N1)**: a stop request processed only after the handoff saw goal start (phase 1's `stop` cut off by its 5 s timeout, or phase 1 SIGKILLed with it in flight, x1b) | phase 1 sends the stop only with ≥ 18 s left before the hook's kill (`released late` otherwise) and always answers; the handoff watches the gate `EARLY_SETTLE` s after any stop: late `stop/*` → `bail`: `reboot -f` when devcap / system_setup_after_shpm run, else `start --no-wait system_setup`; counter kept (also when nothing lands: stock, lock kept). A longer stall makes the handoff's own `status` calls fail (cut off after 5 s): unknown state after a stop → resume (`start` cut off too) → `reboot -f`. Residual: upstart answering the handoff's `status` with goal start for `EARLY_SETTLE` s while still sitting on the older stop request (not expected: a stalled upstart answers nothing, and once it runs again it reads the queued request) | hard reset; the counter guards | `t_n1_late_stop` |
| 25 | Code Kindling hangs or crashes later | unchanged: hold power 20 s; after 3 failed boots stock comes back by itself | RECOVERY.md | (bridge suite) |
| 26 | supervisor killed after the stop | no UI; upstart idle | hold power 20 s; counter; USB escape | — |
| 27 | `eips` missing / slow / hung / fails | no early splash / never blocks (≤ 5 s wait, redraw in background); stage 1 is told "drawn" only if eips exited 0 (M5) | — | `t_early_splash` |
| 28 | stale or broken `splash.png` | wrong version shown, or the Amazon splash stays, until the launcher draws (cosmetic) | re-rendered at the next boot | `t_early_splash_render` |
| 29 | counter write interrupted (power loss) | written as `boot.attempts.tmp` + sync + `mv`: the old or the new value, never an empty file read as 0 (M4); a write that fails → stock, nothing stopped | — | `t_early_counter_atomic` |
| 30 | installer / uninstaller interrupted, ssh session drops | the device-side script writes its output to `/tmp/kindling-early.remote.out` (no SIGPIPE half-way) and traps HUP/INT/TERM/PIPE, so `/` is always remounted read-only; p1 has no file, the old file, or the complete new file (a `.tmp` is ignored by upstart). The host then asks the device what is there instead of guessing (M1) | re-run installer or uninstaller | `t_m1_ssh_drop`, `t_install`, `t_uninstall` |
| 31 | install on a different firmware graph | installer refuses (`devcap.conf` must `start on started system_setup`), `--force` to override | — | `t_install` |
| 32 | the bridge fires while an early handoff runs | impossible: `framework_ready` needs `system_setup` started, which is held; plus the lock | — | `t_early_happy` |
| 33 | p4 read through FUSE while the gate is held | never: the hook reads `/mnt/base-us`, and phase 1 / the handoff use it for everything (M2) | — | `t_job_stanzas`, `t_early_base_us` |

## Timing

From the event graph and the dmesg (one stock boot; kernel seconds):

| Milestone | Early path | Bridge path (today) |
|---|---|---|
| upstart starts | 5.4 s | 5.4 s |
| Amazon splash on screen (display job) | ≈10.5 s (ours with the boot splash swap) | ≈10.5 s (ours with the swap) |
| switcher starts | **≈12.5 s** (`starting system_setup`) | ≈67 s (`framework_ready` on this boot) |
| Code Kindling splash | ≈12.6 s (eips, if `splash.png` exists), else stage 1 | stage 1 (after the stops) |
| decision path | e2fsck -p (≈0.5–2 s) + loop mount + pre-flight (≈0.5 s) + counter | + 2 s settle + `stop` × 18 (framework/cvm teardown, several s) + the same checks |
| runit stage 1 | **≈14–16 s** (estimate) | ≈75 s on this boot (estimate) |
| launcher on screen | stage 1 + ~1–3 s | stage 1 + ~1–3 s |

The early path does not depend on how long Java takes. That is the variable
part of the stock boot (`framework_ready` came at 67 s on the dumped boot,
with font scanning running). Expected gain: tens of seconds, roughly
`framework_ready` − 12.5 s + 5–10 s of stopping. The Amazon UI (X, home
screen) never appears.

### How to measure on the device

* Every boot.log line now carries `up=<seconds since boot>` (from
  `/proc/uptime`; the RTC is useless at boot). Compare `up=` of
  `early: hook fired`, `early: hook answered 'stopped …'`, `runit stage 1` and `runit
  stage 2`, across early and bridge boots.
* Stock milestones: `/tmp/milestones` (`f_milestone`: `fs50`, `vi99`, `sys99`,
  `xx00`, `fr00`, `fr99`, ...). From Code Kindling it is the stock root's
  file: `cat /proc/1/root/tmp/milestones`. In an early boot it ends before
  `sys99` (system_setup's pre-start never runs).
* `dmesg | grep 'undefined instruction'` lists the start time of each stock
  daemon. In an early boot, nothing after `g_file_storage` should appear.
* Stopwatch from pressing power to the launcher's first frame, 3 boots each.

## Install, uninstall, recovery

### Install (host, stock booted with USBNetwork)

```sh
scripts/backup-stock.sh && scp root@192.168.15.244:/mnt/us/kindling/stock-backup.img ~/   # if not done
scripts/install-early-boot.sh --check-only    # read-only pre-checks (expected values printed)
scripts/rehearse-early-gate.sh                # runtime gate rehearsal with dummy jobs, no reboot
scripts/deploy.sh --no-build --no-reboot      # switcher with KINDLING_EARLY_API=1
scripts/install-early-boot.sh --dry-run       # shows every remote command
scripts/install-early-boot.sh
```

Then follow the [staged test plan](#on-device-test-plan-staged): its first
reboot with the hook uses an emergency.sh **without** the marker.

`install-early-boot.sh` works in this order:

1. Local checks: `upstart-check` (stanzas, start-on syntax, `sh -n` of the
   body with sh, busybox sh and dash), `start on starting system_setup`,
   `task`, and `timeout -t N -s KILL` present. Any failure: refuse.
2. Device facts in one ssh call. It refuses unless `/etc/upstart/system_setup.conf`
   exists (it is stock, not Code Kindling), `devcap.conf` starts on `started
   system_setup` (otherwise `--force`), `timeout -t` works **and
   `timeout -t 1 -s KILL sh -c 'sleep 5'` returns 137 within 3 s** (F4: that
   kill is the one mechanism that bounds the gate), no OTA job runs, `/` is
   `/dev/root` ext3 **ro** (rw: someone else is working on p1, so refuse
   unless `--force`), and there are ≥ 16 KiB free. It only warns if
   `emergency.sh` lacks the marker. Identical md5 already installed: it just
   checks upstart and exits.
3. Upload to `/tmp/kindling-early.conf.upload` (tmpfs), md5 check. A mismatch
   is a refusal, with p1 untouched.
4. One remote shell: md5 again, `mntroot rw` (checks `rw` in /proc/mounts),
   copy to `/etc/upstart/kindling-early.conf.tmp` (upstart ignores non-`.conf`
   files), md5, `mv` (atomic rename on the same fs, so upstart sees one
   complete file), sync, md5 of the final file (removed again on mismatch).
   Robust to a dropped session (M1): its output goes to
   `/tmp/kindling-early.remote.out` and is only sent at the end, HUP / INT /
   TERM / PIPE run `exit 1`, and the EXIT trap (rm tmp; `mntroot ro`, else
   `mount -o remount,ro /`) therefore always runs. If no `OK installed`
   arrives, the host asks the device what p1 has now (and shows the device
   log): the complete file → it continues with step 5; nothing → "not
   installed"; unreachable → "state unknown" with what to do (re-run, or
   uninstall; `mntroot ro` / clean reboot; never hold power while `/` is rw).
5. `status kindling-early` must say `stop/waiting` within 5 s: upstart
   parsed and loaded it through inotify. If not, the file is removed again
   and the installer fails. It never runs `initctl reload-configuration` by
   itself (F3: that re-parses every stock job on a running system, and idle
   jobs waiting on compound events may then not start until the next
   reboot); `--reload` opts into one reload (reboot afterwards).

No existing file on p1 is modified, moved or backed up. One file is added.

### Read-only pre-checks (`install-early-boot.sh --check-only`)

The safety review's on-device checks C1-C11, in one ssh call, strictly
read-only (no remount, nothing written, nothing drawn). Each line is
`PASS`, `FAIL` (with the expected value), `INFO` or `MANUAL`:

| | What | Expected |
|---|---|---|
| C1 | `initctl version`, `status` of system_setup / devcap / dbus / ota-update / kindling-early | `upstart 0.6.6`; `start/running` (devcap, dbus with a process); `ota-update stop/waiting`; kindling-early unknown before install |
| C2 | md5 of init.exe, initctl, busybox, mntroot, setsid and the relevant `/etc/upstart` files; known third-party jobs listed as INFO, pinned by md5 (`EARLY_KNOWN_JOBS`: the jailbreak's `bridge.conf`, NiLuJe's `usbnet.conf` and `usbnet-preinit.conf`; an unknown version of one of these FAILs on its own line); 96 Amazon `*.conf`; who mentions `system_setup`; no **Amazon** job with `start on ... starting` (USBNetwork's `usbnet-preinit` has `start on starting volumd`, far below the gate); system_monitor ignores system_setup; `/etc/init`, `/etc/mtab` links | the FW 5.12.2.2 dump's values (any difference: redo the analysis). Replayed offline: 18 PASS / 0 FAIL on both the 2021 dump (97 `*.conf`) and the p1 backup of 2026-11-29 (99) |
| C3 | `/` mount, kernel command line, free space | `/dev/root / ext3 ro,…`, ` ro ` on the command line, ≥ 16 KiB |
| C4 | `/mnt/us` (fuse.fsp), `/mnt/base-us` (vfat rw), FAT flags | no `FSCK_FAIL_STARTUP`, no `USERSTORE_READONLY` |
| C5 | OTA files | none |
| C6 | `timeout -t 2 -s KILL` timing and rc; the killed shell does not go on; busybox 1.28.3; applet links; `usleep`; `eips` | rc 137 after 2-3 s |
| C7 | `grep -q -x` on an exact / indented / commented marker (stdin, no files) | `0 1` |
| C8 | milestones, messages, dmesg daemon times, `/var/local/upstart` | for the record (Q9, Q12) |
| C9 | charger `online` (the check runs over USB, so the cable is in) | at least one `1` |
| C10 | `eips -f -g …splash.png` | MANUAL (draws on screen) |
| C11 | `kindling/stock-backup.img` | present, and a copy off the device |

### Gate rehearsal (`scripts/rehearse-early-gate.sh`)

Runs, on the real stock init and with no reboot, exactly the upstart and
busybox behaviour the hook relies on, with two inert jobs (`kgt-target`: a
gate job with no `start on`, so it only starts by hand; `kgt-hook`: a task
`start on starting kgt-target` running a waiter under `timeout -t 20 -s
KILL`). No real stock job is touched. Tests: T0 (`timeout -s KILL` kills the
one PID), R0 (a `.conf.tmp` is ignored, the rename is loaded by inotify),
A (hold while the task runs, release when it exits), B (`stop --no-wait`
while held returns at once: `stop/starting`, then `stop/waiting`, and
pre-start/post-start never run, i.e. no `started`), C (start again after a
held stop: the holder runs again), D (the holder's timeout releases the
target after ~20 s), E (the holder stops the target itself while holding it:
the phase-1 pattern), F (`status` never prints nothing during the stop
transition; S1 evidence). PASS/FAIL per line; exit 0 only if all pass.

The device side runs detached (`setsid`, script and output in
`/tmp/kgt-rehearse.<pid>.sh` / `.out`, one pair per run, so a second upload
never rewrites a script that busybox ash is still reading) and always
removes the two files from p1 and remounts `/` read-only at the end: after
a failure, on HUP/INT/TERM, and when the ssh session drops (it does not
depend on the session; the host reconnects to collect the result). A
backstop timer ends it after 240 s + 3 × hold. One run at a time: the
running device side holds `/tmp/kgt-rehearse.lock` (its PID inside); a
second run or `--cleanup` refuses (`KGT-BUSY`, exit 2, nothing touched)
while that PID is a live rehearsal (its command line names a
`kgt-rehearse.<pid>.sh`), and takes over a stale lock: that run is gone, or
its PID now belongs to another process (re-review N4).
`--cleanup` removes leftovers by hand; `--dry-run` prints the device
script. Any FAIL or hang: **do not install**; investigate with
stock fully up (nothing is at risk).

### Uninstall

`scripts/uninstall-early-boot.sh [--dry-run]`: `mntroot rw`, remove
`kindling-early.conf` (and a leftover `.tmp`), sync, `mntroot ro` (also on
failure or a dropped session, as in install step 4), check `/` is ro, check
upstart reports `Unknown job`. Code Kindling then starts only via the
bridge, as before.

### Manual recovery

| Situation | What to do |
|---|---|
| Disable the hook without touching p1 | Rename or delete `/mnt/us/emergency.sh` from USB drive mode (stock always boots with the cable in). The hook and the bridge then do nothing. Removing just the `KINDLING_EARLY_API=1` line disables only the hook. |
| Remove the hook, stock SSH | `scripts/uninstall-early-boot.sh`, or on the device: `mntroot rw; rm -f /etc/upstart/kindling-early.conf; mntroot ro` |
| Remove the hook, Code Kindling SSH | `chroot /proc/1/root /bin/sh -c 'mntroot rw; rm -f /etc/upstart/kindling-early.conf; mntroot ro'` (/proc/1/root is the stock root) |
| Hook delays stock every boot (≤ 45 s) | rename `/mnt/us/emergency.sh`, then read `kindling/boot.log` |
| Stock comes up but something on p1 is broken | `idme --postmode diags && reboot`, then from diags mount `/dev/mmcblk0p1` and delete the file, or restore `stock-backup.img` with dd (RECOVERY.md). **This needs a shell, i.e. stock (or diags) must still boot.** |
| The gate is never released (stock hangs at the Amazon splash every boot, with or without the cable) | No software recovery reaches this state: USB drive mode, USB networking and WiFi all start *below* the gate. Only the serial console helps. This is why the rehearsal and the staged plan come first, and why the gate is bounded by the SIGKILL and never touches FUSE. |
| `/` left read-write after an interrupted install/uninstall | `mntroot ro` from a stock shell, or a clean `reboot` (the kernel mounts `/` read-only). Do not hold the power button while it is read-write (p1 is `barrier=0,data=writeback`). |

## On-device test plan (staged)

Prerequisites: stock backup off the device, Code Kindling working via the
bridge, USBNetwork, `make` image. Keep a cable handy (USB escape). After each
step, read `kindling/boot.log` (`early:` lines, `up=` stamps). Any surprise:
stop, uninstall (step 8), investigate.

1. **Pre-checks, nothing installed.** `scripts/install-early-boot.sh
   --check-only`: every line PASS (or understood). C2 lists `bridge.conf`,
   `usbnet.conf` and `usbnet-preinit.conf` as INFO (known third-party jobs);
   C11 FAILs until `kindling/stock-backup.img` is on the device. Run C10 by hand (`eips -f
   -g /opt/amazon/low_level_screens/splash.png`, or `splash.png.amazon` once
   the boot splash swap is installed). Run `scripts/deploy.sh
   --no-build` (new switcher, new image). Reboot: the bridge path must behave
   exactly as before (no `early:` lines; `up=` stamps present). Note the
   bridge timings. In Code Kindling check `kindling/splash.png` + `.ver`
   appear. From stock, `eips -f -g /mnt/us/kindling/splash.png` must show the
   Code Kindling splash the right way round (Q6).
2. **Gate rehearsal.** `scripts/rehearse-early-gate.sh`: every test PASS,
   `verified: no dummy job files on p1, / is read-only`. Answers Q1, Q2, Q3,
   Q4, Q10 and the timeout release on the real init. Any FAIL: do not go on.
3. **Install with emergency.sh lacking the API marker.** Comment the marker
   out: `sed -i 's/^KINDLING_EARLY_API=1$/# KINDLING_EARLY_API=1 (staged test)/'
   /mnt/us/emergency.sh` (the bridge path is unaffected). Run the installer
   (it warns about the marker); `status kindling-early` → `stop/waiting`.
   `reboot`, and **unplug the cable right after it** (with the cable in at
   boot, the bridge honours the USB escape and stays on stock, so this step
   would show nothing). Stock boots with no visible delay (compare the
   bridge's first `up=` with step 1's), the bridge switches to Code Kindling
   as before, and boot.log has **no** `early:` line (the hook ran but did
   not start emergency.sh). Nothing proves here that the hook ran at all:
   upstart 0.6.6 does not log task starts, so don't look for it; step 4
   proves it with `early: hook fired`. Boot stock again (cable in at boot)
   and check `sys99` is in `/tmp/milestones`.
4. **Marker back, flag absent.** Restore the marker (`scripts/deploy.sh
   --no-build --no-reboot`, or `sed` back), `mv kindling/boot.flag
   kindling/boot.flag.off`. Reboot: stock. boot.log has `early: hook fired
   (system_setup is starting; storage /mnt/base-us)` at `up≈12` and `no
   boot.flag`, and later the bridge's `no boot.flag`. In `/tmp/milestones`,
   `sys99` is later than the hook's `up=` (Q1: the task ran before
   system_setup's pre-start).
5. **Flag + broken image** (as in RECOVERY.md: random 8 MB `rootfs.ext3`).
   `reboot`, and **unplug the cable right after it**: with the cable in at
   ≈12 s, phase 1 takes the USB escape (`USB/charger connected at boot`)
   and never looks at the image, so the step would pass without testing
   anything. Stock, a few seconds late at most. boot.log: `e2fsck rc=8` and
   `ABORT: e2fsck reported uncorrectable errors in
   /mnt/base-us/kindling/rootfs.ext3 (rc=8)` (stock e2fsck 1.41.10 on
   garbage: "Bad magic number in super-block", exit 8; the image is never
   mounted), phase 1's `early: the handoff chose stock; releasing
   system_setup`, then the bridge's `already attempted this boot (lock
   ...: early)`. `boot.attempts` unchanged (it may exist from earlier
   bridge boots). Put the image back.
6. **USB escape**: cable plugged at boot (Q5). Stock, the drive appears on
   the PC. boot.log `USB/charger connected at boot`, lock `early: stayed on
   stock`, then the bridge's `already attempted`. Delete and recreate
   `boot.flag` from the drive to prove the path.
7. **Happy path**, cable unplugged at boot. Expect the Amazon splash, the Code
   Kindling splash about 2 s later, then the launcher, with no stock UI.
   boot.log: `early: ready`, `early: hook: stop --no-wait system_setup
   (rc=0) while holding it` (logged by the hook's PID), `hook answered
   'stopped …'`, `Amazon UI stack held off`. Check: `status system_setup`
   (from Code Kindling: `chroot /proc/1/root /sbin/status system_setup`) →
   `stop/waiting` (Q2); `status devcap` → `stop/waiting`; `pidof dbus-daemon
   Xorg cvm lipc-daemon` → nothing; `cat
   /sys/devices/system/cpu/cpu0/cpufreq/scaling_governor` → `ondemand` after
   ~20 s; WiFi from cold, USB networking, touch, frontlight, suspend/resume,
   SSH rules (Q7, Q8). Boot good after 60 s + touch. Record `up=` of
   `runit stage 1`.
   * *Optional, failure after the stop* (Q3): upload a test image that is the
     current image with `/etc/runit/1` changed to `exit 1` as
     `rootfs.ext3.new` (deploy). Reboot: boot.log `runit stage 1 failed`,
     `early: resuming the stock boot`, `stock boot resumed`, and the stock UI
     comes up. The next boot rolls back the update (`update trial failed`)
     and boots Code Kindling.
   * *Optional, 3-strike guard*: reboot 3× without touching the screen →
     `boot attempt 1/3 … 3/3`, then the 4th boot is stock with
     `boot.flag.disabled`.
8. **Uninstall**: `scripts/uninstall-early-boot.sh`, reboot. The bridge path
   is back (no `early:` lines; Code Kindling after `framework_ready`).

## Open questions (verify on the device before installing)

Step numbers refer to the staged plan.

| # | Question | Checked in step |
|---|---|---|
| Q1 | Upstart 0.6.6 holds `system_setup` in `start/starting` until the `starting`-triggered task ends | 2 (rehearsal A), 4. Field evidence already: USBNetwork's `usbnet-preinit` (`start on starting volumd`) runs at every boot on this init |
| Q2 | `stop --no-wait` from inside the holding task leads to `stop/waiting`, with no devcap/dbus. If not, the design falls back to the bridge by itself (rows 18, 19) | 2 (rehearsal B, E), 7 |
| Q3 | `start --no-wait system_setup` after a bail resumes the stock boot (the hook re-runs, returns at once) | 2 (rehearsal C), 7 (optional) |
| Q4 | `status` prints `JOB goal/state`, never nothing during the stop transition | answered: `DEVICE-FACTS.md` records `ota-update stop/waiting`; 2 (rehearsal F) |
| Q5 | `max77696-charger/online` already reads 1 at ≈12 s with a cable plugged at power-on (it was the USB escape node for the bridge path at ≈67 s) | 6 |
| Q6 | stock `eips -f -g` draws our PNG upright and not inverted | 1 |
| Q7 | WiFi works from cold (ath6kl not preloaded by wifid; firmware load through the stock udevd) | 7 |
| Q8 | nothing in Code Kindling relied on the stock daemons the bridge path left running (dbus, lipcd, devcap, deviced, ...) | 7 |
| Q9 | e2fsck + mount + pre-flight stay well under 20 s, including after an unclean shutdown (journal replay) | 1 (C8), 7 |
| Q10 | upstart notices a new `/etc/upstart/*.conf` via inotify and ignores `*.conf.tmp` (the installer otherwise removes the file; `--reload` is opt-in) | 2 (rehearsal R0), 3 |
| Q11 | the `chroot /proc/1/root ... mntroot` removal works from Code Kindling | optional |
| Q12 | the stock "system" reboot counter (`/var/local/upstart`, cleared by system_setup's pre-start) | answered by the review: only `system_monitor` increments it, nothing reads it; not clearing it in early boots is harmless |
| Q13 | an Amazon OTA with the extra file present: expected harmless (OTAs replace or patch known files); the hook disappears with a full p1 rewrite, and the bridge path stays | n/a |

## Review findings and what changed

The 2026-11-29 safety review ("safe after specific fixes") and the changes
made for each finding:

| Finding | Change |
|---|---|
| R1: the gate has no recovery path if never released; release rests on unexercised upstart behaviour and the busybox kill | `scripts/rehearse-early-gate.sh` (runtime rehearsal with dummy jobs, no reboot); `install-early-boot.sh --check-only` (C1-C11); the installer measures the kill (F4); FUSE removed from the gate (M2); manual recovery table says plainly that a never-released gate needs serial |
| S1: one failed `status` after the stop undid the attempt with system_setup stopped: no UI, counter restored | the counter goes back only when the gate job is seen with goal start; unknown status keeps polling; still unknown after a stop → resume stock (`start --no-wait`, rc 0 trusted) or `reboot -f`, counter kept; the stop's exit code is checked (`unconfirmed`) |
| S2: the gate could be released between the handoff's check and its stop | phase 1, which holds the gate, issues the stop itself (request/answer protocol above); uptime deadlines; counter written before "ready"; after the stop, devcap / system_setup_after_shpm must not be running, else `reboot -f` |
| F1: after a hook timeout the late handoff still did e2fsck, mount and pre-flight while stock booted | `early_check_hook` before the splash, the image renames, e2fsck, the mount and the point of no return; no stock-splash redraw when the hook gave up on its own |
| F2: early mode ignored the stock FAT failure state | `FSCK_FAIL_STARTUP`, `USERSTORE_READONLY` or `/mnt/base-us` ro → stock with the lock (phase 1 and the last look) |
| F3: automatic `initctl reload-configuration` | removed; `--reload` opt-in |
| F4: only `timeout`'s syntax was checked | the installer requires `timeout -t 1 -s KILL` → rc 137 within 3 s |
| M1: an ssh drop could leave p1 read-write and the host claiming nothing was installed | remote output to a device file, `trap 'exit 1' HUP INT TERM PIPE`, RW flag set before `mntroot rw`; the host re-queries the device and reports the real state; same for uninstall and the rehearsal (which runs detached) |
| M2: hook and phase 1 used FUSE | `/mnt/base-us` in the `.conf` (version 2) and for everything in early mode |
| M3: design doc inaccuracies | FUSE/SIGKILL, "cannot be released", 45 s scope, diags needing a shell, `stopping`/`stopped` emitted, Q4/Q12: corrected above |
| M4: `write_attempts` not atomic | tmp + sync + `mv` |
| M5: stage 1 told "splash drawn" when eips merely started | eips's exit code goes to `/tmp/kindling/eips.rc`; `KINDLING_EARLY_SPLASH=1` only if 0 |
| (stage 1 hang after the stop meant a hard reset) | early mode runs stage 1 under `timeout -t 120 -s KILL`; a hang then resumes stock |
| (upstart-check.sh failed spuriously under zsh) | no reliance on IFS splitting; `emulate -L sh` when sourced from zsh |

Host tests reproducing S1 and S2 (`t_early_s1_status_after_stop`,
`t_early_s2_released_before_stop`) and M1 (`t_m1_ssh_drop`) fail on the
switcher and installer from before these changes and pass now.

### Follow-up re-review (of 1d936bc)

The re-review (same day) confirmed every fix above in the code and found:

| Finding | Change |
|---|---|
| N1: a stop from a phase 1 SIGKILLed mid-`initctl` (upstart stalled ~20 s) could land after the handoff chose "undo": `system_setup` stopped next to a half-started stack, neither OS, counter put back (case x1b) | every early-mode `initctl` call under `timeout -t 5 -s KILL`; phase 1 sends the stop only with ≥ 18 s left before the hook's kill (`released late` otherwise); after any stop (or phase 1 gone after "ready") with goal start, the handoff unmounts and watches the gate `EARLY_SETTLE` s: late `stop/*` → `bail` (`reboot -f` if the stack started); phase 1 gone without an answer, or its stop cut off (`unconfirmed rc=137`), keeps the counter and the lock (rows 19, 24, 24a) |
| N2: `--check-only` C2 FAILed on the device because of NiLuJe's USBNetwork jobs; "no stock job uses `start on starting`" was false there | C2 allow-lists `bridge.conf`, `usbnet.conf`, `usbnet-preinit.conf` by md5 (from the p1 backup of 2026-11-29; INFO lines, not counted; an unknown version FAILs with its `start on` / `stop on` lines); 96 Amazon jobs; wording fixed here and in the rehearsal script ("no Amazon job"; `usbnet-preinit` is `start on starting volumd`). Replayed offline against both p1 images: C2 all PASS |
| N3: staged steps 3 and 5 passed vacuously with the cable in (USB escape); step 5's expected log line was wrong | "unplug the cable right after `reboot`" in steps 3 and 5 (and in RECOVERY.md's broken-image check); step 5 expects `e2fsck rc=8` / `ABORT: e2fsck reported uncorrectable errors`, `the handoff chose stock`, `boot.attempts` unchanged; step 3 says the hook's run itself is not observable (step 4 proves it) |
| N4: rehearsal `--cleanup` (or a second run) while a detached run is active rewrote its script under it | per-run `/tmp/kgt-rehearse.<pid>.sh` / `.out`; run lock `/tmp/kgt-rehearse.lock` (PID inside): `--cleanup` and a second run refuse (`KGT-BUSY`, exit 2, nothing touched) while it is a live rehearsal, take over a stale one (dead PID, or PID reused by another process) |
| N5: one failed `status` at phase 1's check read as "not held" | retried for ~1 s; then `released no-status` (logged as "status unavailable"); as before, nothing stopped, the lock is dropped and the bridge switches this boot (row 18) |
| N6: tests could tear down before the handoff's final `reboot -f` (finish() drops its stdout first) | `run_script` waits for the supervisor PID to exit; teardown retries the removal once |
| N7 (info): an e2fsck already running when phase 1 gave up kept writing the image while stock booted | early-mode e2fsck runs under `timeout` until `T0 + EARLY_WAIT + 1`; killed (rc 137) → stock without rollback, nothing counted, lock dropped so the bridge path (framework_ready) runs the check without a time limit and switches this boot (row 16). The mount after a finished e2fsck has no journal left to replay |
| N8 (info): `reboot -f` during a stock OTA | no change: not possible at those points (OTA checked three times; `finish()` waits for it) |

`t_n1_late_stop`, `t_n2_check_only_allowlist`, `t_n4_rehearse_lock`,
`t_n5_status_retry` and `t_n7_e2fsck_bounded` fail on 1d936bc and pass now
(x1b reproduces as counter 2 → 1, no reboot); `t_n6_finish_race` fails with
the old harness (3 runs out of 3).

## Files

| File | Role |
|---|---|
| `board/kindle/pw2/stock-addons/kindling-early.conf` | the p1 upstart task |
| `scripts/emergency.sh` | `--early` / `--handoff --early`: phase 1 holds the gate and stops it on request (`early_hold_gate`, `early_stop_gate`), bounded `initctl` calls (`ic`), handoff side (`early_take_gate`, `early_check_hook`, `early_gate_settle`, `early_late_stop`, `early_undo`, early `bail`), lock coordination, splash, governor, `up=` in boot.log |
| `scripts/install-early-boot.sh`, `scripts/uninstall-early-boot.sh` | host-side install/remove over ssh (dry-run, `--check-only`, `--reload`) |
| `scripts/rehearse-early-gate.sh` | runtime gate rehearsal with two dummy jobs on a stock Kindle |
| `scripts/lib/early-boot.sh` | shared remote snippets (facts, kill measurement, rw/ro guard, state re-query, upstart check, removal, pre-checks) |
| `scripts/lib/upstart-check.sh` | static upstart 0.6.6 job checker |
| `board/kindle/pw2/rootfs-overlay/usr/sbin/kindling-early-splash`, `etc/runit/1` | splash.png for the next early boot; stage 1 updates the hook's splash in place (no second flash) |
| `src/kindling-splash/pngwrite.[ch]`, `splash.c` | `kindling-splash -o X.png` |
| `tests/scripts/early-boot.sh`, `tests/scripts/harness.sh`, `tests/scripts/stubs/*` | host tests (run by `tests/scripts/run.sh`); `stubs/_gate` models the held gate (held while phase 1's PID lives), `stubs/_fakejobs` a small upstart for the rehearsal |
| `tests/splash/png-test.sh` | PNG encoder test (`make test-png`) |
