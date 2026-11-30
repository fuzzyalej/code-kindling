# Early boot hook (branch `wk/early`): read-only safety review

- **Reviewed:** worktree `/home/fuzzyalej/Code/code-kindling-wt/early`, branch `wk/early` at `12c5755`.
- **Date:** 2026-11-29.
- **Scope:** brick risk first, then recoverability, then function.
- **Not done:** nothing was modified in any repo, and the Kindle was not contacted.
- **Ground truth used:**
  - the stock p1 image `device-dump/firmware-dump/mmcblk0p1.img` (FW 5.12.2.2), read with `debugfs`;
  - `device-dump/firmware-dump/{etc/upstart,dmesg.txt,mounts.txt,cmdline.txt}`;
  - the upstream **upstart 0.6.6** source (tarball from launchpad.net);
  - the upstream **busybox 1.28.3** `coreutils/timeout.c` (tarball from busybox.net).
- **Limit:** I could not run ARM binaries on the host. Statements about upstart and busybox behaviour come from the matching upstream source plus the version strings in the stock binaries. Amazon may have patched them, which is why §10 has a runtime rehearsal.

---

## 1. Verdict

**Safe after specific fixes.**

- **Brick risk.** No finding can damage p1 by itself. None leaves the device with neither OS and no way back, as long as the hook releases the gate.
- **The residual risk is the gate itself (R1).** If `system_setup` were never released there would be no software recovery at all. Upstart semantics (checked in source) and the 45 s `timeout` mean this shouldn't happen. But the pattern (`start on starting X`) has never been used on this firmware, so rehearse it at runtime first (§10). No reboot is needed for that.
- **Two real bugs (S1, S2) can leave one boot with no UI.** S1 also puts the boot counter back, so the 3-strike guard never advances.
- **The installer can leave p1 read-write if the ssh session drops (M1).**

Suggested order:

1. Fix M1 (installer signal traps; cheap).
2. Run the §9 pre-checks and the §10 gate rehearsal.
3. Staged test steps 0–3 are then OK. They never reach `stop system_setup`, so S1 and S2 can't happen there.
4. Fix S1 and S2 before step 4 (happy path) and before leaving the hook installed for daily use.
5. F1–F4 and the rest of the M items as convenient.

Tests: `sh tests/scripts/run.sh`, `busybox sh tests/scripts/run.sh` and `TEST_SH=dash sh tests/scripts/run.sh` all pass: 414 bridge-suite and 383 early-boot assertions, 0 failures. The worktree stays clean.

---

## 2. What I checked independently (and how)

| Claim | Source | Result |
|---|---|---|
| Upstart is 0.6.6 | `strings` on `/sbin/init.exe` and `/sbin/initctl` from the image: `0.6.6`, `com.ubuntu.Upstart0_6`. `/sbin/init` is a shell wrapper that execs `init.exe`. Links `libnih.so.1`, `libnih-dbus.so.1`, `libdbus-1.so.3` (file `libdbus-1.so.3.4.0`, i.e. dbus 1.2.x) | confirmed |
| Upstart loads only `*.conf`; `kindling-early.conf.tmp` is ignored | `init/conf.c` `conf_dir_filter()`: `strrchr(path,'.')` must equal `".conf"`. The stock dir also holds non-.conf scripts (`functions`, `userstore`, ...) that upstart already ignores | confirmed |
| An unparsable `.conf` only drops that job | `conf.c` `conf_reload_path()`: parse errors (`UNKNOWN_STANZA`, `UNTERMINATED_BLOCK`, `MISMATCHED_PARENS`, ...) are logged with `nih_error` and dropped. No class is registered, and other jobs are unaffected | confirmed |
| A task on `starting system_setup` holds `system_setup` | `event.c` `event_pending_handle_jobs()`: a job started by an event adds that event to its blocking list (`event_block`). `event_poll()` keeps the event in HANDLING while `blockers > 0`. `job.c`: a task only calls `job_finished()` (which unblocks) on reaching WAITING, not in RUNNING. `event_finished()` then moves `system_setup` (`job->blocker`) to its next state | confirmed |
| `stop` while held: no pre-start, no `started` event | `job.c` `job_change_goal()` only records the goal when the state is STARTING. On release, `job_next_state(STARTING, STOP)` gives STOPPING, which emits the `stopping system_setup` event (RESULT=ok). Then KILLED (no main process), POST_STOP (none), WAITING (emits `stopped system_setup`, instance destroyed). `started system_setup` is never emitted | confirmed |
| No deadlock | Upstart is single-threaded and event-driven and never waits on a process. `stop --no-wait` → `initctl.c` `stop_action()` → `job_class_stop(..., wait = !no_wait)` → the reply comes before the state change. A *waiting* `stop` would only stall until phase 1's own deadlines (25 + 10 s) or the 45 s kill, then return. Not permanent, but `--no-wait` is correct | confirmed |
| A failed hook doesn't stop stock | `event_finished()` moves the blocked job on whether or not the event failed (it only emits `starting/failed` extra) | confirmed |
| `start --no-wait system_setup` after a stop resumes stock | Creates a new instance → `starting system_setup` → the hook runs again (sees the lock, returns) → pre-start → `started system_setup` | confirmed in source (Q3) |
| `status` format (Q4) | `initctl.c` `job_status()` prints `"%s %s/%s"` (goal/state), adds `, process N`, and prints `" stop/waiting"` when there is no instance. If the instance disappears between GetInstance and GetAll, that is handled for `DBUS_ERROR_UNKNOWN_METHOD`, which is what dbus 1.2 returns. `DEVICE-FACTS.md` already records `ota-update stop/waiting` | confirmed |
| Stock jobs that reference `system_setup` | `devcap.conf`, `system_setup_after_shpm.conf` (`start on started system_setup`). `dbus.conf` (`stop on stopping system_setup`; not running at the gate, so no effect). `lab126.conf` only mentions `system_setup_after_shpm`. **Nothing** starts on `stopped system_setup`. `system_monitor.conf` does not list `system_setup` (only modules, display, battery, prereg, filesystems*, network, system). `x_monitor` and `lab126_gui_monitor` watch other jobs | no monitor or reboot is triggered |
| Emitters aren't blocked by the held compound events | `functions` `f_emit()` = `initctl emit --no-wait` | confirmed |
| No stock job uses `start on starting X` | grep over all 97 stock `.conf` files: none. Only `stop on stopping X` (the same blocking machinery) and `stop on starting langpicker` | the pattern has never run on this firmware → rehearse it (§10) |
| busybox `timeout -t N -s SIG` | busybox 1.28.3 `timeout.c`: a forked, daemonized watcher (setsid, stdio to /dev/null) checks `kill(parent,0)` every second, and at the deadline runs **`kill(parent, signo)` on that single PID**. The parent `exec`s the program in the same PID. Stock `/usr/bin/timeout` → busybox v1.28.3 | **kills only that one PID**, not the tree (see §3 R1 and M2) |
| Script spawning | `job_process.c`: scripts run as `/bin/sh -e /proc/self/fd/N`, and the child calls `setsid()`. `system_kill()` signals the process group, but only when upstart itself stops a job, which never happens to a finished task | ok |
| The detached handoff leaves the hook's process group | `/usr/bin/setsid` is util-linux (`usage: %s program [arg ...]`). Started with `&` from a non-interactive shell, its pid ≠ pgid, so it calls `setsid()` directly and execs | ok |
| Stock FAT fsck runs before the gate | `filesystems_userstore.conf` pre-start → `/etc/upstart/userstore start` → `mntus [--fsck] mount`, decided by `/var/local/system/vfat_{shutdown,bootup,fsck}`. `system_setup` needs `started filesystems_setup`, which needs `started filesystems_userstore` | confirmed |
| The "system" restart counter (Q12) | `system_monitor` increments and logs `system.restarts`; `system_setup`'s pre-start clears it. Nothing else reads it (`lab126_gui`, `x_monitor` and `mesquite` use their own names) | not clearing it is harmless |
| p1 mount and tools | cmdline `... root=/dev/mmcblk0p1 ro ...`. `/dev/root / ext3 ro,noatime,nodiratime,barrier=0,data=writeback`. `/etc/mtab` → `/proc/mounts`; `/etc/init` → `/etc/upstart`. `/usr/sbin/mntroot` runs `mount -o remount,rw\|ro /` after an `awk /\/dev\/root/` state check. p1 has `Maximum mount count -1`, `Errors behavior continue` | ok (note `barrier=0`: see M1) |
| The stock FUSE layer | `/sbin/fsp` is a 10 KB passthrough that links only libfuse, pthread and libc (no lipc or dbus) | low hang risk (M2) |
| `initctl` subcommands in 0.6.6 | start, stop, restart, reload, status, list, emit, reload-configuration, version, log-priority. **There is no `show-config`** | use the §9 alternatives |
| `upstart-check.sh` accepts all stock jobs | ran under POSIX `sh` over the 97 stock `.conf` files: 0 failures. The job file passes too | confirmed (in zsh it fails spuriously: IFS splitting) |
| Watchdog | `imx2-wdt` enabled (60 s, nowayout). No stock binary in `/bin`, `/sbin`, `/usr/bin` or `/usr/sbin` references `/dev/watchdog`; the kernel pings it | early mode loses no watchdog feeder |
| USB networking and sshd at the gate | `sshd.conf`: `start on started system` (runs, but has no interface). `usbnet-autostart.conf`: `start on (started volumd and started usbnetd)`, below the gate | **while the gate is held there is no USB network, no WiFi and no USB drive mode** |

