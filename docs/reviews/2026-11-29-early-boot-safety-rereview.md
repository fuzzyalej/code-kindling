# Early boot hook: follow-up re-review (`wk/early` @ `1d936bc`)

- **Reviewed:** worktree `/home/fuzzyalej/Code/code-kindling-wt/early`, `git diff 12c5755 1d936bc`. `c23c53a` is a merge of unrelated main changes (KOReader stand-in, `assets/splash.txt`); I only looked at it where it touches the early-boot files.
- **Date:** 2026-11-29.
- **Same rules as before:** read-only. Nothing in any repo or worktree was changed, the Kindle was not contacted, and temp files are under `/tmp/claude-1000/tmp.kgIJxlUXMn`.
- **Previous report:** `/home/fuzzyalej/Code/code-kindling-wt/early-review-report.md` (finding IDs R1, S1, S2, F1–F4, M1–M5 refer to it).

**New ground truth this time:** `device-dump/stock-backup-p1-2026-11-29.img`, a p1 backup taken today (17:01), i.e. the device as it is now. Compared with the 2021 dump the first review used, it differs in exactly one relevant way: **NiLuJe's USBNetwork is installed**. That adds `/etc/upstart/usbnet.conf` and `/etc/upstart/usbnet-preinit.conf` (99 `*.conf` instead of 97). All other `--check-only` C2 md5s match. See N2.

---

## 1. Verdict

**(a) OK to run `install-early-boot.sh --check-only` and `scripts/rehearse-early-gate.sh` on the device now.**

- `--check-only` is strictly read-only.
- The rehearsal is safe:
  - the dummy jobs are isolated (verified against every stock job on the current p1);
  - p1 goes back to read-only and the dummy files are removed on every path except SIGKILL or power loss of the device script, and even then the leftovers are inert at boot;
  - nothing real is stopped or started.
- **Expect two false FAILs in `--check-only` C2** on this device, both caused by USBNetwork (N2): "stock *.conf files: expected 97, got 99" and "stock jobs that 'start on starting': expected '', got ' usbnet-preinit.conf'". They don't mean the gate analysis is wrong. They are actually good news: `usbnet-preinit.conf` (`start on starting volumd`) has used the blocking-`starting` mechanism on this exact init at every boot. C11 also FAILs if `stock-backup.img` isn't on the device.

**(b) OK to proceed to the staged install, with these conditions:**

1. **Before step 1 (or accept consciously):** make C2 aware of USBNetwork's two jobs (N2). Otherwise the plan's "every line PASS" can't be met and the safeguard turns into noise.
2. **Before steps 3 and 5:** fix the staged plan so each pass/fail is observable (N3):
   - say "cable **unplugged** at boot" for steps 3 and 5; otherwise the USB escape fires and the step tests nothing;
   - step 5's expected line is the e2fsck failure (rc 8), not "loop mount … failed".
3. **Recommended before step 7** (the first boot that really stops `system_setup`): fix N1. Bound phase 1's own `initctl` calls with `timeout`. Don't put the counter back, and re-check, when phase 1 died after "ready" without answering.

   N1 needs upstart/initctl to stall about 20 s at the exact moment phase 1 stops the gate, so it's very unlikely. If it happens, the outcome is one boot with no UI (hard reset), and the counter doesn't advance for that boot.

Steps 3–6 never reach the stop, so N1 can't occur there.

**All previous findings are fixed in the code, not just tested** (§2). The request/answer handshake can't deadlock, leaks nothing that matters, and can hold `system_setup` only while phase 1 lives (≤ about 24 s normally, 45 s hard bound). Every path after a stop ends in Code Kindling running, stock resumed, or `reboot -f`. There are two exceptions: the handoff process being killed after "ready" (inherent; the counter is kept) and N1.

---

## 2. Status of the previous findings (checked in the code)