---

## 3. Findings, by severity

Severity scale:

- **BRICK-RISK:** could damage p1, or leave neither OS bootable or recoverable without soldering.
- **STUCK:** recoverable, but only with effort.
- **FUNCTIONAL:** early boot won't work, or is flaky.
- **MINOR:** everything else.

### BRICK-RISK

No confirmed code defect. One residual risk that the procedure must address:

#### R1. The gate is the one place with no recovery path; its release rests on unexercised upstart behaviour and on the busybox kill.

- **Where:** `board/kindle/pw2/stock-addons/kindling-early.conf:33-40`; spec `docs/specs/2026-11-29-early-boot-design.md:442`.
- **Scenario.** While `system_setup` is held:
  - volumd isn't running, so there is no USB drive mode;
  - usbnet-autostart and wifid aren't running, so there is no network (sshd runs with no interface).

  If the gate were never released, none of the documented recoveries would work: the USB escape, renaming `emergency.sh`, `idme --postmode diags`, `uninstall-early-boot.sh`. Only serial would. Things that could cause it:
  - upstart behaving unlike upstream 0.6.6 (Amazon build; `start on starting` is unused on this firmware);
  - `timeout` not killing as expected;
  - phase 1 sitting in an uninterruptible wait (M2), since SIGKILL then can't take effect.
- **Assessment:** from the source, the release is guaranteed: no deadlock, and the hook exits within 45 s unless it is in D-state. The likelihood is low; the consequence is severe.
- **Fix / mitigation (procedure, not code):**
  1. Before installing, rehearse the exact mechanism at runtime with two inert dummy jobs (§10). That checks Q1–Q4, Q10 and the timeout release on the real init, while stock is fully up and recovery is trivial.
  2. Check `timeout -t 2 -s KILL` really kills (§9 C6), and make the installer check it too (F4).
  3. Keep staged step 1 (hook installed, `emergency.sh` absent) as the first reboot.
  4. Fix the docs: the "Stock boot itself broken → `idme --postmode diags`" row (spec `:442`) needs a shell. Say plainly that this only works if stock still boots, and that a never-released gate needs serial.
  5. Optional hardening: M2 (avoid FUSE in the hook).

### STUCK

#### S1. After `stop --no-wait system_setup`, one failed or empty `status` result makes the handoff "undo" and exit without restarting `system_setup`. Neither OS comes up, and the boot counter is put back.

- **Where:** `scripts/emergency.sh:764-776`. The `*)` branch at `:769`, and `:775`, call `early_undo` (`:721-734`) after the stop at `:756` and after verdict `go` at `:759`. The stop's exit code at `:756` isn't checked.
- **Scenario:**
  1. `stop --no-wait` succeeds.
  2. The next `status system_setup` prints nothing (initctl error, transient D-Bus failure, anything unexpected).
  3. `early_undo` restores the counter, unmounts and removes the lock, then exits. The hook has already seen `go` and released.
  4. `system_setup` goes to stop/waiting. No stock UI, no Code Kindling, no volumd, no network, just the splash.
- **Reproduced** in a sandbox (copy of the stubs; `status` fails once after the stop):
  - calls: `status system_setup`, `stop --no-wait system_setup`, `status system_setup`, then nothing else (no `start`, no `chroot`, no `reboot`);
  - final state: gate `stop/starting` (→ `stop/waiting`), verdict `go`, `boot.attempts` 2 → **1**, lock **removed**;
  - log: `early: system_setup did not stop (status: none); undoing (boot.attempts back to 1)`.
- **Why it matters:**
  - Recovery is a hard reset (hold power 20 s).
  - Because the counter was restored, the 3-strike guard does **not** advance. If the failure repeats every boot, the only way out is the USB escape, which depends on Q5.
  - Likelihood is low: upstart handles the "instance gone mid-status" race for dbus 1.2. But any initctl hiccup triggers it, and the fix is trivial.
- **Fix:**
  - Check `stop`'s exit code. Non-zero means the stop wasn't applied: write verdict `stock`, then `early_undo`.
  - After a successful stop, only `*start/*` (goal back to start) justifies `early_undo`.
  - Treat empty or unknown output as "unknown": keep polling until `EARLY_SETTLE`.
  - Still unknown at the end: either carry on (the stop was accepted, so the most likely state is stop/starting → stop/waiting), or run the post-stop `bail` path (`start --no-wait system_setup`, plus the existing `reboot -f` fallback with the counter **kept**).
  - Never exit after a successful stop without either running Code Kindling or restarting `system_setup`.
  - Add a host test: a `status` stub that fails after the stop.

#### S2. "Claim, then check, then stop" depends on timing. The gate can be released between the `status` check and the `stop`, and the handoff then stops an already-running `system_setup` and carries on as if the UI stack had been held off.

- **Where:**
  - `scripts/emergency.sh:742-756`: claim `mkdir early.decided` → `write_attempts` (`:747`, which includes a FAT `sync` at `:277`) → `log` → `hostname` → `status` (`:750`) → `stop` (`:756`);
  - phase 1's deadlines at `:636-649` (25 s, counted in loop iterations) and `:652-658` (late wait of `EARLY_SETTLE` = 10 s);
  - the hook's 45 s SIGKILL (`kindling-early.conf:39`).
  - Spec `:279-283` states "system_setup cannot be released between the check and the stop". That isn't guaranteed.
- **Scenario.** A slow handoff (journal replay, big e2fsck, slow FAT `sync`) claims near phase 1's 25 s deadline. Phase 1 then waits only 10 more seconds. If `write_attempts`/`sync` plus `log` take longer, phase 1 gives up ("late verdict ''"). Phase 1 can also be SIGKILLed at 45 s: the precheck plus iteration-counted loops (`usleep` fork overhead under load on a single core) eat into the 10 s of slack. Then:
  1. `system_setup` runs its pre-start and reaches RUNNING; `started system_setup` starts `devcap` and `system_setup_after_shpm`.
  2. The handoff's `stop` (its `status` said `start/starting` a moment earlier) moves it RUNNING → STOPPING → WAITING.
  3. The loop sees `stop/waiting` and proceeds: verdict `go`, binds, runit stages.
- **Reproduced** in a sandbox: the `status` stub releases the gate right after answering `start/starting`. The handoff issued the stop against `start/running`, logged `Amazon UI stack held off` and ran `/etc/runit/1` and `/etc/runit/2`.
- **Effect on the device:**
  - devcap-daemon and system_setup_after_shpm keep running.
  - `stopping system_setup` stops dbus if it had started, but `devcap_ready` can start dbus again. Then lipcd, demd and lab126 come up (powerd, volumd, wifid, ...), then x and framework, all while Code Kindling runs: two stacks fighting over the EPDC, touch and wlan0.
  - If Code Kindling then bails, `start --no-wait system_setup` doesn't recreate dbus (devcap is already running, `devcap_ready` isn't re-emitted), so there is no UI.
  - Recovery: hard reset (the counter was incremented, so the guard works).
- **Fix (preferred): let the process that holds the gate issue the stop.** While phase 1 runs inside the task, `system_setup` is held by construction.
  1. Handoff: claim → write counter → write `ready`.
  2. Phase 1 sees `ready` → `stop --no-wait system_setup` → checks for `stop/starting` → writes `stopped` → exits.
  3. Handoff waits for `stop/waiting` and continues.
  4. If phase 1 times out first, it claims stock as today.

  §10 Test E rehearses exactly this pattern on the device.
- **Fix (minimum):**
  - Write the counter **before** the claim (undo it if the claim is lost), so nothing slow sits between claim and stop.
  - After the stop, check that `status devcap` and `status system_setup_after_shpm` are `stop/waiting`. If not, the stack started: don't run Code Kindling; take the post-stop `bail` path, then `reboot -f` (the counter guards).
  - Use deadlines from `/proc/uptime` instead of iteration counts, and keep `EARLY_WAIT + EARLY_SETTLE + precheck` well under 45 s (for example 20 + 8).
  - Add a host test: a stub that releases the gate between `status` and `stop`.

### FUNCTIONAL

#### F1. After the hook gives up (timeout), the late handoff still does e2fsck, mounts the image read-write and runs pre-flight while stock (including volumd) boots. It only notices at the very end.

- **Where:** `scripts/emergency.sh:1013-1058` (recover/trial/apply `:1013-1015`, e2fsck `:1030`, `mount -t ext3 -o loop,rw` `:1032`, pre-flight `:1049-1058`). The claim is checked only at `early_take_gate` (`:1081` → `:742`). `tests/scripts/early-boot.sh:477` even asserts that the late handoff mounts.
- **Scenario:**
  - The hook times out (slow journal replay, large e2fsck).
  - Stock boots; volumd starts about 1–2 s after `system_setup`.
  - The user plugs in USB while the image is still loop-mounted read-write from `/mnt/base-us`. volumd tries to unmount and export p4: drive mode fails, or (worst case) two writers end up on the FAT.
  - Also, at the end `early_exit` → `early_splash_restore` (`:663-668`, `:686-701`) draws the Amazon splash over the stock UI that is starting (cosmetic).
- **Fix:**
  - In early mode, check `[ -d "$DECIDED" ] || [ -s "$VERDICT" ]` (the hook gave up) before `recover_image`/`trial_check`/`apply_update`, before `fsck_image` and before `mount`, and `exit 0` at once.
  - Skip `early_splash_restore` when the verdict was written by the hook.
  - Change the test at `:477` to assert `assert_not_called '^mount .*loop'`.

#### F2. Early mode ignores the stock "FAT could not be repaired" state.

- **Where:** `scripts/emergency.sh:876-919` (precheck) and `:987-991` (handoff re-check). Stock side: `/etc/upstart/userstore:240-252`.
- **Scenario:** stock `mntus --fsck mount` fails. On the next boot `userstore` mounts anyway and creates `/var/local/system/FSCK_FAIL_STARTUP`. Separately, a FAT panic makes udev's `notifyuspanic` touch `/var/local/USERSTORE_READONLY`; with no dbus in early mode, its lipc call always fails, so it always does.

  The bridge path runs after the stock framework has seen these flags. Early mode boots Code Kindling straight onto a FAT that dosfsck couldn't repair, and writes the counter, logs and the ext3 journal into a loop file on it.