| ID | Claimed fix | Verified | Notes |
|---|---|---|---|
| **R1** (gate has no recovery if never released) | rehearsal script, `--check-only`, measured kill, no FUSE in the gate, honest docs | **Yes** | `rehearse-early-gate.sh` rehearses hold (A), stop-while-held (B), restart (C), timeout release (D), self-stop from inside the holder (E) and status during the transition (F) on the real init. `--check-only` covers C1–C11. Design §"Manual recovery" now states that a never-released gate needs serial. Residual: still unverified on the device until the rehearsal runs (that's its job). |
| **S1** (empty `status` after the stop → neither OS, counter restored) | settled state decides; counter back only on goal start; unknown → `start --no-wait` (rc 0 trusted) or `reboot -f` | **Yes** | `emergency.sh:1041-1066` (`early_take_gate`), `:881-906` (`early_gate_settle` polls up to `EARLY_SETTLE` and returns the last *non-empty* status), `:1092-1131` (early `bail`: resume or reboot, counter kept). `early_undo` (`:991-1009`) is called only on `*start/*`, or on unknown status when phase 1 answered `released …` (it never stopped). A transient empty status no longer changes anything. Tests: `t_early_s1_status_after_stop` (transient, persistent, persistent + start fails). |
| **S2** (gate released between the check and the stop) | phase 1, the gate holder, stops `system_setup` itself | **Yes** | `early_hold_gate` (`:753-776`) / `early_stop_gate` (`:782-819`): status check and `stop --no-wait` run in the process whose life *is* the hold. Upstart can't release the gate while that PID lives: the hook's shell waits for it, and the task ends only when the shell exits. The counter is written before "ready" (`:1032-1035`). After the stop, `early_stack_started` (`:910-918`) checks devcap / system_setup_after_shpm → `reboot -f` (`:1050-1054`). Residual corner: N1. |
| **F1** (late handoff keeps working while stock boots) | `early_check_hook` before splash, image checks, e2fsck, mount, point of no return | **Yes** | `:1327`, `:1343`, `:1361`, `:1364`, `:1029`. No stock-splash redraw when the hook gave up (`EARLY_NO_RESTORE`). Residual (INFO): a check can't interrupt an e2fsck or journal-replaying mount that is already running, so a smaller window remains. |
| **F2** (FAT failure state ignored) | `userstore_suspect` in phase 1, handoff and last look | **Yes** | `:358-372`, `:1229-1233`, `:1323`, `:1409`. The flags are also used by stock `volumd` (confirmed in its strings). Side effect: until stock or the user removes the flag, early mode **and** the bridge stay on stock (lock written). Documented in RECOVERY.md row "user partition suspect". In early "go" boots (no dbus), udev's `notifyuspanic` always creates `/var/local/USERSTORE_READONLY` on a FAT panic, so after such a panic Code Kindling stays off until the flag is removed by hand. Conservative and documented; acceptable. |
| **F3** (automatic `reload-configuration`) | opt-in `--reload` | **Yes** | `lib/early-boot.sh:145-174`; `install-early-boot.sh:36-39`, `:204-218`. |
| **F4** (only timeout syntax checked) | facts measure `timeout -t 1 -s KILL` | **Yes** | `lib/early-boot.sh:77-85`; installer refuses unless rc 137 within 3 s (`install-early-boot.sh:119-123`). `--check-only` C6 and rehearsal T0 measure it too. |
| **M1** (ssh drop leaves p1 read-write, wrong host message) | output to a device file, `trap 'exit 1' HUP INT TERM PIPE`, RW set before `mntroot rw`, host re-queries | **Yes** | `early_guard` (`lib/early-boot.sh:48-60`): `exec 3>&1 >"$OUT" 2>&1`. The EXIT trap runs `back_ro` **before** copying the output to fd 3, so a dead pipe can't stop the remount. Install `:160-201` (the `rm -f $TMP` in the trap runs while still read-write ✓), uninstall `lib:178-195` + `uninstall:48-69`, `early_requery` (`lib:127-137`). The rehearsal device side runs detached. |
| **M2** (FUSE in the gate) | `/mnt/base-us` everywhere in early mode | **Yes** | `.conf` v2 reads `/mnt/base-us/emergency.sh`. `early_use_base` (`:338-343`) is applied in `--early` and `--handoff --early`. Phase 1 touches only vfat, tmpfs, `/proc`, `/sys` and initctl. One harmless leftover: if `/mnt/base-us/kindling` doesn't exist, `US` stays `/mnt/us`, and the `[ -d "$KDIR" ]` stat goes through FUSE once (then exits). |
| **M3** (doc inaccuracies) | corrected | **Yes** | FUSE/SIGKILL, release window, 45 s scope, diags needing a shell, `stopping`/`stopped system_setup` emitted (design `:188-190`), Q4/Q12. New inaccuracy: N2 ("no stock job uses `start on starting`" is false on this device). |
| **M4** (`write_attempts` not atomic) | tmp + sync + mv | **Yes** | `:313-323`. |
| **M5** | stage 1 told "drawn" only if eips exited 0 | **Yes** | `:933-954`, `:1470-1472`. |
| (extra) stage-1 hang after the stop | `timeout -t 120 -s KILL` around stage 1 in early mode | **Yes** | `:1470-1485`. The busybox timeout kills the chroot→stage-1 shell PID; `bail` then kills the remaining chroot processes by root dir, unmounts and resumes stock. |

---

## 3. The new handshake: deadlock, leaks, held/stopped states, SIGKILL

### 3.1 Protocol (as implemented)

- **Phase 1** (`--early`, inside the hook task, so its life *is* the hold):
  1. `T0 = uptime`; precheck on `/mnt/base-us`.
  2. Lock "early"; copy itself to tmpfs.
  3. `rm early.request early.answer`; write `early.hook` = `PID T0`.
  4. Spawn the handoff (setsid).
  5. Poll `early.request` until `T0 + 20`:
     - `ready` → `early_stop_gate` (status must be `start/starting`, then `stop --no-wait`, then confirm `stop/*` within 3 s) → answer `stopped …` / `unconfirmed …` / `released not-held …` → exit;
     - `stock` → answer `released stock` → exit;
     - deadline → answer `released timeout` → exit.

  All writes are atomic (`tmp + mv`, tmpfs).
- **Handoff:**
  1. Checks, with `early_check_hook` (answer empty and `kill -0 PID`) before each slow step.
  2. Counter +1, write `ready`.
  3. Wait while phase 1 is alive and hasn't answered (≤ `HOOK_T0 + 50`).
  4. Wait for phase 1 to exit (same bound), then up to 10 s for the gate to settle.
  5. Decide:
     - goal start → `early_undo` (counter back; lock dropped only if a stop was tried or the gate wasn't held);
     - `stop/*` → stack check → Code Kindling or `reboot -f`;
     - unknown → undo if phase 1 never stopped, else `bail` (resume or reboot).

### 3.2 Can it deadlock?

**No.**

- Phase 1 waits only for a file, bounded by its uptime deadline, with an iteration cap as a backstop. After answering it exits at once, and it never waits for the handoff.
- The handoff waits only for phase 1's answer or death, bounded by `HOOK_T0 + HOOK_LIMIT + 5`, then for `EARLY_SETTLE`.
- No side ever waits for the other while the other waits for it.
- `stop` and `start` are `--no-wait`; upstart never blocks on our task.
- Phase 1's worst case is `T0 + 20` (request) + `EARLY_CONFIRM` 3 s + a few `initctl` calls ≈ 24 s, measured from the start of precheck. The 45 s SIGKILL is only a backstop.
- One unbounded spot: phase 1's own `status`/`stop` calls aren't wrapped in `timeout`, so a hung `initctl` would only be cut by the 45 s SIGKILL. That's the root of N1.

### 3.3 Leaks

- **Files:** only per-boot tmpfs files (`early.hook`, `early.request`, `early.answer`, `eips.rc`, an occasional `*.PID` temp if an `mv` failed). Stale ones from an earlier run in the same boot can't confuse a new run: precheck deletes request/answer and rewrites `early.hook` before spawning. A re-run of the hook after `bail`'s `start --no-wait system_setup` stops at the lock check, before touching them.
- **Processes:** the eips subshell, the governor subshell, the stage-1 `timeout` watcher (exits ≤1 s after stage 1), and, only if phase 1 is SIGKILLed mid-call, an orphaned `initctl` (N1). All bounded or harmless.

### 3.4 Can `system_setup` be left held?

Only while phase 1 lives: ≤ about 24 s by its own deadlines; 45 s hard via `timeout -s KILL`. D-state can no longer come from FUSE (M2). An eMMC hang would stop stock just as much.

### 3.5 Can it be left stopped with nothing running?

Every path after phase 1 may have stopped it:

| After the answer | Result |
|---|---|
| `stopped`, settled `stop/*`, no stack | Code Kindling. Bind or stage-1 failure (or stage 1 > 120 s) → `bail` → `start --no-wait system_setup` (hook re-runs, sees the lock) → stock. Not back within 10 s → `reboot -f` (no OTA possible at that point). Counter kept. |
| `stopped`/`unconfirmed`/`''`, settled `stop/*`, stack running | `bail` with `EARLY_REBOOT` → `reboot -f`, counter kept |
| `stopped`/`unconfirmed`/`''`, status never answers | `bail` → `start --no-wait` (rc 0 trusted) or `reboot -f`, counter kept |
| `stopped`/`unconfirmed`, settled `start/*` | stop didn't take: stock is booting → undo, lock dropped → bridge |
| `released …`, any | phase 1 never stopped → stock is booting → undo (counter back) |
| **`''` (phase 1 died after "ready"), settled `start/*`** | undo, counter back. **Correct unless a stop sent by phase 1 lands *after* this decision → N1** |

Two cases end with nothing running:

- **The handoff process killed after "ready".** Phase 1 then stops the gate and exits, and nothing runs. This is the same class as design row 26: a hard reset is needed, and the counter has already been incremented, so the guard advances.
- **N1** (below).

### 3.6 Phase 1 SIGKILLed at 45 s mid-handshake

This only happens if `initctl` hangs about 20 s; normally phase 1 ends by about 24 s. I reproduced each sub-case in a sandbox: a copy of the repo's harness and stubs with a custom `stop` stub that SIGKILLs phase 1 (`kill -9` of the PID in `early.hook`) at the chosen moment.

| Sub-case | Outcome | Verdict |
|---|---|---|
| K1: killed before reading "ready" | the gate is released with goal start. The handoff's next `early_check_hook` sees phase 1 gone → leaves. No counter change, no splash redraw. | correct |
| K2a / **x1a**: killed while its `stop` is in flight; the stop lands on the already-running `system_setup` *before* the handoff looks | handoff: answer `''` → settled `stop/waiting` → devcap running → `ABORT: Amazon UI stack started …` → `reboot -f`, counter 1 → 2 | correct |
| K2b / **x2**: stop applied while held, then killed before answering | handoff: answer `''` → `stop/waiting`, no stack → Code Kindling runs (`Amazon UI stack held off`, stages 1–2, finish) | correct |
| **x1b**: killed while its `stop` is in flight; the stop lands *after* the handoff has settled | handoff: answer `''` → settled `start/running` → `early_undo keep` → counter **2 → 1**, exits. Then the late stop lands: `system_setup` `stop/waiting` with devcap & co running. **No Code Kindling and no reboot**; stock is half started (dbus may have been stopped by `stopping system_setup`, and nothing re-emits `devcap_ready`) | **N1** |

---

## 4. New findings

### N1 (STUCK, very low probability): a late stop from a SIGKILLed phase 1 can land after the handoff already chose "undo"

- **Where:** `scripts/emergency.sh`:
  - `early_stop_gate` `:783`, `:790`: phase 1's `gate_status` and `stop` are not bounded by a timeout of their own;
  - `early_take_gate` `:1043-1047`: answer `''` + `start/*` → `early_undo keep` (counter restored);
  - `early_undo` `:991-1009`: exits without re-checking the gate.
- **Scenario:**
  1. Upstart or `initctl` stalls about 20 s while phase 1 is inside `stop --no-wait` (or just before it).
  2. The hook's 45 s SIGKILL ends phase 1. busybox `timeout` kills only that PID, so the `initctl stop` child lives on, and the gate is released (goal start).
  3. The handoff sees phase 1 gone without an answer, settles on `start/*` and undoes: counter back, exit.
  4. Then the orphaned stop is processed: RUNNING → STOPPING (`stopping system_setup` stops dbus if it already runs) → WAITING.
  5. Result: devcap and system_setup_after_shpm run, the UI stack may never come up, volumd may never start (so no USB drive mode), and no Code Kindling.
  6. Reproduced as x1b (§3.6). Recovery: hard reset. The next boot is very likely normal. But the counter was put back, so if this repeated, the 3-strike guard wouldn't advance. The USB escape (Q5) still works, because it is decided before any of this.
- **Fix (cheap; any one helps, all three close it):**
  - In phase 1, run `gate_status` and `stop` through `timeout -t 5 -s KILL` (as the rehearsal's `ic` does), and issue the stop only if `uptime < T0 + HOOK_LIMIT - 15`. Otherwise answer `released late`.
  - In `early_take_gate`, when the answer is `''` (phase 1 died after "ready"), **keep the counter** (a stop may be in flight), and re-poll the gate for `EARLY_SETTLE` more seconds before deciding. If it turns `stop/*`: stack check → `reboot -f`; if it stays `start/*`: leave, counter kept.
  - Generally: before `early_undo` exits after "ready" was sent, re-check `gate_status` once after about 2 s; if it shows `stop/*`, take the `bail` resume-or-reboot path instead.
  - Add an x1b-style host test (late stop after the settle decision).
  - Update design row 24 accordingly.

### N2 (FUNCTIONAL, certain on this device): `--check-only` C2 fails on the real device because of NiLuJe's USBNetwork jobs; and "no stock job uses `start on starting`" is false here

- **Where:**
  - `scripts/lib/early-boot.sh:248` (`want C2 "stock *.conf files (ours excluded)" 97`), `:250` (`want … "stock jobs that 'start on starting'" ""`);
  - `scripts/rehearse-early-gate.sh:9-10` and design §"Gate rehearsal" / C2 table (`:531`).
- **Evidence:**
  - `stock-backup-p1-2026-11-29.img` has `usbnet.conf` (`start on started volumd`) and `usbnet-preinit.conf` (**`start on starting volumd`**), as `DEVICE-FACTS.md:24` ("NiLuJe USBNetwork 0.22.N via MRPI") implies.
  - Replaying the C2 loop over that image's `/etc/upstart` gives `count=99` and `starting= usbnet-preinit.conf`, with the `system_setup` references unchanged (`dbus devcap lab126 modules system_setup_after_shpm`).
  - All 12 md5s in C2 match the current image.
  - The 97 and "none" expectations came from the 2021 dump the first review used (my §9 C2 values). Sorry, my mistake carried over.
- **Effect:** `--check-only` ends with `some checks FAILED (… fail=2)` and exits non-zero. That contradicts staged step 1 ("every line PASS"), and it trains the user to ignore C2's FAILs, which are exactly the ones that should stop an install on a changed firmware.
- **Good news inside:** USBNetwork's `usbnet-preinit` has used `start on starting` (blocking-event semantics) on this very init at every boot. So Q1 has some field evidence already, for a non-task job with a pre-start. The rehearsal is still needed for stop-while-held (B, E) and the timeout release (D).
- **Fix:**
  - Keep a small allow-list of known third-party jobs with their md5s: `usbnet.conf`, `usbnet-preinit.conf` (from the current backup) and the jailbreak's `bridge.conf`. Exclude them from the count and the `starting` check, but print them as INFO.
  - Any other unknown `*.conf`, or a `start on starting` that mentions `system_setup`, stays a FAIL.
  - Update the rehearsal header and design text: "no Amazon job uses it; NiLuJe's `usbnet-preinit` does (`starting volumd`)".
  - Note: `usbnet-preinit`/`usbnet` start at volumd, below the gate. They never run in early "go" boots (Code Kindling brings its own usbnet) and run as before in stock outcomes.

### N3 (MINOR, plan observability): staged steps 3 and 5 don't say the cable must be unplugged at boot; step 5's expected log line is wrong

- **Where:** design `:605-612` (step 3), `:620-623` (step 5), `docs/RECOVERY.md:356-357`.
- **Step 3:** "the bridge switches to Code Kindling as before". The bridge honours the USB escape, so with the cable still in (the USBNetwork session used to install) it stays on stock. Say "unplug the cable right after `reboot`".
- **Step 5:**
  - The RECOVERY recipe runs `touch boot.flag && reboot` over USB SSH. With the cable in at about 12 s, phase 1 takes the USB escape (`USB/charger connected at boot`) and the broken image is never looked at. The step passes vacuously unless the cable is pulled in time.
  - The expected line `loop mount ... failed` is wrong for a random 8 MB `rootfs.ext3`. `fsck_image` runs first (`:1361-1362`); stock e2fsck 1.41.10 on garbage stops with "Bad magic number in super-block", exit 8. The log then says `e2fsck rc=8` / `ABORT: e2fsck reported uncorrectable errors`, and phase 1 logs `the handoff chose stock`. The RECOVERY.md line predates this branch; fix both.
  - "No `boot.attempts`" should read "`boot.attempts` unchanged" (it may exist from earlier bridge boots).
- **Optional:** in step 3, nothing proves the hook ran at all, since upstart 0.6.6 doesn't log task starts. That's fine: step 4 proves it with the `early: hook fired` line. Say so, so the user doesn't look for evidence that can't exist.

### N4 (MINOR): rehearsal `--cleanup` (or a second run) while a detached run is still active

- **Where:** `scripts/rehearse-early-gate.sh:81` (fixed `DEV_SCRIPT=/tmp/kgt-rehearse.sh`), `:446-449` (upload overwrites it), `:472-484` (`--cleanup` runs it synchronously), `:538` (after a lost connection the host suggests `--cleanup` "(device unreachable or still running)").
- **Scenario:** busybox ash reads a script file lazily from its fd offset. Overwriting `/tmp/kgt-rehearse.sh` (truncate + rewrite, and the `MODE=` line differs in length) while the detached instance still executes it makes that instance continue from a shifted offset: a syntax error (it then exits through its EXIT trap → cleanup, since the functions were already parsed) or a stray command fragment. Two instances also run `mntroot rw/ro` and stop/start the dummy jobs concurrently.
- **Assessment:** both instances end with `cleanup` (`back_ro`), so p1 very likely ends read-only. But the result is garbage and the behaviour undefined.
- **Fix:** a per-run device script name (`/tmp/kgt-rehearse.<pid>.sh`) plus a run lock (`mkdir /tmp/kgt-rehearse.lock` holding the PID). `--cleanup` refuses (or waits) while a live run holds it, and only cleans up stale state.

### N5 (MINOR): a transient `status` failure at phase 1's check silently switches this boot to the bridge path

- **Where:** `emergency.sh:783-789` → answer `released not-held none` → `:1045-1046` `early_undo drop`.
- **Effect:** safe (no stop was issued, the lock is dropped, the bridge switches at `framework_ready`), but it looks like "early mode does not work here".
- **Fix:** retry `gate_status` a few times (≤1 s) before giving up, and say "status unavailable" instead of "not-held" in the answer and the log.

### N6 (MINOR, test hygiene): tests can tear down before the handoff's final `reboot -f`

- **Where:** `finish()` (`emergency.sh:1169`) does `exec </dev/null >/dev/null 2>&1` **before** `sync`, the remount and `reboot -f`. `run_script` (`tests/scripts/harness.sh`) waits for the handoff by waiting for EOF on its stdout, so it returns slightly before `reboot -f` is recorded.
- **Observed:** in 2 of 4 full runs, a sandbox was left behind containing only `stub.log` = `reboot -f`, created during `t_early_detached_spawn`/`t_early_governor` (1 s window).
- **Effect:** at worst a flaky FAIL on an `assert_called '^reboot -f'` / `assert_order … reboot`. Not a false pass.
- **Fix:** have `run_script` also wait for `$SB/run/supervisor.pid` to disappear, or for the stub log to contain `reboot`/`poweroff` when the test expects a finish.

### N7 (INFO): F1 residual

`early_check_hook` runs *between* steps. An e2fsck or a journal-replaying `mount` that started just before phase 1 gave up still runs to completion while stock boots, so a short window for volumd exporting p4 remains.

Optional: run `e2fsck` and `mount` under `timeout -t <remaining phase-1 budget>`.

### N8 (INFO): can `reboot -f` hit while a stock OTA writes p1?

Not in practice:

- `early_reboot` checks `ota_job_running` (`:1014-1023`). `finish()` waits for it.
- An OTA (`ota-update`, started by `otaupd`/framework below `started lab126`) can't be running at any early `reboot -f`. Those happen within seconds of the gate, after `ota_pending` was checked three times (`:1224`, `:1322`, `:1408`) and before any stock OTA machinery exists.
- Blind spot: if `status` itself fails, `ota_job_running` reports "not running". At that point in the boot no OTA can be in progress.
- Other p1 writers below the gate could only coincide in the `EARLY_REBOOT` (half-started stack) path, and only in rare conditions:
  - USBNetwork's `usbnet.conf` pre-start (`mntroot rw; cp …; mntroot ro`, only when `/usr/local/bin/usbnetwork.sh` is missing; present on the current image);
  - `system_setup_after_shpm` (first boot after shipping mode only).

  `early_reboot` syncs first. Negligible.

---

## 5. The rehearsal script (`scripts/rehearse-early-gate.sh`): safety

- **Isolation from real stock events: verified.**
  - `kgt-target` has no `start on`, so it only starts by hand. `kgt-hook` starts only on `starting kgt-target`. Neither has `stop on`.
  - I checked every `start on`/`stop on` line of all 99 jobs on the current p1. None uses a wildcard job event or an unnamed `starting/started/stopping/stopped`; the only pattern-like line is `shutdown.conf: start on runlevel [06]`. So the dummy jobs' events reach no stock job.
  - Names don't collide with any stock or USBNetwork job.
  - The real `kindling-early` hook (if installed) only listens to `starting system_setup`.
- **No real job is touched.** All `initctl` calls use `kgt-*`, wrapped by `ic()` = `timeout -t 10 -s KILL`, so the script can't hang on upstart.
- **p1 changes:** only `/etc/upstart/kgt-{target,hook}.conf[.tmp]`, written read-write as `.tmp`, then renamed. The read-write window in R0 is short: write, sync, 1 s tick, two bounded `status` calls, rename, sync, `back_ro`.
- **Cleanup on every path:**
  - normal end, any FAIL (`exit 1`), HUP/INT/TERM/PIPE (`trap 'INTR=1; exit 1'`), all → `finish` → `cleanup`;
  - `cleanup` ignores those signals while it runs. It releases the holder, stops the dummy target, removes the files with `mntroot rw` → `rm` → `back_ro` (also when `/` is unexpectedly read-write), and reports `CLEANUP-FAIL` if anything is left;
  - the device side runs detached (`setsid`), so an ssh drop doesn't affect it, and the host reconnects to collect the result (up to 36 × 5 s), then double-checks from its side;
  - backstop: TERM after `240 + 3 × hold` s (300 s by default), with the host following for up to 400 s.
  - **Not covered:** SIGKILL of the device script or a power loss/reset during R0 (`/` read-write for about 2 s; the kernel mounts `/` read-only at the next boot, and leftover `kgt-*` files are inert). `--cleanup` handles leftovers.
  - Backstop PID reuse (main script SIGKILLed, then the 300 s TERM hits a reused PID): negligible.
- **Refuses** unless stock, no OTA, `timeout -t` works, and `/` is read-only.
- **Tests:** `t_rehearse` covers all-pass, an upstart whose `starting` doesn't block (FAIL), an ssh drop with reconnect, an unreachable device, a HUP right after `mntroot rw`, `--cleanup`, `--dry-run`, and the refusals. Gap: `--cleanup` during an active run (N4).
- **Expected outcomes on the device:**
  - D takes `HOLD` (20 s); the whole run takes about 1–3 min (F does 3 × 150 `status` calls).
  - Any FAIL means don't install. The script says so and still cleans up.

---

## 6. `install-early-boot.sh --check-only`: safety

Strictly read-only:

- It only reads files, runs `initctl version`/`status`, `md5sum`, `df`, `dmesg`, `busybox`, `readlink`, `usleep 0`, and two `timeout` kills of `sleep` (orphaned `sleep`s with stdio on `/dev/null`).
- The `grep -x` test reads stdin; nothing is written, remounted or drawn (C10 is printed as MANUAL).
- Expected on this device: everything PASS except C2 × 2 (N2), and C11 if `stock-backup.img` isn't on the device.

---

## 7. Staged on-device plan (design §"On-device test plan (staged)")

The order makes sense:

1. pre-checks + deploy + a bridge boot
2. rehearsal
3. install with the marker commented out
4. marker on, no flag
5. broken image
6. USB escape
7. happy path (+ optional failure after the stop, 3-strike)
8. uninstall

The first boot with the hook (step 3) exercises only the `.conf`'s own no-op path, after the rehearsal has validated the mechanism. The USB escape (6) is proven before the first real stop (7).

**Are pass/fail criteria observable?**

| Step | Observable? | Notes |
|---|---|---|
| 1 | yes | C2 false FAILs (N2); C10 manual; Q6 by eye |
| 2 | yes | PASS/FAIL lines, `verified: no dummy job files on p1, / is read-only` |
| 3 | yes, with a fix | needs "cable unplugged at boot" (N3); "no visible delay" is subjective, so compare the bridge's first `up=` with step 1's; hook execution itself is not observable (step 4 covers it) |
| 4 | yes | `early: hook fired (system_setup is starting; storage /mnt/base-us)` and `no boot.flag`. `/tmp/milestones` lines are `<uptime> <name>` (stock `f_milestone`), so "sys99 later than the hook's `up=`" can be checked |
| 5 | **no, as written** | cable must be out (USB escape otherwise); expected line is `e2fsck rc=8` / `uncorrectable errors` plus phase 1's `the handoff chose stock`, not `loop mount ... failed` (N3) |
| 6 | yes | `USB/charger connected at boot`, lock `early: stayed on stock`, then the bridge's `already attempted` |
| 7 | yes | log lines exist in the code: `early: ready` (`:1036`), `early: hook: stop --no-wait system_setup (rc=0) while holding it` (`:792`), `hook answered 'stopped …'` (`:1038`), `Amazon UI stack held off` (`:1069`); `status system_setup`/`devcap` → `stop/waiting` |
| 7, optional failure after the stop | yes | `runit stage 1 failed (rc=1)`, `early: resuming the stock boot`, `stock boot resumed`; next boot `update trial failed` |
| 8 | yes | |

---

## 8. Tests

Run in the worktree with `TMPDIR` in my temp dir:

- `sh tests/scripts/run.sh` (auto-selects host busybox 1.38 ash as `TEST_SH`), `busybox sh tests/scripts/run.sh` and `TEST_SH=dash sh tests/scripts/run.sh` all give **414 / 0** and **674 / 0**.
- `git status` stays clean.

**Model:** `stubs/_gate` now holds `system_setup` exactly while the PID in `early.hook` lives, and starts the "stack" when released with goal start. That is the right model of upstart 0.6.6 (checked against its source in the first review), and it makes the S2 test meaningful. `stubs/_fakejobs` models the dummy jobs for `t_rehearse`.

**New tests looked at:**

- `t_early_s1_status_after_stop`: transient, persistent, and persistent + start-fail; the counter is kept in all three.
- `t_early_s2_released_before_stop`: release right after status → `reboot -f`.
- `t_m1_ssh_drop`, `t_rehearse`, `t_check_only`, `t_early_fat_suspect`, `t_early_base_us`, `t_early_counter_atomic`.

They exercise the real code paths. I didn't re-run them against the old code to confirm the claim "they fail on the old code".

**Gaps:**

- x1b (late stop after the settle decision, N1).
- `--cleanup` during an active rehearsal (N4).
- The `finish()` race (N6).
- Busybox 1.28 behaviour is still only stubbed on the host (unavoidable; covered by `--check-only` C6/C7 and rehearsal T0).

---

## 9. What to do, in order

1. **N2:** allow-list `usbnet.conf` / `usbnet-preinit.conf` (and `bridge.conf`) by md5 in C2. Fix the "no stock job uses `start on starting`" wording.
2. **N3:** in the staged plan, say "cable unplugged at boot" for steps 3 and 5. Fix step 5's expected lines in the design doc and RECOVERY.md; "`boot.attempts` unchanged".
3. **On the device:**
   - `scripts/install-early-boot.sh --check-only`: OK now; expect C2 × 2 from USBNetwork until N2 is fixed.
   - `scripts/rehearse-early-gate.sh`: OK now. It must report all PASS and `verified: no dummy job files on p1, / is read-only`.
4. Staged steps 3–6.
5. **N1** (recommended before step 7): `timeout`-bounded phase-1 `initctl` calls plus a late-stop guard; keep the counter and re-check when phase 1 died after "ready". Add an x1b test.
6. Step 7 onwards. N4, N5 and N6 whenever convenient.

**Verdict:** (a) **OK** to run `--check-only` and the gate rehearsal on the device now. (b) **OK to proceed to the staged install** once N2 and N3 are fixed (or N2's two C2 FAILs are consciously accepted as USBNetwork), with **N1 fixed before step 7**, the first boot that actually stops `system_setup`.