- **Fix:** in early phase 1, stay on stock (with the lock, so the bridge doesn't switch) if any of these hold:
  - `/var/local/system/FSCK_FAIL_STARTUP` exists;
  - `/var/local/USERSTORE_READONLY` exists;
  - `/mnt/base-us` is mounted `ro` (`errors=remount-ro` triggered).

  Log why.

#### F3. The installer's fallback runs `initctl reload-configuration` on a running stock system.

- **Where:** `scripts/lib/early-boot.sh:72` (on the 2nd verify try).
- **Scenario:** in 0.6.6 this re-parses every job. Job classes without instances are replaced, and their partially matched `start on` trees reset (`job_class_consider`/`job_class_remove`). Idle stock jobs waiting on compound events may then not start until the next reboot.
- **Fix:** don't reload automatically. If the job isn't visible after about 5 s, report it ("inotify didn't pick it up") and let the user choose: reload, or reboot-test with the cable plugged in.

#### F4. The installer checks `timeout`'s syntax, not that it kills.

- **Where:** `scripts/lib/early-boot.sh:40` (`timeout -t 1 true`).
- **Fix:** add a fact that measures it:

  ```sh
  a=$(cut -d. -f1 /proc/uptime)
  /usr/bin/timeout -t 1 -s KILL /bin/sh -c 'sleep 5'
  rc=$?
  b=$(cut -d. -f1 /proc/uptime)
  ```

  Require `rc = 137` and `b - a <= 3`; otherwise refuse. This is the one mechanism that keeps the gate bounded (R1).

### MINOR

#### M1. Installer and uninstaller cleanup doesn't run when the ssh session drops, so p1 can stay read-write, and the host may then claim nothing was installed.

- **Where:**
  - `scripts/lib/early-boot.sh:22-31` (prelude), `:88` (`trap ... EXIT` in the remove script);
  - `scripts/install-early-boot.sh:128-137` (`trap ... EXIT` at `:130`), `:144-148` (message at `:147`).
- **Scenario:**
  - The remote script's success path prints its only output at the end (`echo 'OK installed'`). If the connection dropped earlier, that echo gets SIGPIPE and the shell dies.
  - busybox ash doesn't run the EXIT trap on death by an untrapped signal, so `back_ro` never runs: `/` stays read-write until reboot. The same applies to HUP.
  - On the host, `INSTALL_OUT` lacks `OK installed`, so it prints `install failed; p1 has no kindling-early.conf`. That can be false: the file may already be in place.
  - With `barrier=0,data=writeback` on p1, a hard reset (hold power 20 s) while read-write is the only realistic way to damage p1 metadata. The stock does the same thing during its own `mntroot rw` windows, so the probability is low.
- **Fix:**
  - In every remote script: `trap 'exit 1' HUP INT TERM PIPE` next to the EXIT trap (ash runs the EXIT trap on `exit` from a signal handler).
  - Optionally redirect the remote output to `/tmp/kindling-early.install.out` and `cat` it at the end.
  - On the host, if `OK installed`/`OK removed` is missing: say "state unknown; re-run install (idempotent) or uninstall".
  - Whenever `/` may be read-write: tell the user to run `mntroot ro` or a clean `reboot`, and not to hold power.

#### M2. The hook and phase 1 read and write p4 through FUSE (`/mnt/us`).

- **Where:**
  - `kindling-early.conf:39` (`[ -f /mnt/us/emergency.sh ] && grep ... && exec /bin/sh /mnt/us/emergency.sh`);
  - `scripts/emergency.sh:203` (`KDIR="$US/kindling"`), `:227-238` (`log` via FUSE in phase 1);
  - the handoff switches to `/mnt/base-us` at `:1004-1010` but keeps stdout/stderr on the FUSE file opened by phase 1 (`:950`).
- **Scenarios:**
  - **(a) Uninterruptible wait.** On Linux 3.0 FUSE, once fsp has *read* a request, the caller waits in `wait_event()`, uninterruptibly. SIGKILL from `timeout` takes effect only when fsp answers. So "a FUSE wait can be killed by SIGKILL" (spec `:233`) isn't always true. Low likelihood: fsp is a trivial passthrough, and stock's own `find /mnt/us/. -name '*.tmp' -exec rm` runs before the gate. But it's the one way to defeat the 45 s bound (R1).
  - **(b) Mixed-up log lines.** Phase 1 appends to `boot.log` through FUSE while the handoff appends to the same file directly on vfat. FUSE's cached size can make appends overwrite or interleave. FAT metadata stays consistent (one vfat driver), but the log is unreliable exactly when it matters.
- **Fix:** use `/mnt/base-us` in the `.conf` (`[ -f /mnt/base-us/emergency.sh ] && grep -q -x ... /mnt/base-us/emergency.sh && exec /bin/sh /mnt/base-us/emergency.sh --early`). In early phase 1 set `US=$BASEUS` (KDIR, LOG, FLAG, ...) when `/mnt/base-us` is mounted. Keep the bridge path as is.

#### M3. Design doc inaccuracies to correct

- Spec `:233`: FUSE + SIGKILL (see M2).
- Spec `:279-283`: "cannot be released between the check and the stop" (see S2).
- Spec `:241` "Worst-case delay to stock: 45 s": true for the gate only. The bail-after-stop path is bounded by how long runit stage 1 takes (`:1135` has no timeout; a hung stage 1 means a hard reset, and the counter guards, as in the bridge path).
- Spec `:442`: the diags route needs a shell (see R1).
- Spec `:174-181`: mention that `stopping system_setup` and `stopped system_setup` **are** emitted. Harmless: only `dbus.conf` reacts, and dbus isn't running.
- Q12 can be marked answered: nothing reads `system.restarts`. Q4: `DEVICE-FACTS` already confirms the `JOB goal/state` format.

#### M4. `write_attempts` isn't atomic (existed before this branch)

- **Where:** `scripts/emergency.sh:275-279` (`echo "$1" >"$ATTEMPTS"`).
- **Scenario:** a power loss mid-write leaves an empty file. `read_attempts` (`:266-273`) reads it as 0, silently resetting the 3-strike guard. `early_undo` (`:725-730`) adds one more write per early boot.
- **Fix:** write `$ATTEMPTS.tmp`, `sync`, then `mv -f` it into place.

#### M5. Things that are fine but worth knowing

- The busybox `timeout` watcher could, in theory, kill a reused PID. It checks every second; PIDs at about 15 s after boot are far from `pid_max`. Ignore.
- `KINDLING_EARLY_SPLASH=1` is passed whenever `eips` was *started* (`:680`), even if it failed to draw. Then the Amazon splash stays until the launcher draws (cosmetic).
- Bridge-path changes in `emergency.sh` are minimal and correct: the lock now contains `bridge`/`early`; `$_mode` is empty, so there's no extra argument; logs gain `up=`. No regression found; the bridge suite passes.

---

## 4. Failure modes walked through (item 3)

| Case | What actually happens (code / source) | Outcome | Recovery without soldering |
|---|---|---|---|
| `emergency.sh` missing | `[ -f ]` false in ms | stock; the bridge does nothing | — |
| Old or foreign `emergency.sh` (no exact `KINDLING_EARLY_API=1` line) | `grep -q -x` fails; never run with `--early` | stock; the bridge runs it as today | — |
| Syntax error / non-zero exit | sh exits ≠0 → `\|\| true` → `exit 0` (`.conf:39-40`) | stock | fix it over USB drive mode |
| Phase 1 hangs | SIGKILL to the phase-1 PID at 45 s → the hook ends → gate released | stock ≤45 s late | rename `emergency.sh` over USB. **Exception: D-state (M2/R1)** |
| p4 not mounted / no kindling dir | no file / `[ -d $KDIR ] \|\| exit 0` (`:878`) | stock | — |
| No `boot.flag` | `:882-885` | stock (no lock; the bridge does the same) | — |
| `boot.attempts ≥ 3` | flag → `boot.flag.disabled` (`:893-903`) | stock | rename it back |
| Image corrupt (loop, e2fsck ≥4, mount, runit missing, pre-flight) | `bail` before the stop → unmount, roll back a fresh update, verdict `stock` | stock a few seconds late; lock `early` → no bridge retry | deploy a good image |
| USB/charger at boot | `usb_escape` (`:910`) runs **before** the lock, spawn, counter or stop; lock `early: stayed on stock` | stock with volumd → **USB drive mode works** | depends on Q5 (charger `online` = 1 at about 12 s); fallback: 3 failed boots |
| OTA pending/running | `:915-918`, again at `:990`, `:1075` | stock, lock written | let it finish |
| Hook timeout (slow handoff) | phase 1 claims stock at 25 s | stock this boot; the late handoff loses the claim | self-heals next boot; see F1 for the risky window |
| `system_setup` not held (pre-stop check) | `early_undo` (`:753`) → counter restored, lock dropped | stock; the bridge switches at `framework_ready` | — |
| Stop applied but `status` unknown | **`early_undo` after the stop (S1)** | **no UI this boot; counter restored** | hard reset; USB escape |
| Gate released before the stop | **stop hits a RUNNING job (S2)** | half-started stock next to Code Kindling, or no UI after a bail | hard reset; the counter guards |
| Failure after the stop (bind, stage 1 exits ≠0) | `bail` early branch (`:804-823`): kill chroot processes, unmount, restore hostname, `start --no-wait system_setup` → new instance → hook re-runs → lock → returns → pre-start → stock | stock resumes; counter kept → next boot rolls back an update trial | — |
| …and `system_setup` doesn't come back | `reboot -f` unless an OTA runs (`:815-821`) | reboot; the counter guards loops | — |
| Stage 1 **hangs** after the stop | `in_root /etc/runit/1` has no timeout (`:1135`) | no UI | hard reset; counter (same as bridge) |
| Supervisor killed after the stop | Code Kindling keeps running orphaned, or nothing | — | hard reset; counter |
| Power loss: install/uninstall | cp `.tmp` + `sync` + `mv` + `sync`; correct even with `data=writeback`. A partial `.tmp` is ignored by upstart | p1 has either no file, the old file or the new complete file. `/` read-write is lost at reboot (kernel mounts `ro`) | re-run install or uninstall |
| Power loss: before the stop | counter maybe +1 (conservative) | — | — |
| Power loss: after the stop | counter already +1 | guard works | — |
| Power loss: inside `write_attempts` | M4 | guard may reset | — |
| Bridge in the same boot | lock semantics checked: `go` means no `framework_ready`; stock outcomes keep the lock (no switch), except `early_undo` (bridge switches) | no double switch. Lost fallback only by design (hook timeout / broken image → retry next boot) | — |

---

## 5. Install and uninstall on p1 (item 4)

- **`mntroot rw|ro`** is the stock tool. It decides from `/etc/mtab` (→ `/proc/mounts`; `awk '/\/dev\/root/{print $4}' | grep ro`). The p1 option string has no other `ro` substring (`noatime,nodiratime,barrier=0,data=writeback`), so it decides correctly. The installer double-checks with `grep '^/dev/root / ext3 rw[, ]' /proc/mounts` and refuses if it didn't turn read-write. It refuses if `/` is already read-write (someone else is working on p1).
- **Write sequence** (`install-early-boot.sh:122-137`): md5 of the upload, cp to `kindling-early.conf.tmp`, chmod, `sync`, md5, `mv` (atomic rename on ext3), `sync`, md5. Correct for `data=writeback`: the data is synced before the rename's metadata. The md5 after `mv` reads the page cache, which is fine.
- **Remount `ro` fails:** `back_ro` tries `mntroot ro`, then `mount -o remount,ro /`, and prints `ERR / is still read-write`. The host re-checks and warns. OK, but see M1 for the advice to give.
- **ssh drop:** M1.
- **`.tmp` leftovers:** ignored by upstart (`conf_dir_filter`); `uninstall-early-boot.sh` removes them.
- **inotify:** upstart 0.6.6 watches `/etc/upstart` with libnih (`nih_watch_new(..., create/modify/delete handlers)`). The `mv` is a create/move-to event for `kindling-early.conf`, and the job is parsed at once. Nothing triggers it until the next `starting system_setup`, i.e. the next boot. The libnih source wasn't checked, so treat Q10 as verified by the installer's `status kindling-early` check and by §10 R0. Fallback: see F3.
- **Unparsable `.conf`:** logged and skipped (see §2). The installer then removes it.
- **Uninstall:** `rm` + `sync` + `mntroot ro`, with the same trap gap (M1). Upstart's delete handler removes the class (`status: Unknown job: kindling-early`).
- **The removal command from Code Kindling** (`chroot /proc/1/root ... mntroot rw; rm; mntroot ro`) works: `/proc/1/root/proc` is the stock `/proc` mount, so `/etc/mtab` resolves.

---

## 6. USB drive mode with the hook installed (item 5)

- "Plug USB, hold power 20 s, delete `boot.flag`" works **if** all three hold:
  - **(a)** the hook releases the gate (≤45 s; R1/M2);
  - **(b)** phase 1 reaches `usb_escape` (it does: only cheap checks come first, and nothing irreversible does: no lock, spawn, counter or stop);
  - **(c)** `max77696-charger/online` (or `-uic`) reads `1` at about 12 s (Q5; the charger driver loads at 0.43 s in dmesg, which is encouraging).
- The handoff re-checks USB at `:989` and `:1074`, before the point of no return.
- **A fallback that doesn't need USB:** power on, wait about 20 s (the counter is incremented at about 14 s), hold power 20 s before touching the screen; repeat 3 times. The 4th boot is stock with `boot.flag.disabled`. S1 is the one path that breaks this fallback (it restores the counter): another reason to fix S1.
- If the gate is never released (R1), USB drive mode can't be reached: volumd starts below the gate.

---

## 7. Interaction with the existing safety machinery (item 6)

- **3-strike counter:** incremented in `early_take_gate` before the stop (`:747`). Move it before the claim (S2). `early_undo` restores it; that's correct only when stock is really booting (S1). "Boot good" clearing is unchanged.
- **`update.trial` rollback:** same functions as the bridge (`recover_image`/`trial_check`/`apply_update`/`rollback_update`). Bail after the stop keeps the counter, so the next boot rolls back (as staged step 5 expects). `early_undo` with a fresh update: the counter is removed, the trial stays, and the bridge then boots the new image as a trial. Consistent.
- **e2fsck / pre-flight:** unchanged and run before the stop. Under the hook they are bounded only by `EARLY_WAIT`; the handoff itself isn't bounded (F1).
- **Logs:** written to p4 *after* stock's FAT fsck/mount (`filesystems_userstore` pre-start precedes the gate). Dual-path logging: M2.
- **FAT state:** stock decides whether to fsck from `/var/local/system/vfat_bootup` / `vfat_shutdown` / `vfat_fsck`, not from a FAT dirty bit. Code Kindling reboots skip `userstore stop`, so `vfat_bootup` stays and every following boot runs `mntus --fsck mount`. That already happens on the bridge path; this branch doesn't change it. In early "go" boots volumd never runs, so nothing exports p4 while Code Kindling uses it. In stock outcomes volumd starts after the gate (F1 is the overlapping window). FSCK-failure flags: F2.
- **Q12 (`system.restarts`):** harmless, as described in §2.

---

## 8. Tests (item 7)

**Ran** (with `TMPDIR` in `/tmp/claude-1000/...`):

- `sh tests/scripts/run.sh`: the runner auto-selects `busybox sh` (host busybox 1.38) as `TEST_SH`.
- `busybox sh tests/scripts/run.sh`.
- `TEST_SH=dash sh tests/scripts/run.sh`.

All three: **414 passed, 0 failed** (bridge and host scripts) and **383 passed, 0 failed** (early boot). `git status` stays clean.

**What the stubs model:** upstart is a state file. `stubs/status:28-37` flips `start/starting → start/running` and `stop/starting → stop/waiting` the moment `early.verdict` is non-empty; `stubs/stop` and `stubs/start` edit it. That **assumes** the upstart semantics (now confirmed from source, §2). It does **not** model the blocking itself, the `stopping`/`stopped` events, or timing.

**Gaps:**

1. Most early tests run with `KINDLING_DETACH=0` (`tests/scripts/harness.sh:77`). The whole handoff, including stages 1–3 and `finish`, runs **before** phase 1 reaches `early_wait_verdict`. Only `t_early_concurrent` exercises a real concurrent handoff.
2. Not tested:
   - `status` failing after the stop (S1);
   - the gate released between `status` and `stop` (S2);
   - phase 1 SIGKILLed during the late wait;
   - the `*stop/*`-after-`EARLY_SETTLE` branch (`:771-774`);
   - the stop's exit code.
3. `t_early_hook_timeout` (`tests/scripts/early-boot.sh:459-485`, assert at `:477`) codifies the late handoff mounting the image after the hook gave up (F1).
4. The bail → `start --no-wait system_setup` → hook re-run is simulated by calling `run_script --early` again by hand (`:434-439`). It is not driven by the stub.
5. The hook body runs under the host shell with a stub `timeout` (`stubs/timeout`) whose `-t` syntax was written to match busybox 1.28. The real `timeout`/`grep -x` on busybox 1.28 is never exercised (the host can't run ARM). On-device checks in §9 cover this.
6. Install/uninstall tests run the remote scripts with the host `sh` (dash or bash), not busybox 1.28 ash. ssh drop, SIGPIPE and HUP aren't covered (M1). `mntroot` is stubbed by flipping a fake mounts file.
7. `upstart-check.sh` is static. It accepts all 97 stock jobs (run under `sh`; under zsh its IFS splitting fails spuriously).

---

## 9. On-device pre-checks (stock SSH over USBNetwork; nothing is installed)

Run them all in one stock SSH session. Any deviation from the expected output means **stop and review** before installing.

```sh
# C0. The ssh shell's PATH lacks the sbin dirs.
export PATH="$PATH:/usr/sbin:/sbin"
```

**C1. Upstart version and initctl** (Q1–Q4 baseline):

```sh
initctl version
# expect: a line containing "upstart 0.6.6"   (e.g. "init (upstart 0.6.6)")
initctl list | grep -E '^(system_setup|devcap|dbus|ota-update|kindling-early) '
# expect: "system_setup start/running", "devcap start/running, process N",
#         "dbus start/running, process N", "ota-update stop/waiting"; NO kindling-early line
status system_setup;  status ota-update;  status kindling-early
# expect: "system_setup start/running" / "ota-update stop/waiting" /
#         "status: Unknown job: kindling-early" (on stderr)
```

`initctl show-config` doesn't exist in 0.6.6; use the file checks in C2.

**C2. The upstart graph matches the dumped one:**

```sh
md5sum /sbin/init.exe /sbin/initctl /bin/busybox /usr/sbin/mntroot /usr/bin/setsid
# expect: 2c4798a64e9f96f80934044e52ea0e44  /sbin/init.exe
#         5e859ed707d7bd8a744a7808c57e4da8  /sbin/initctl
#         af20be8ac62b588d811439f742b00333  /bin/busybox
#         7f4ff2e90ca5f55786c1993f8a12f2ba  /usr/sbin/mntroot
#         1a30382d7a5e68ba60ba942088d3d2ce  /usr/bin/setsid
cd /etc/upstart && md5sum system_setup.conf devcap.conf dbus.conf system_setup_after_shpm.conf system_monitor.conf filesystems_userstore.conf userstore; cd /
# expect: 92017ae6d01c6ba2eea07bedf237d8d5  system_setup.conf
#         5787bb228cb700d7196c4341f0b7d919  devcap.conf
#         43c7cfb77444ca129e6392896c721859  dbus.conf
#         14fccb44f2921b2c37641f18755cd702  system_setup_after_shpm.conf
#         f48f9eeb0fc3de012e600df88e7b6e33  system_monitor.conf
#         757dd3d83a2293024430a1ba88b5c90e  filesystems_userstore.conf
#         7c4f47a6cebb55ea3a10313432408ce0  userstore
ls /etc/upstart/*.conf | wc -l
# expect: 97   (as in the dump; includes the jailbreak's bridge.conf)
grep -l system_setup /etc/upstart/*.conf
# expect exactly: dbus.conf devcap.conf lab126.conf modules.conf system_setup_after_shpm.conf
grep -E '^\s*start on.*\bstarting\b' /etc/upstart/*.conf; echo rc=$?
# expect: rc=1 (no stock job starts on a "starting" event)
grep -n 'system_setup' /etc/upstart/system_monitor.conf; echo rc=$?
# expect: rc=1 (system_monitor does not watch system_setup)
readlink /etc/init /etc/mtab
# expect: /etc/upstart  and  /proc/mounts
```

If the md5s differ, the firmware or jailbreak changed since the dump: redo §2's analysis on the new files.

**C3. Root filesystem state and space:**

```sh
grep ' / ' /proc/mounts
# expect: "rootfs / rootfs rw 0 0" and "/dev/root / ext3 ro,noatime,nodiratime,barrier=0,data=writeback 0 0"
cat /proc/cmdline
# expect: contains " ro "
df -k / | tail -n 1
# expect: Available column >= 16
ls -l /etc/upstart/kindling-early.conf* 2>&1
# expect: No such file or directory
```

**C4. p4 mounts and the FAT state** (F2):

```sh
grep -E ' /mnt/(us|base-us) ' /proc/mounts
# expect: "fsp /mnt/us fuse.fsp rw,..." and "/dev/loop/0 /mnt/base-us vfat rw,...,errors=remount-ro 0 0"
ls -l /var/local/system/vfat_* /var/local/system/FSCK_FAIL_STARTUP /var/local/USERSTORE_READONLY 2>&1
# expect: FSCK_FAIL_STARTUP and USERSTORE_READONLY "No such file"; vfat_bootup present is normal
```

**C5. No OTA pending:**

```sh
ls /mnt/us/update*.bin /mnt/base-us/update*.bin /var/local/UPDATE_PWBIN 2>&1
# expect: No such file (all three)
```

**C6. `timeout` really kills, and kills only the one PID** (R1, F4):

```sh
a=$(cut -d' ' -f1 /proc/uptime); /usr/bin/timeout -t 2 -s KILL /bin/sh -c 'sleep 10'; rc=$?; b=$(cut -d' ' -f1 /proc/uptime); echo "rc=$rc $a -> $b"
# expect: rc=137 and b - a ~= 2-3 s
a=$(cut -d' ' -f1 /proc/uptime); /usr/bin/timeout -t 2 -s KILL /bin/sh -c 'sleep 10; echo not-reached'; rc=$?; b=$(cut -d' ' -f1 /proc/uptime); echo "rc=$rc $a -> $b"
# expect: no "not-reached", rc=137, ~2-3 s (the shell is killed; its orphaned "sleep 10" child finishes on its own)
/usr/bin/timeout -t 1 true; echo rc=$?
# expect: rc=0
busybox | head -n 1
# expect: BusyBox v1.28.3 ...
ls -l /usr/bin/timeout /bin/usleep /usr/bin/setsid /sbin/start /sbin/stop /sbin/status
# expect: timeout and usleep -> busybox symlinks; setsid a regular file; start/stop/status -> initctl
usleep 0; echo rc=$?;  command -v eips
# expect: rc=0; a path for eips
```

**C7. `grep -x` behaves as the hook assumes:**

```sh
printf 'KINDLING_EARLY_API=1\n' >/tmp/m1; printf '  KINDLING_EARLY_API=1\n# KINDLING_EARLY_API=1\n' >/tmp/m2
grep -q -x KINDLING_EARLY_API=1 /tmp/m1; echo $?; grep -q -x KINDLING_EARLY_API=1 /tmp/m2; echo $?; rm -f /tmp/m1 /tmp/m2
# expect: 0 then 1
```

**C8. Boot timing on this unit and baselines** (Q9, Q12):

```sh
cat /tmp/milestones
# expect: contains fs50 ... sys99 ... (system_setup's pre-start ran)
grep -iE 'system_setup|sys99|bridge' /var/log/messages | head
# shows when system_setup started on this unit
dmesg | grep 'undefined instruction' | head -n 5
# first stock daemons; devcap-daemon ~12.7 s on the dump = the gate time
ls -l /var/local/upstart/
# Q12 baseline: note contents; system.restarts normally absent
```

**C9. USB escape node** (Q5 baseline; the ~12 s timing itself needs staged step 6):

```sh
cat /sys/class/power_supply/max77696-charger/online /sys/class/power_supply/max77696-uic/online 2>&1
# expect: at least one "1" with the cable in; both "0" unplugged
dmesg | grep -i 'Main Charger'
# expect: ~0.43 s (driver present long before the gate)
```

**C10. Splash drawing** (Q6, harmless; the home screen redraws on the next interaction):

```sh
eips -f -g /opt/amazon/low_level_screens/splash.png; echo rc=$?
# expect: stock splash upright, rc=0
```

**C11. Backups:** `scripts/backup-stock.sh` done and `stock-backup.img` copied off the device. Code Kindling works through the bridge path.

---

## 10. Runtime rehearsal of the gate (dummy jobs; no reboot)

**Purpose:** check on the real stock init exactly the mechanisms the hook depends on:

- Q1: a task on `starting X` holds X;
- Q2: `stop --no-wait` while held → stop/waiting, and the pre-start never runs;
- Q3: start again → the hook re-runs;
- Q4: `status` strings, including during the stop transition (S1);
- Q10: inotify picks up a renamed `.conf`; a `.tmp` is ignored;
- the 45 s-style timeout release (R1);
- the "hook stops the target itself" pattern recommended for S2.

**Why it's safe:**

- The two files are the only p1 change, made with the same rw→cp→ro sequence as the installer.
- `kgt-target` has **no `start on`**, so it only ever starts by hand. `kgt-hook` only starts when `kgt-target` starts.
- They do nothing at boot. Even if they were left behind, nothing triggers them.
- If anything misbehaves, only the dummy job is affected while stock runs normally.
- `/tmp` is tmpfs, cleared at reboot.

### R0. Create and load the dummy jobs (also checks Q10 and the `.tmp` claim)

```sh
export PATH="$PATH:/usr/sbin:/sbin"

cat >/tmp/kgt-target.conf <<'EOF'
description "Code Kindling gate rehearsal: target (manual start only)"
pre-start script
    echo "pre-start $(cut -d' ' -f1 /proc/uptime)" >> /tmp/kgt.log
end script
EOF

cat >/tmp/kgt-hook.conf <<'EOF'
description "Code Kindling gate rehearsal: hook (only when kgt-target starts)"
start on starting kgt-target
task
console none
script
    echo "hook $(cut -d' ' -f1 /proc/uptime)" >> /tmp/kgt.hook
    /usr/bin/timeout -t 20 -s KILL /bin/sh /tmp/kgt-wait.sh </dev/null >/dev/null 2>&1 || true
    exit 0
end script
EOF

cat >/tmp/kgt-wait.sh <<'EOF'
#!/bin/sh
# Waits for /tmp/kgt.go. /tmp/kgt.selfstop: stop the target from INSIDE the hook (S2 fix pattern).
while [ ! -e /tmp/kgt.go ]; do
    if [ -e /tmp/kgt.selfstop ]; then
        rm -f /tmp/kgt.selfstop
        /sbin/stop --no-wait kgt-target >>/tmp/kgt.hook 2>&1
        echo "selfstop rc=$?" >>/tmp/kgt.hook
        exit 0
    fi
    usleep 200000
done
exit 0
EOF

mntroot rw >/dev/null 2>&1
grep -q '^/dev/root / ext3 rw' /proc/mounts && echo ROOT-RW
cp /tmp/kgt-target.conf /etc/upstart/kgt-target.conf.tmp && cp /tmp/kgt-hook.conf /etc/upstart/kgt-hook.conf.tmp && sync
sleep 1; status kgt-target; status kgt-hook
# expect (the .tmp files are ignored): "status: Unknown job: kgt-target" / "status: Unknown job: kgt-hook"
mv -f /etc/upstart/kgt-target.conf.tmp /etc/upstart/kgt-target.conf && mv -f /etc/upstart/kgt-hook.conf.tmp /etc/upstart/kgt-hook.conf && sync
mntroot ro >/dev/null 2>&1; grep ' / ' /proc/mounts | grep /dev/root
# expect: "/dev/root / ext3 ro,..."   (if still rw: mntroot ro again; do NOT hard-reset while rw)
sleep 1; status kgt-target; status kgt-hook
# expect: "kgt-target stop/waiting" / "kgt-hook stop/waiting"   (Q10: loaded through inotify)
```

### Test A: hold and release (Q1)

```sh
rm -f /tmp/kgt.*
start --no-wait kgt-target; sleep 1
# start prints: "kgt-target start/starting"
status kgt-target;  status kgt-hook;  cat /tmp/kgt.log 2>&1
# expect: "kgt-target start/starting" / "kgt-hook start/running, process N" / "No such file" (pre-start held back)
touch /tmp/kgt.go; sleep 1
status kgt-target;  status kgt-hook;  cat /tmp/kgt.log
# expect: "kgt-target start/running" / "kgt-hook stop/waiting" / one "pre-start <uptime>" line
stop kgt-target
# expect: "kgt-target stop/waiting"
```

### Test B: stop while held (Q2, the core of the design)

```sh
rm -f /tmp/kgt.*
start --no-wait kgt-target; sleep 1
status kgt-target
# expect: "kgt-target start/starting"
stop --no-wait kgt-target
# prints: "kgt-target stop/starting"   (must return immediately: no deadlock)
status kgt-target
# expect: "kgt-target stop/starting"
touch /tmp/kgt.go; sleep 1
status kgt-target;  cat /tmp/kgt.log 2>&1
# expect: "kgt-target stop/waiting" / "No such file" (pre-start NEVER ran)
```

### Test C: restart after a held stop (Q3; mirrors `bail` → `start --no-wait system_setup`)

```sh
rm -f /tmp/kgt.go /tmp/kgt.hook /tmp/kgt.log
start --no-wait kgt-target; sleep 1
status kgt-target;  cat /tmp/kgt.hook
# expect: "kgt-target start/starting" / one "hook <uptime>" line (the hook ran again)
touch /tmp/kgt.go; sleep 1
status kgt-target;  cat /tmp/kgt.log
# expect: "kgt-target start/running" / one "pre-start" line
stop kgt-target
```

### Test D: timeout releases the gate (R1; 20 s here instead of 45 s)

```sh
rm -f /tmp/kgt.*
a=$(cut -d' ' -f1 /proc/uptime); start --no-wait kgt-target
sleep 10; status kgt-target
# expect: "kgt-target start/starting"
sleep 13; status kgt-target; b=$(cut -d' ' -f1 /proc/uptime); echo "$a -> $b"; cat /tmp/kgt.log
# expect: "kgt-target start/running" (released by the SIGKILL at ~20 s), one "pre-start" line
ps | grep '[k]gt-wait' ; echo rc=$?
# expect: rc=1 (waiter gone)
stop kgt-target
```

### Test E: the hook stops the target itself while holding it (the S2 fix pattern)

```sh
rm -f /tmp/kgt.*
start --no-wait kgt-target; sleep 1
status kgt-target
# expect: "kgt-target start/starting"
touch /tmp/kgt.selfstop; sleep 2
cat /tmp/kgt.hook
# expect: "hook <uptime>", "kgt-target stop/starting", "selfstop rc=0"
status kgt-target;  status kgt-hook;  cat /tmp/kgt.log 2>&1
# expect: "kgt-target stop/waiting" / "kgt-hook stop/waiting" / "No such file"
```

### Test F: `status` during the stop transition never prints nothing (S1 evidence)

```sh
rm -f /tmp/kgt.*
start --no-wait kgt-target; sleep 1; stop --no-wait kgt-target >/dev/null
( i=0; while [ $i -lt 150 ]; do s="$(status kgt-target 2>/dev/null)"; [ -n "$s" ] || s=EMPTY; echo "$s"; i=$((i+1)); done ) >/tmp/kgt.status &
usleep 300000; touch /tmp/kgt.go; wait
sort /tmp/kgt.status | uniq -c
# expect: only "kgt-target stop/starting" and "kgt-target stop/waiting" lines; no EMPTY
# (repeat 3-5 times; any EMPTY means S1 is likely in practice)
```

### Cleanup (always do it)

```sh
mntroot rw >/dev/null 2>&1
rm -f /etc/upstart/kgt-target.conf /etc/upstart/kgt-hook.conf /etc/upstart/kgt-target.conf.tmp /etc/upstart/kgt-hook.conf.tmp; sync
mntroot ro >/dev/null 2>&1; grep ' / ' /proc/mounts | grep /dev/root
# expect: ro
sleep 1; status kgt-target; status kgt-hook
# expect: "status: Unknown job: kgt-target" / "status: Unknown job: kgt-hook"
rm -f /tmp/kgt.* /tmp/kgt-wait.sh /tmp/kgt-target.conf /tmp/kgt-hook.conf
```

**Go / no-go:** install `kindling-early.conf` only if every expected line matched. Pay special attention to:

- B (`stop/starting` → `stop/waiting`, no pre-start);
- C (the hook re-runs);
- D (released at about 20 s);
- E (self-stop works, rc=0);
- F (no EMPTY).

Any hang or deviation means don't install. Investigate with stock fully up (nothing is at risk).

---

## 11. Recommended order

1. **M1:** add signal traps and an honest "state unknown" message to the install and uninstall remote scripts. Add F4 (measure the kill) and make F3 opt-in.
2. **On device:** §9 C0–C11, then the §10 rehearsal (R0, A–F, cleanup).
3. **Staged test steps 0–3** as in the spec. Step 1 is the first reboot with the hook, with `emergency.sh` absent; keep the cable at hand.
4. **Before step 4:** fix S1 (stop's exit code; never `early_undo` on unknown after a successful stop), and S2 (ideally the phase-1 self-stop pattern validated by §10 Test E; at least counter before claim, the devcap and system_setup_after_shpm check after the stop, and uptime deadlines). Add the missing host tests (§8 gaps 2–3).
5. **Then:** F1 (abort the late handoff early), F2 (FSCK flags), M2 (use `/mnt/base-us` in the hook and phase 1), M3 (doc corrections), M4 (atomic counter).

---

## Appendix: reproductions and artifacts

- **Sandbox experiments** (copies of `tests/scripts/stubs` with a modified `status`/`stop`; `emergency.sh --early` run under host `busybox sh` with the same `KINDLING_*` environment as `harness.sh`):
  - `/tmp/claude-1000/tmp.9WmQMidqj0/exp1`: S1 (status fails after the stop).
  - `/tmp/claude-1000/tmp.9WmQMidqj0/exp2`: S2 (gate released between status and stop).
- **Stock image extracts:** `/tmp/claude-1000/tmp.9WmQMidqj0/{imgetc,bin,rd}`.
- **Upstream sources:**
  - upstart 0.6.6: `/tmp/claude-1000/tmp.2LGagZtKwU/upstart-0.6.6`. Key files: `init/job.c` (`job_change_goal`, `job_change_state`, `job_next_state`, `job_finished`, `job_start`/`job_stop`), `init/event.c` (`event_poll`, `event_pending_handle_jobs`, `event_finished`), `init/conf.c` (`conf_dir_filter`, `conf_reload_path`), `init/job_class.c` (`job_class_stop`), `init/job_process.c`, `init/system.c`, `util/initctl.c` (`job_status`, `start_action`, `stop_action`, `status_action`).
  - busybox 1.28.3: `/tmp/claude-1000/tmp.SYCM468V4w/busybox-1.28.3/coreutils/timeout.c`.
