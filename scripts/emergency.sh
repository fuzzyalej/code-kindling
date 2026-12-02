#!/bin/sh
# shellcheck shell=sh
#
# Code Kindling boot-switcher, installed at /mnt/us/emergency.sh.
#
# =============================================================================
# ASSUMPTIONS ABOUT THE HOST ENVIRONMENT (verify on device; see docs/RECOVERY.md)
# =============================================================================
# A1. The jailbreak hotfix installs an upstart job, /etc/upstart/kmc.conf (the
#     KindleModding hotfix) or /etc/upstart/bridge.conf (NiLuJe's older one,
#     $Id: bridge.conf 17398). Both contain:
#
#         start on framework_ready
#         stop on stopping framework
#         pre-start script
#             ...
#             if [ -f /mnt/us/emergency.sh ] ; then
#                 /bin/sh /mnt/us/emergency.sh   # synchronous, as root
#                 return 0                        # skips the hotfix's own repairs
#             fi
#
#     Source: github.com/KindleModding/Hotfix, src/kmc/hotfix/kmc.conf.
#     So the script is called by `/bin/sh` (the shebang doesn't matter) inside an
#     upstart PRE-START. It runs AFTER the Amazon framework is up, which means
#     the stock UI is already visible.
#
# A2. Because the job says `stop on stopping framework`, running `stop framework`
#     makes upstart stop this bridge job too. If we were still inside pre-start,
#     upstart would SIGTERM/SIGKILL our process group in the middle of the
#     switch. Also, whoever emits framework_ready may be blocked until pre-start
#     returns. So this script only does quick checks in pre-start, then starts
#     a DETACHED copy of itself (setsid, stdio sent to the log) and returns 0.
#     The detached copy does the mounting and the handoff.
#
# A3. /mnt/us is the user partition (p4). On FW 5.x the raw vfat filesystem is
#     mounted at /mnt/base-us, and /mnt/us is a FUSE (`fsp`) view on top of it.
#     If USB mass storage is active at boot, /mnt/us may be empty or unmounted.
#     In that case boot.flag is not visible and we exit 0, so stock boots.
#     Callers never see an error. We never mount p4 ourselves. For the loop
#     image and the /mnt/storage bind we prefer /mnt/base-us, so stopping
#     Amazon jobs can't pull the FUSE layer out from under the loop device.
#
# A4. upstart is PID 1 and stays PID 1. switch_root/pivot_root+exec can't make
#     runit PID 1 from here: we aren't PID 1, and upstart can't exec an
#     arbitrary init. Design chosen: CHROOT SUPERVISOR.
#       - Stop the Amazon jobs (upstart itself keeps running, idle).
#       - Bind /proc, /sys, /dev (and /dev/pts), and p4 into the new root.
#       - This (detached) script runs the runit stages, like runit(8) does:
#             chroot NEWROOT /etc/runit/1      (one-shot)
#             chroot NEWROOT /etc/runit/2      (runsvdir; we wait for it)
#             chroot NEWROOT /etc/runit/3      (stops services, returns)
#         then the supervisor cleans up from OUTSIDE the chroot: kills what
#         is left inside NEWROOT, unmounts every NEWROOT submount (newest
#         first), `umount -d NEWROOT`, remounts p4 read-only, syncs and does
#         `reboot -f` or `poweroff -f` (whatever kindling-shutdown recorded
#         in NEWROOT/run/runit/).
#       - Orphans re-parent to upstart (PID 1), which reaps them.
#       - Inside the chroot, `reboot`/`poweroff` WITHOUT -f signal PID 1, which
#         is upstart, so they do NOT work. Use `reboot -f` / `poweroff -f`
#         (direct reboot(2) syscalls, which work from a chroot), or make
#         runsvdir exit (kill -HUP it) so stage 3 runs. Our /sbin/reboot
#         and /sbin/poweroff (kindling-shutdown) do the latter.
#     Rejected: pivot_root (upstart's own cwd/root and its stopped-but-loaded
#     jobs would still point into the old root, and it gains nothing over chroot
#     while making failure recovery to stock much harder).
#
# A5. Stock /tmp is a tmpfs. Our working dir (copy of this script, mountpoint,
#     per-boot lock) lives there, so it is cleared by every reboot.
#
# =============================================================================
# SAFETY CONTRACT (details: docs/RECOVERY.md)
# =============================================================================
#   * Exit 0 on every path. Never `set -e`. Every command is checked by hand.
#   * Stay on stock (do nothing at all) when:
#       - boot.flag, or every rootfs image, is missing;
#       - a USB cable / charger is connected (escape hatch: plug in, hold
#         power 20 s, stock boots with USB drive mode; opt out by creating
#         kindling/usb-escape.disabled);
#       - an OTA update is pending or running (/var/local/UPDATE_PWBIN,
#         /mnt/us/update*.bin, `status ota-update` not stop/waiting). The OTA
#         rewrites p1 in place; a reboot -f in the middle bricks the device.
#     These are checked in phase 1 AND again right before the point of no
#     return.
#   * Before any Amazon service is stopped, any failure means: undo + exit 0,
#     and stock keeps running untouched. That covers: e2fsck -p of the image
#     reporting rc >= 4, no free loop device, mount failure, missing runit
#     stages, and a pre-flight exec of /bin/sh and kindling-launcher inside
#     the image (catches libc/ABI breakage).
#   * After services are stopped, any failure means: kill everything still
#     running inside the new root, unmount every mount below it (newest
#     first), restore the hostname and `start` the services again. If
#     framework is not running after that, we `reboot -f` (never while an OTA
#     job is running).
#   * Boot-loop guard: kindling/boot.attempts is incremented before services
#     are stopped. ONLY kindling-launcher clears it, once it has run >= 60 s,
#     completed a full screen refresh and received a touch gesture ("boot
#     good"). Crash loops, dead display, dead touch all count as failed boots.
#     At KINDLING_MAX_ATTEMPTS (3), boot.flag is renamed boot.flag.disabled,
#     the counter is removed, and stock boots. As a backstop for images whose
#     stage 2 still clears the counter itself, a stage 2 that ends within
#     MIN_UPTIME seconds (measured with /proc/uptime, the RTC is unreliable)
#     puts the counter back.
#   * Pending update (scripts/deploy.sh): rootfs.ext3.new is renamed to
#     rootfs.ext3 (previous image kept as rootfs.ext3.old) in the handoff,
#     BEFORE anything is mounted or stopped, i.e. never while an image is in
#     use. update.trial is created and boot.attempts reset. Then:
#       - new image fails before services are stopped -> rootfs.ext3.bad,
#         .old restored, stock boots;
#       - next handoff finds update.trial AND boot.attempts >= 1 (the new
#         image never reached "boot good") -> same rollback;
#       - power lost between the rollback renames (only .bad/.old left) ->
#         the next handoff restores .old.
#     --check never renames anything.
#   * Shutdown: stage 3 stops services and returns; the supervisor kills
#     leftovers, unmounts, remounts p4 read-only, syncs, then reboot -f /
#     poweroff -f. p4 (FAT) is never left mounted read-write at a reboot we
#     control.
#   * Per-boot lock: if we put stock back (services restarted), framework_ready
#     fires again and the bridge calls us again. The lock in tmpfs stops us
#     from retrying in a loop during one boot.
#
# =============================================================================
# EARLY MODE (--early; docs/EARLY-BOOT.md)
# =============================================================================
#   /etc/upstart/kindling-early.conf (optional, installed on p1 by
#   scripts/install-early-boot.sh) runs `timeout -t 45 -s KILL sh
#   /mnt/base-us/emergency.sh --early` on "starting system_setup": p4,
#   /var/local, display, touch and the battery check are ready, and none of
#   dbus, X, lab126, powerd, volumd, framework exist yet (they all hang off
#   "started system_setup"). Upstart holds system_setup in start/starting
#   until that task ends, i.e. for exactly as long as phase 1 runs. So:
#   * Phase 1 (--early) does the usual quick checks (plus the stock FAT
#     state), records its PID in $RUNDIR/early.hook, spawns the detached
#     handoff (--handoff --early) and waits (at most EARLY_WAIT s, measured
#     with /proc/uptime) for $RUNDIR/early.request: "stock" -> release;
#     "ready" -> PHASE 1 ITSELF runs `stop --no-wait system_setup`. It holds
#     the gate while it does, so the stop can only ever hit a held job (never
#     a system_setup that already ran and started the UI stack). It confirms
#     the goal changed (stop/starting), writes $RUNDIR/early.answer
#     ("stopped ..." / "unconfirmed ..." / "released <why>") and exits, which
#     releases the gate. No request in time: answer "released timeout", stock
#     boots. Phase 1 never waits for anything else and always exits 0; the
#     hook's SIGKILL at 45 s is only the backstop. Its initctl calls are
#     bounded (IC_LIMIT), a failing status is retried for ~1 s ("released
#     no-status" after that), and it only sends the stop while enough time is
#     left to confirm and answer before the 45 s kill ("released late"
#     otherwise): a stop cut short by that kill could land after the handoff
#     decided (re-review N1, N5).
#   * Phase 2 (the handoff) runs the same checks as always (no settle delay)
#     and gives up early, before touching the image, as soon as phase 1 has
#     stopped waiting (F1). At the point of no return it counts the attempt,
#     writes "ready" and waits for phase 1's answer (or for phase 1 to be
#     gone), then for system_setup to settle. The settled state decides:
#       start/*       stock is booting. If phase 1 never sent a stop
#                     ("released ..."): undo, counter back. If it sent one, or
#                     died after "ready" without answering, the stop may still
#                     land late: watch the gate EARLY_SETTLE s more (image
#                     unmounted); a late stop/* -> bail (reboot -f if the stack
#                     started). Then undo: counter back after a clear
#                     answer, KEPT (lock kept) when phase 1 died without one
#                     or its stop was cut off by our timeout (rc 137);
#       stop/*        Code Kindling runs, unless devcap/system_setup_after_shpm
#                     are running (the stack started anyway): reboot -f;
#       no status     after a stop: resume stock (`start --no-wait
#                     system_setup`; trusted if it returns 0), else reboot -f.
#     No path that may have stopped system_setup ends without either Code
#     Kindling running or stock resumed / rebooted (the counter is kept, so
#     the 3-strike guard advances).
#   * Failure after the stop: clean up as usual, then `start --no-wait
#     system_setup` (the hook runs again, sees the lock, returns at once) and
#     stock boot resumes where it was held. NO other job is started by hand.
#   * Early stay-on-stock decisions (USB, OTA, FAT, broken image, timeout)
#     keep the lock, so the bridge path does not switch later in the same
#     boot. Only when early mode itself cannot work (system_setup not held
#     or no status, stop had no effect, e2fsck too slow for the hook's
#     wait) does it drop the lock and leave the switch to the bridge path.
#   * Early mode reads p4 through the raw vfat mount (/mnt/base-us), never
#     through the FUSE view: a FUSE request can sleep uninterruptibly, which
#     would defeat the hook's SIGKILL bound while it holds the gate.
#   * Branding: if kindling/splash.png exists (written by Code Kindling's
#     kindling-early-splash), the stock eips draws it as soon as phase 2
#     starts; a stock outcome decided by us redraws the stock splash
#     (splash.png.amazon first, if scripts/install-boot-splash.sh swapped it).
#     With that swap, the stock display job has already drawn our splash
#     before the gate: then it is not drawn a second time.
#
# Every path and external command can be overridden through KINDLING_*
# environment variables, so tests/scripts/run.sh can run this file in a
# sandbox with stubs on PATH. Busybox 1.28 (stock) ash compatible.
# =============================================================================

# Capability marker. /etc/upstart/kindling-early.conf only runs this file
# (with --early) when it contains this exact line, so an older or foreign
# emergency.sh is never started from the early hook. Keep it verbatim.
KINDLING_EARLY_API=1

# ---- configuration ---------------------------------------------------------
US="${KINDLING_US:-/mnt/us}"                       # user partition as seen by stock
BASEUS="${KINDLING_BASEUS:-/mnt/base-us}"          # raw vfat mount of p4 (FW 5.x)
PROC="${KINDLING_PROC:-/proc}"                     # for /proc/<pid>/root scans
PROC_MOUNTS="${KINDLING_PROC_MOUNTS:-/proc/mounts}"
UPTIME_FILE="${KINDLING_UPTIME_FILE:-/proc/uptime}"
SYSFS="${KINDLING_SYSFS:-/sys}"                    # power_supply, block/loop*
VAR_LOCAL="${KINDLING_VAR_LOCAL:-/var/local}"      # stock UPDATE_PWBIN marker
RUNDIR="${KINDLING_RUNDIR:-/tmp/kindling}"         # tmpfs working dir
MNT="${KINDLING_MNT:-$RUNDIR/root}"                # where rootfs.ext3 is mounted
MAX_ATTEMPTS="${KINDLING_MAX_ATTEMPTS:-3}"
LOG_MAX="${KINDLING_LOG_MAX:-262144}"              # 256 KiB
SETTLE="${KINDLING_SETTLE_SECS:-2}"                # let stock boot settle first
MIN_UPTIME="${KINDLING_MIN_UPTIME:-60}"            # stage 2 shorter than this = failed boot
KILL_WAIT="${KINDLING_KILL_WAIT:-1}"               # seconds between TERM and KILL
DETACH="${KINDLING_DETACH:-1}"                     # 0 = run handoff inline (tests)
SH="${KINDLING_SH:-/bin/sh}"                       # shell used to re-run ourselves
E2FSCK="${KINDLING_E2FSCK:-/sbin/e2fsck}"          # stock e2fsprogs 1.41.10
KILL="${KINDLING_KILL:-kill}"
# Early mode (kindling-early.conf). The hook's own hard limit is HOOK_LIMIT
# (timeout -t 45 -s KILL). Phase 1 holds the gate for at most EARLY_WAIT +
# EARLY_CONFIRM (+ a few status calls) = ~24 s, well below it. Deadlines are
# measured with /proc/uptime (iteration counts only as a backstop). Every
# initctl call in early mode is bounded by IC_LIMIT (busybox timeout -s
# KILL), and phase 1 only sends its stop while at least 2 * IC_LIMIT +
# EARLY_CONFIRM + 5 s (18 s) are left before the hook's kill, so it always
# answers before that kill can cut it short (re-review N1).
GATE_JOB="${KINDLING_GATE_JOB:-system_setup}"     # stock job the hook holds in start/starting
EARLY_WAIT="${KINDLING_EARLY_WAIT:-20}"            # max s phase 1 waits for the handoff's request
EARLY_CONFIRM="${KINDLING_EARLY_CONFIRM:-3}"       # max s phase 1 waits to see its stop take effect
EARLY_SETTLE="${KINDLING_EARLY_SETTLE:-10}"        # max s the handoff waits for the gate job to settle
HOOK_LIMIT="${KINDLING_HOOK_LIMIT:-45}"            # the hook's timeout -t (kindling-early.conf)
IC_LIMIT="${KINDLING_IC_LIMIT:-5}"                 # early mode: an initctl call is SIGKILLed after this many s
STAGE1_LIMIT="${KINDLING_STAGE1_LIMIT:-120}"       # early mode: runit stage 1 killed after this many s
# Jobs that "started system_setup" starts: if either runs, the UI stack started.
EARLY_STACK_JOBS="${KINDLING_EARLY_STACK_JOBS:-devcap system_setup_after_shpm}"
EIPS="${KINDLING_EIPS:-eips}"                      # stock e-ink image tool
CMP="${KINDLING_CMP:-cmp}"                         # busybox 1.28 applet on stock
GOVERNOR_DELAY="${KINDLING_GOVERNOR_DELAY:-20}"    # s after stage 1 before cpu0 -> ondemand
STOCK_SPLASH="${KINDLING_STOCK_SPLASH:-/opt/amazon/low_level_screens/splash.png}"
NEWROOT_PATH="/usr/sbin:/usr/bin:/sbin:/bin"
# upstart's start/stop/status/initctl live in /sbin; an ssh shell's PATH is just
# /usr/bin:/bin. Append (not prepend) so test stubs earlier in PATH still win.
case ":$PATH:" in *:/sbin:*) ;; *) PATH="$PATH:/sbin" ;; esac
case ":$PATH:" in *:/usr/sbin:*) ;; *) PATH="$PATH:/usr/sbin" ;; esac
export PATH
# Stopped in this order, restarted in reverse (framework last). x before
# framework on restart; stopping x also stops its dependants (langpicker,
# x_setup, stored, ...), which come back through x's events.
SERVICES="${KINDLING_SERVICES:-framework lab126_gui x wifid powerd cmd todo archive rcm otav3 dpmd appmgrd otaupd tmd volumd pillow webreader mesquite}"

KDIR="$US/kindling"
FLAG="$KDIR/boot.flag"
ATTEMPTS="$KDIR/boot.attempts"
TRIAL="$KDIR/update.trial"
LOG="${KINDLING_LOG:-$KDIR/boot.log}"
LOCK="$RUNDIR/attempted"
# Early mode: phase 1 (holds the gate) <-> handoff. Written atomically (tmp + mv).
HOOK_FILE="$RUNDIR/early.hook"    # phase 1: "PID UPTIME" of the process that holds the gate
REQUEST="$RUNDIR/early.request"   # handoff -> phase 1: "ready" (counted; stop the gate job) or "stock"
ANSWER="$RUNDIR/early.answer"     # phase 1 -> handoff: "stopped ..." / "unconfirmed ..." / "released <why>"
EIPS_RC="$RUNDIR/eips.rc"         # exit code of our background eips

EARLY=0           # 1 = started from kindling-early.conf (--early / --handoff --early)
EARLY_OUTCOME=""  # early mode: "go" once the gate job was stopped and CK is starting
EARLY_SPLASH=0    # early mode: 1 = eips was started on our splash.png
EARLY_NO_RESTORE=0  # early mode: 1 = stock is booting without us; don't redraw its splash
EARLY_REBOOT=0    # early mode bail: 1 = the stock stack started next to us; reboot, don't resume
EARLY_T0=""       # phase 1: uptime when the hook fired
HOOK_PID=""       # handoff: phase 1's PID (from $HOOK_FILE)
HOOK_T0=""
EIPS_PID=""
EARLY_SPLASH_DRAWN=0  # early mode: 1 = eips finished drawing our splash (told to stage 1)
IN_ROOT_WRAP=""
NAPS_PER_SEC=1
IC_TIMEOUT=""     # early mode: busybox timeout used to bound initctl calls (early_init)

# Resolved later: where the image is read from and what gets bound to /mnt/storage.
STORAGE_SRC=""
IMAGE=""
UPDATED=0      # 1 = this handoff installed rootfs.ext3.new
MNT_REAL=""    # $MNT with symlinks resolved (stock /tmp -> /var/tmp)
ORIG_HOSTNAME=""
WHY=""         # reason set by usb_escape / ota_pending

# ---- logging ---------------------------------------------------------------
log() {
    _ts="$(date '+%Y-%m-%d %H:%M:%S' 2>/dev/null)"
    # The RTC restarts at 2000-01-01 on a cold boot: also log the uptime,
    # which is what boot timing is measured with.
    _lup=""
    [ -r "$UPTIME_FILE" ] && read -r _lup _lrest <"$UPTIME_FILE" 2>/dev/null
    # Logging must never be the thing that breaks a boot.
    if [ -d "$KDIR" ]; then
        printf '%s up=%s [%s] %s\n' "$_ts" "${_lup:-?}" "$$" "$*" >>"$LOG" 2>/dev/null
    fi
    return 0
}

# Boot splash: a finished boot step for kindling-splash's "[*]" lines (it
# fills them in, without a flash, once stage 1 runs). Stage 1 runs in the
# chroot and cannot see our /tmp, so the steps travel in the environment
# that in_root hands to it. Only sets a variable: cannot fail or block.
splash_step() {
    KINDLING_SPLASH_STEPS="${KINDLING_SPLASH_STEPS:+$KINDLING_SPLASH_STEPS }$1=$2"
    export KINDLING_SPLASH_STEPS
    return 0
}

rotate_log() {
    [ -f "$LOG" ] || return 0
    _sz="$(wc -c <"$LOG" 2>/dev/null)"
    case "$_sz" in ''|*[!0-9\ ]*) return 0 ;; esac
    # shellcheck disable=SC2086 # we want word-splitting to trim wc padding
    set -- $_sz
    if [ "$1" -gt "$LOG_MAX" ]; then
        mv -f "$LOG" "$LOG.old" 2>/dev/null || : >"$LOG" 2>/dev/null
    fi
    return 0
}

# ---- helpers ---------------------------------------------------------------
is_mounted() {
    # $1 = mountpoint; checks the second field of /proc/mounts
    [ -r "$PROC_MOUNTS" ] || return 1
    while read -r _dev _mp _rest; do
        [ "$_mp" = "$1" ] && return 0
    done <"$PROC_MOUNTS"
    return 1
}

root_is_mounted() {
    is_mounted "$MNT" || { [ -n "$MNT_REAL" ] && is_mounted "$MNT_REAL"; }
}

read_attempts() {
    _n=0
    if [ -f "$ATTEMPTS" ]; then
        _n="$(head -n 1 "$ATTEMPTS" 2>/dev/null)"
        case "$_n" in ''|*[!0-9]*) _n=0 ;; esac
    fi
    echo "$_n"
}

# Write the counter to a temporary file, sync, then rename it over the old
# one: a power loss mid-write leaves the old value (or the new one), never an
# empty file that read_attempts would take for 0 (resetting the guard).
write_attempts() {
    if ! echo "$1" >"$ATTEMPTS.tmp" 2>/dev/null; then
        rm -f "$ATTEMPTS.tmp" 2>/dev/null
        log "WARN: could not write $ATTEMPTS"
        return 1
    fi
    sync 2>/dev/null
    mv -f "$ATTEMPTS.tmp" "$ATTEMPTS" 2>/dev/null || { log "WARN: could not rename $ATTEMPTS.tmp"; return 1; }
    sync 2>/dev/null
    return 0
}

# Point every kindling/ path at storage root $1 (raw vfat or FUSE view).
set_kdir() {
    KDIR="$1/kindling"
    FLAG="$KDIR/boot.flag"
    ATTEMPTS="$KDIR/boot.attempts"
    TRIAL="$KDIR/update.trial"
    [ -n "${KINDLING_LOG:-}" ] || LOG="$KDIR/boot.log"
}

# Early mode: use the raw vfat mount for everything when it is there, so
# nothing that runs while the gate is held goes through FUSE (an
# uninterruptible FUSE wait would defeat the hook's SIGKILL), and both phases
# write boot.log through the same filesystem driver.
early_use_base() {
    if is_mounted "$BASEUS" && [ -d "$BASEUS/kindling" ]; then
        US="$BASEUS"
        set_kdir "$BASEUS"
    fi
}

# Fourth field of /proc/mounts (the options) for mountpoint $1.
mount_opts() {
    [ -r "$PROC_MOUNTS" ] || return 1
    while read -r _dev _mp _fs _opts _rest; do
        [ "$_mp" = "$1" ] && { echo "$_opts"; return 0; }
    done <"$PROC_MOUNTS"
    return 1
}

# 0 = the stock side reported the user partition (FAT) as damaged. The
# bridge path runs after the stock framework has dealt with these; early mode
# would otherwise boot Code Kindling straight onto a FAT that dosfsck could
# not repair (and write its counter, logs and ext3 journal into it).
userstore_suspect() {
    if [ -e "$VAR_LOCAL/system/FSCK_FAIL_STARTUP" ]; then
        WHY="$VAR_LOCAL/system/FSCK_FAIL_STARTUP exists (stock dosfsck could not repair p4)"
        return 0
    fi
    if [ -e "$VAR_LOCAL/USERSTORE_READONLY" ]; then
        WHY="$VAR_LOCAL/USERSTORE_READONLY exists (FAT error on p4)"
        return 0
    fi
    _o="$(mount_opts "$BASEUS")"
    case ",$_o," in
        *,ro,*) WHY="$BASEUS is mounted read-only ($_o; errors=remount-ro triggered?)"; return 0 ;;
    esac
    return 1
}

# Whole seconds since boot (the RTC starts at 2000-01-01 on every cold boot,
# so the wall clock is useless for durations). Empty if unknown.
uptime_secs() {
    [ -r "$UPTIME_FILE" ] || return 0
    _up=""
    read -r _up _rest <"$UPTIME_FILE" 2>/dev/null
    _up="${_up%%.*}"
    case "$_up" in ''|*[!0-9]*) return 0 ;; esac
    echo "$_up"
}

# ---- stay-on-stock conditions ------------------------------------------------
# A USB cable (host or charger) is connected. The PW2's MAX77696 exposes two
# power_supply nodes; either reporting online=1 counts. Only when neither
# node exists do we ask powerd (still running at this point).
usb_present() {
    _seen=0
    for _n in max77696-uic max77696-charger; do
        _f="$SYSFS/class/power_supply/$_n/online"
        [ -e "$_f" ] || continue
        _seen=1
        if [ "$(cat "$_f" 2>/dev/null)" = 1 ]; then
            WHY="power_supply/$_n/online=1"
            return 0
        fi
    done
    if [ "$_seen" = 0 ] && command -v lipc-get-prop >/dev/null 2>&1; then
        if [ "$(lipc-get-prop com.lab126.powerd isCharging 2>/dev/null)" = 1 ]; then
            WHY="powerd isCharging=1 (no power_supply nodes)"
            return 0
        fi
    fi
    return 1
}

# 0 = stay on stock because of the USB escape hatch.
usb_escape() {
    [ -f "$KDIR/usb-escape.disabled" ] && return 1
    usb_present
}

# 0 = the stock OTA job is active (anything but stop/waiting).
ota_job_running() {
    _st="$(ic status ota-update 2>/dev/null)"
    case "$_st" in
        ''|*stop/waiting*) return 1 ;;
    esac
    WHY="ota-update job: $_st"
    return 0
}

# 0 = an OTA is pending or running: stay on stock and let it finish.
ota_pending() {
    if [ -e "$VAR_LOCAL/UPDATE_PWBIN" ]; then
        WHY="$VAR_LOCAL/UPDATE_PWBIN exists"
        return 0
    fi
    for _f in "$US"/update*.bin "$BASEUS"/update*.bin; do
        if [ -e "$_f" ]; then
            WHY="update bundle $_f present"
            return 0
        fi
    done
    ota_job_running
}

# ---- new-root mounts and processes ---------------------------------------------
resolve_mnt() {
    MNT_REAL="$(cd "$MNT" 2>/dev/null && pwd -P)"
    [ -n "$MNT_REAL" ] || MNT_REAL="$MNT"
}

# PIDs whose root directory is the new root (or below it).
root_pids() {
    _pids=""
    for _p in "$PROC"/[0-9]*; do
        [ -d "$_p" ] || continue
        _pid="${_p##*/}"
        [ "$_pid" = "$$" ] && continue
        _r="$(readlink "$_p/root" 2>/dev/null)" || continue
        case "$_r" in
            "$MNT"|"$MNT"/*|"$MNT_REAL"|"$MNT_REAL"/*) _pids="$_pids $_pid" ;;
        esac
    done
    echo "$_pids"
}

kill_root_procs() {
    _k="$(root_pids)"
    [ -n "$_k" ] || return 0
    log "killing processes inside $MNT:$_k"
    # shellcheck disable=SC2086 # pid list
    $KILL -TERM $_k 2>/dev/null
    [ "$KILL_WAIT" -gt 0 ] 2>/dev/null && sleep "$KILL_WAIT"
    _k="$(root_pids)"
    if [ -n "$_k" ]; then
        log "still alive, SIGKILL:$_k"
        # shellcheck disable=SC2086
        $KILL -KILL $_k 2>/dev/null
    fi
    return 0
}

# Mounts we created inside the new root (fallback if /proc/mounts is
# unreadable), newest first.
NEWROOT_MOUNTS=""
ROOT_MOUNTED=0
SERVICES_STOPPED=0

track_mount() { NEWROOT_MOUNTS="$1
$NEWROOT_MOUNTS"; }

umount_one() {  # <mountpoint> [-d: also free its loop device]
    if [ "${2:-}" = -d ]; then
        umount -d "$1" 2>/dev/null && return 0
    else
        umount "$1" 2>/dev/null && return 0
    fi
    log "umount $1 failed, trying lazy"
    umount -l "$1" 2>/dev/null && return 0
    log "WARN: could not unmount $1"
    return 1
}

# Unmount everything below $MNT (ours and whatever stage 1 or services added:
# /run, /tmp, /dev/shm, /mnt/us, ...), newest first, then the image itself.
# The books image (kindling-docimg: an explicit losetup, mounted at
# <root>/mnt/storage/documents) is unmounted with -d so its loop device is
# freed. Only that mount: /mnt/storage and /mnt/us inside the root are
# stock's p4 loop (/dev/loop/0), which must stay attached.
unmount_root() {
    _list=""
    if [ -r "$PROC_MOUNTS" ]; then
        while read -r _dev _mp _rest; do
            case "$_mp" in
                "$MNT"/mnt/storage/documents|"$MNT_REAL"/mnt/storage/documents) _f=-d ;;
                *) _f=- ;;
            esac
            case "$_mp" in
                "$MNT"/*|"$MNT_REAL"/*) _list="$_f $_mp
$_list" ;;
            esac
        done <"$PROC_MOUNTS"
    else
        _list="$NEWROOT_MOUNTS"
    fi
    _old_ifs="$IFS"
    IFS='
'
    for _m in $_list; do
        case "$_m" in
            "-d "*) umount_one "${_m#-d }" -d ;;
            "- "*) umount_one "${_m#- }" ;;
            ?*) umount_one "$_m" ;;
        esac
    done
    IFS="$_old_ifs"
    NEWROOT_MOUNTS=""
    if [ "$ROOT_MOUNTED" = 1 ] || root_is_mounted; then
        sync 2>/dev/null
        if ! umount -d "$MNT" 2>/dev/null; then
            log "umount -d $MNT failed, trying lazy"
            umount -l "$MNT" 2>/dev/null || log "WARN: could not unmount $MNT"
        fi
        ROOT_MOUNTED=0
    fi
    return 0
}

stop_services() {
    SERVICES_STOPPED=1
    for _s in $SERVICES; do
        log "stop $_s"
        stop "$_s" >/dev/null 2>&1 || true
    done
    return 0
}

# Stock helpers that may outlive their jobs: wifid's wpa_supplicant (would
# fight ours for wlan0) and, only once the x job is really stopped (so
# x_monitor can't fire), Xorg and friends (they own the touchscreen/fb).
kill_stock_leftovers() {
    command -v killall >/dev/null 2>&1 || return 0
    _names="wpa_supplicant"
    case "$(status x 2>/dev/null)" in
        *stop/waiting*) _names="$_names Xorg awesome blanket" ;;
        '') ;;
        *) log "WARN: x job not stopped ($(status x 2>/dev/null)); leaving Xorg alone" ;;
    esac
    # shellcheck disable=SC2086
    killall -q $_names 2>/dev/null
    [ "$KILL_WAIT" -gt 0 ] 2>/dev/null && sleep "$KILL_WAIT"
    # shellcheck disable=SC2086
    killall -q -9 $_names 2>/dev/null
    return 0
}

start_services() {
    # Start in reverse order so framework (first in the list) starts last,
    # after the X server / helpers it depends on.
    _rev=""
    for _s in $SERVICES; do _rev="$_s $_rev"; done
    for _s in $_rev; do
        log "start $_s"
        start "$_s" >/dev/null 2>&1 || true
    done
    return 0
}

framework_running() {
    _st="$(status framework 2>/dev/null)"
    case "$_st" in
        *start/running*|*start/post-start*|*start/starting*|*start/pre-start*) return 0 ;;
    esac
    return 1
}

# ---- images and updates ---------------------------------------------------------
# Power was lost between the two renames of a rollback: only .bad and .old
# exist. Put .old back so we don't silently stay on stock forever.
recover_image() {
    [ -f "$IMAGE" ] && return 0
    [ -f "$IMAGE.new" ] && return 0
    [ -f "$IMAGE.old" ] || return 0
    if [ "$CHECK_ONLY" = 1 ]; then
        echo "CHECK NOTE: $IMAGE missing; $IMAGE.old will be restored at the next boot"
        return 0
    fi
    log "$IMAGE missing but $IMAGE.old present (interrupted rollback?): restoring it"
    mv -f "$IMAGE.old" "$IMAGE" 2>>"$LOG" || log "WARN: restoring $IMAGE.old failed"
    sync 2>/dev/null
    return 0
}

# The previous handoff installed an update (update.trial) and that boot never
# reached "boot good" (boot.attempts not cleared): go back to .old.
trial_check() {
    [ -f "$TRIAL" ] || return 0
    _n="$(read_attempts)"
    [ "$_n" -ge 1 ] || return 0
    if [ "$CHECK_ONLY" = 1 ]; then
        echo "CHECK NOTE: update trial failed (boot.attempts=$_n); next boot rolls back to $IMAGE.old"
        return 0
    fi
    if [ -f "$IMAGE.old" ]; then
        log "update trial failed (boot.attempts=$_n, update.trial present): $IMAGE -> $IMAGE.bad, $IMAGE.old -> $IMAGE"
        if mv -f "$IMAGE" "$IMAGE.bad" 2>>"$LOG"; then
            mv -f "$IMAGE.old" "$IMAGE" 2>>"$LOG" || log "WARN: trial rollback rename failed"
        else
            log "WARN: cannot move $IMAGE aside; trial rollback skipped"
        fi
    else
        log "update trial failed but no $IMAGE.old; keeping $IMAGE"
    fi
    rm -f "$TRIAL" 2>/dev/null
    sync 2>/dev/null
    return 0
}

# rootfs.ext3.new (uploaded by scripts/deploy.sh) -> rootfs.ext3, keeping the
# previous image as rootfs.ext3.old. Runs before the image is mounted. Any
# failure leaves a usable rootfs.ext3 in place (or none, which bails safely).
apply_update() {
    _new="$IMAGE.new"
    [ -f "$_new" ] || return 0
    if [ "$CHECK_ONLY" = 1 ]; then
        log "pending update $_new present (not applied in --check)"
        echo "CHECK NOTE: pending update $_new will be applied at the next boot"
        return 0
    fi
    log "applying update: $_new -> $IMAGE"
    if [ -f "$IMAGE" ]; then
        if ! mv -f "$IMAGE" "$IMAGE.old" 2>>"$LOG"; then
            log "WARN: cannot move $IMAGE aside; update not applied"
            return 0
        fi
    fi
    if mv -f "$_new" "$IMAGE" 2>>"$LOG"; then
        UPDATED=1
        # A fresh image gets a fresh counter; update.trial makes the next
        # handoff roll back if this image never reaches "boot good".
        rm -f "$ATTEMPTS" 2>/dev/null
        echo "$IMAGE" >"$TRIAL" 2>/dev/null || log "WARN: could not write $TRIAL"
        log "update applied (previous image kept as $IMAGE.old; on trial)"
    else
        log "WARN: cannot rename $_new; restoring previous image"
        [ -f "$IMAGE.old" ] && mv -f "$IMAGE.old" "$IMAGE" 2>>"$LOG"
    fi
    sync 2>/dev/null
    return 0
}

# The just-installed update does not mount: put the previous image back.
rollback_update() {
    [ "$UPDATED" = 1 ] || return 0
    rm -f "$TRIAL" 2>/dev/null
    [ -f "$IMAGE.old" ] || { log "update failed and no $IMAGE.old to roll back to"; return 0; }
    log "rolling back: $IMAGE -> $IMAGE.bad, $IMAGE.old -> $IMAGE"
    mv -f "$IMAGE" "$IMAGE.bad" 2>>"$LOG"
    mv -f "$IMAGE.old" "$IMAGE" 2>>"$LOG" || log "WARN: rollback rename failed"
    UPDATED=0
    sync 2>/dev/null
    return 0
}

# A loop device must be free for mount -o loop. Stock binds several (0, 2-7
# on FW 5.12); with max_loop=8 that leaves one. If /sys shows every loop
# device bound, say so clearly and stay on stock (we never create nodes).
loop_available() {
    _any=0
    _busy=""
    for _d in "$SYSFS"/block/loop*; do
        [ -d "$_d" ] || continue
        _any=1
        if [ -e "$_d/loop/backing_file" ]; then
            _busy="$_busy ${_d##*/}"
        else
            return 0
        fi
    done
    [ "$_any" = 0 ] && return 0   # can't tell; let mount try
    log "no free loop device (all bound:$_busy)"
    return 1
}

# Stock /sbin/e2fsck (e2fsprogs 1.41.10) in preen mode before every mount:
# replays the journal and fixes the trivial stuff. rc >= 4 means errors left
# (or features it doesn't know): don't touch the image, stay on stock.
# The Kindle clock can be behind the image's timestamps (RTC reset, image
# built on a host): without broken_system_clock, 1.41.10 then stops with
# "last write time is in the future ... RUN fsck MANUALLY" (rc 4), verified
# with the stock binary. Our own config file, via E2FSCK_CONFIG, avoids
# touching /etc on p1.
fsck_image() {
    if [ ! -x "$E2FSCK" ]; then
        log "WARN: $E2FSCK not found; mounting without a check"
        splash_step e2fsck skipped
        return 0
    fi
    _conf="$RUNDIR/e2fsck.conf"
    printf '[options]\n\tbroken_system_clock = 1\n' >"$_conf" 2>/dev/null ||
        log "WARN: cannot write $_conf"
    # Early mode (re-review N7): once phase 1 stops waiting (HOOK_T0 +
    # EARLY_WAIT) stock boots and this check is useless, so don't let it go
    # on writing the image on p4 while stock comes up: SIGKILL it then (rc
    # 137 -> stock, the bridge path redoes the check; see handoff). The
    # mount after a finished e2fsck has no journal left to replay.
    _fwrap=""
    if [ "$EARLY" = 1 ] && [ -n "$IC_TIMEOUT" ] && [ -n "$HOOK_T0" ]; then
        _fnow="$(uptime_secs)"
        if [ -n "$_fnow" ]; then
            _fleft=$((HOOK_T0 + EARLY_WAIT + 1 - _fnow))
            [ "$_fleft" -ge 1 ] || _fleft=1
            _fwrap="$IC_TIMEOUT -t $_fleft -s KILL"
        fi
    fi
    log "e2fsck -p $IMAGE${_fwrap:+ (killed after ${_fleft}s, when the hook stops waiting)}"
    # shellcheck disable=SC2086 # _fwrap is empty or several words
    E2FSCK_CONFIG="$_conf" $_fwrap "$E2FSCK" -p "$IMAGE" >>"$LOG" 2>&1 </dev/null
    _rc=$?
    log "e2fsck rc=$_rc"
    case "$_rc" in 0) splash_step e2fsck clean ;; [123]) splash_step e2fsck fixed ;; esac
    [ "$_rc" -lt 4 ]
}

# ---- early mode (kindling-early.conf) ---------------------------------------------
# Short sleeps for the polling loops: busybox usleep (stock has it), else 1 s.
# The busybox timeout that bounds every initctl call (ic).
early_init() {
    if usleep 0 >/dev/null 2>&1; then NAPS_PER_SEC=5; else NAPS_PER_SEC=1; fi
    IC_TIMEOUT="$(command -v timeout 2>/dev/null)"
}
nap() {
    if [ "$NAPS_PER_SEC" = 5 ]; then usleep 200000 2>/dev/null || sleep 1; else sleep 1; fi
}

# past DEADLINE: 0 once /proc/uptime has reached DEADLINE (whole seconds).
# An unknown uptime or deadline counts as "not yet"; every loop that uses it
# also has an iteration cap as a backstop.
past() {
    [ -n "$1" ] || return 1
    _pn="$(uptime_secs)"
    [ -n "$_pn" ] && [ "$_pn" -ge "$1" ]
}

# deadline SECS: uptime SECS from now (empty if the uptime is unknown).
deadline() {
    _dn="$(uptime_secs)"
    [ -n "$_dn" ] && echo $((_dn + $1))
}

# Atomic one-line messages between phase 1 and the handoff (tmpfs: rename
# is atomic, so the reader never sees a half-written line).
early_put() {
    printf '%s\n' "$2" >"$1.$$" 2>/dev/null && mv -f "$1.$$" "$1" 2>/dev/null
}
early_get() {
    _eg=""
    [ -s "$1" ] && read -r _eg <"$1" 2>/dev/null
    printf '%s' "$_eg"
}

# Early stay-on-stock decision in phase 1 (USB, OTA, FAT): keep the bridge
# path from switching later in this boot (the lock is what it checks).
early_decided() {
    [ "$EARLY" = 1 ] || return 0
    mkdir -p "$RUNDIR" 2>/dev/null && echo "early: stayed on stock ($1)" >"$LOCK" 2>/dev/null
    return 0
}

# Early mode: an initctl call (status/stop/start) that cannot hang us: a
# stalled upstart costs at most IC_LIMIT s per call (re-review N1). busybox
# 1.28 timeout SIGKILLs the initctl process only; a request it had already
# sent may still be processed later (see early_stop_gate / early_late_stop).
ic() {
    if [ -n "$IC_TIMEOUT" ]; then
        "$IC_TIMEOUT" -t "$IC_LIMIT" -s KILL "$@" </dev/null
    else
        "$@" </dev/null
    fi
}

gate_status() { ic status "$GATE_JOB" 2>/dev/null; }

# ---- phase 1: runs inside the kindling-early task, so the gate job is held
# for exactly as long as this process lives. Never returns.
early_hold_gate() {
    _dl=""
    [ -n "$EARLY_T0" ] && _dl=$((EARLY_T0 + EARLY_WAIT))
    _i=0
    _cap=$(( (EARLY_WAIT + 1) * NAPS_PER_SEC ))
    while :; do
        case "$(early_get "$REQUEST")" in
            ready*)
                early_stop_gate
                exit 0 ;;
            stock*)
                early_put "$ANSWER" "released stock"
                log "early: the handoff chose stock; releasing $GATE_JOB"
                exit 0 ;;
        esac
        if past "$_dl" || [ "$_i" -ge "$_cap" ]; then
            early_put "$ANSWER" "released timeout"
            log "early: no request from the handoff within ${EARLY_WAIT}s; releasing $GATE_JOB, stock boots this time"
            exit 0
        fi
        nap
        _i=$((_i + 1))
    done
}

# Phase 1, request "ready": stop the gate job while THIS process holds it, so
# the stop can only hit a held job (start/starting -> goal stop: its pre-start
# never runs and "started system_setup" is never emitted). Confirm the goal
# changed, answer, return (the caller exits, which releases the gate).
early_stop_gate() {
    # N5: a transient initctl failure must not read as "not held": retry
    # for about 1 s (NAPS_PER_SEC naps; the 2 s deadline, whole seconds, is
    # only the backstop for slow calls).
    _st="$(gate_status)"
    _dl="$(deadline 2)"
    _i=0
    while [ -z "$_st" ] && [ "$_i" -lt "$NAPS_PER_SEC" ] && ! past "$_dl"; do
        nap
        _i=$((_i + 1))
        _st="$(gate_status)"
    done
    case "$_st" in
        *start/starting*) ;;
        '') early_put "$ANSWER" "released no-status"
            log "early: status of $GATE_JOB unavailable (initctl failed for ~1 s); not stopping it, stock boots"
            return 0 ;;
        *)  early_put "$ANSWER" "released not-held $_st"
            log "early: $GATE_JOB is '$_st' although this hook should hold it (upstart did not block it?); not stopping it"
            return 0 ;;
    esac
    # N1: the stop, its confirmation and the answer must all happen before
    # the hook's SIGKILL. A stop cut short by that kill can be processed by
    # upstart after the handoff saw goal start and decided "stock" (then
    # neither OS comes up). From here on at most: the stop (IC_LIMIT), the
    # confirmation loop (EARLY_CONFIRM + 1 for whole-second deadlines, plus
    # one last status call: IC_LIMIT), two log lines and the answer. The
    # extra 4 s cover those, and the hook's timer having started a little
    # before EARLY_T0 (the shell's start, the grep of this file).
    _need=$((2 * IC_LIMIT + EARLY_CONFIRM + 5))
    if [ -n "$EARLY_T0" ] && past $((EARLY_T0 + HOOK_LIMIT - _need)); then
        early_put "$ANSWER" "released late"
        log "early: less than ${_need}s left before the hook's ${HOOK_LIMIT}s kill (fired at up=$EARLY_T0, now up=$(uptime_secs)); not stopping $GATE_JOB, stock boots"
        return 0
    fi
    ic stop --no-wait "$GATE_JOB" >/dev/null 2>&1
    _rc=$?
    log "early: hook: stop --no-wait $GATE_JOB (rc=$_rc) while holding it"
    # rc != 0 can still mean "goal already stop" (AlreadyStopped): trust status.
    # rc 137: initctl killed after IC_LIMIT s (upstart stalled); the request
    # may still be processed later, the handoff watches for that.
    _dl="$(deadline "$EARLY_CONFIRM")"
    _i=0
    _cap=$(( (EARLY_CONFIRM + 1) * NAPS_PER_SEC ))
    _seen=""
    while :; do
        _st="$(gate_status)"
        [ -n "$_st" ] && _seen="$_st"
        case "$_st" in
            *stop/starting*)
                early_put "$ANSWER" "stopped rc=$_rc $_st"
                log "early: $GATE_JOB is '$_st' (held, goal stop); releasing it: the Amazon UI stack will not start"
                return 0 ;;
            *stop/*)
                # Goal stop, but no longer held although we still run.
                early_put "$ANSWER" "stopped rc=$_rc $_st"
                log "WARN: early: $GATE_JOB is '$_st' while this hook still runs (upstart did not hold it); the handoff checks the stack"
                return 0 ;;
        esac
        if past "$_dl" || [ "$_i" -ge "$_cap" ]; then break; fi
        nap
        _i=$((_i + 1))
    done
    early_put "$ANSWER" "unconfirmed rc=$_rc ${_seen:-none}"
    log "early: stop of $GATE_JOB not confirmed (rc=$_rc, status: ${_seen:-none}); releasing it, the handoff checks the outcome"
    return 0
}

# ---- handoff side --------------------------------------------------------------
# Phase 1's PID and start time, written before it spawned us.
early_hook_read() {
    HOOK_PID=""
    HOOK_T0=""
    [ -s "$HOOK_FILE" ] || return 1
    read -r HOOK_PID HOOK_T0 _rest <"$HOOK_FILE" 2>/dev/null
    case "$HOOK_PID" in ''|*[!0-9]*) HOOK_PID=""; return 1 ;; esac
    case "$HOOK_T0" in *[!0-9]*) HOOK_T0="" ;; esac
    return 0
}

# Phase 1 still runs (so the gate job is still held). Builtin kill, not $KILL.
early_hook_alive() {
    [ -n "$HOOK_PID" ] && kill -0 "$HOOK_PID" 2>/dev/null
}

# Phase 1 still waits for us: alive and not answered yet.
early_hook_waiting() {
    [ -s "$ANSWER" ] && return 1
    early_hook_alive
}

# Hard upper bound on phase 1's life (its SIGKILL), plus a margin.
early_hook_deadline() {
    if [ -n "$HOOK_T0" ]; then echo $((HOOK_T0 + HOOK_LIMIT + 5)); else deadline $((HOOK_LIMIT + 5)); fi
}

# F1: before anything slow or anything that writes p4 / mounts the image,
# make sure phase 1 is still holding the gate for us. If it stopped waiting
# (timeout, or gone), stock is already booting (volumd may export p4 any
# moment): leave at once, with the image unmounted and nothing counted.
early_check_hook() {
    [ "$EARLY" = 1 ] || return 0
    early_hook_waiting && return 0
    _a="$(early_get "$ANSWER")"
    EARLY_NO_RESTORE=1
    log "early: the hook stopped waiting (${_a:-hook gone without an answer}) before $1; stock boots this time"
    unmount_root
    exit 0
}

# Wait for phase 1's answer to "ready". Prints it (empty: phase 1 died
# without answering, e.g. SIGKILLed by the hook's timeout).
early_wait_answer() {
    _dl="$(early_hook_deadline)"
    _i=0
    _cap=$(( (HOOK_LIMIT + 6) * NAPS_PER_SEC ))
    while early_hook_waiting; do
        if past "$_dl" || [ "$_i" -ge "$_cap" ]; then break; fi
        nap
        _i=$((_i + 1))
    done
    early_get "$ANSWER"
}

# After the answer: wait for phase 1 to be gone (it exits right after
# answering; that releases the gate), then for the gate job to settle: goal
# start (stock is booting) or stop/waiting. Prints the last status seen
# (empty: status never answered).
early_gate_settle() {
    _dl="$(early_hook_deadline)"
    _i=0
    _cap=$(( (HOOK_LIMIT + 6) * NAPS_PER_SEC ))
    while early_hook_alive; do
        if past "$_dl" || [ "$_i" -ge "$_cap" ]; then break; fi
        nap
        _i=$((_i + 1))
    done
    _dl="$(deadline "$EARLY_SETTLE")"
    _i=0
    _cap=$(( (EARLY_SETTLE + 1) * NAPS_PER_SEC ))
    _last=""
    while :; do
        _s="$(gate_status)"
        [ -n "$_s" ] && _last="$_s"
        case "$_s" in
            *stop/waiting*) break ;;
            *start/*) early_hook_alive || break ;;   # goal start and nothing holds it
        esac
        if past "$_dl" || [ "$_i" -ge "$_cap" ]; then break; fi
        nap
        _i=$((_i + 1))
    done
    printf '%s' "$_last"
}

# 0 = a job that "started system_setup" starts is running: the Amazon UI
# stack started, so Code Kindling must not run next to it.
early_stack_started() {
    for _j in $EARLY_STACK_JOBS; do
        _js="$(ic status "$_j" 2>/dev/null)"
        case "$_js" in
            *start/*) WHY="$_js"; return 0 ;;
        esac
    done
    return 1
}

# EXIT trap of the early handoff: whatever happened, the waiting hook gets
# an answer, and a stock outcome we decided puts the stock splash back.
early_exit() {
    [ "$EARLY_OUTCOME" = go ] && return 0
    [ -s "$REQUEST" ] || early_put "$REQUEST" stock
    [ "$EARLY_NO_RESTORE" = 1 ] || early_splash_restore
    return 0
}

# Branding: kindling/splash.png (8-bit grayscale 758x1024, written by Code
# Kindling's kindling-early-splash at an earlier boot) via the stock eips,
# in the background so it never delays the checks. Its exit code goes to
# $EIPS_RC, so stage 1 is only told "already drawn" when it really was.
early_splash_show() {
    _png="$KDIR/splash.png"
    [ -s "$_png" ] || return 0
    command -v "$EIPS" >/dev/null 2>&1 || return 0
    if early_splash_on_screen "$_png"; then
        # Same state as after a successful eips: stage 1 is told the splash
        # is up (DU row updates only), and a stock outcome redraws Amazon's.
        log "early: $_png is already on screen (identical to $STOCK_SPLASH, drawn by the stock display job): no redraw"
        rm -f "$EIPS_RC" 2>/dev/null
        echo 0 >"$EIPS_RC"
        EIPS_PID=""
        EARLY_SPLASH=1
        return 0
    fi
    log "early: drawing $_png"
    rm -f "$EIPS_RC" 2>/dev/null
    ( "$EIPS" -f -g "$_png" </dev/null >/dev/null 2>&1; echo $? >"$EIPS_RC" ) </dev/null >/dev/null 2>&1 &
    EIPS_PID=$!
    EARLY_SPLASH=1
    return 0
}

# 0 = files $1 and $2 have the same bytes (cmp, else md5sum; neither: no).
same_bytes() {
    [ -s "$1" ] && [ -s "$2" ] || return 1
    if command -v "$CMP" >/dev/null 2>&1; then
        "$CMP" -s "$1" "$2"
        return
    fi
    command -v md5sum >/dev/null 2>&1 || return 1
    _m1="$(md5sum <"$1" 2>/dev/null | cut -d' ' -f1)"
    [ -n "$_m1" ] && [ "$_m1" = "$(md5sum <"$2" 2>/dev/null | cut -d' ' -f1)" ]
}

# 0 = $1 is a symlink to $2 (the very path, or resolving to the same file).
links_to() {
    [ -L "$1" ] || return 1
    [ "$(readlink "$1" 2>/dev/null)" = "$2" ] && return 0
    _l1="$(readlink -f "$1" 2>/dev/null)" || return 1
    [ -n "$_l1" ] && [ "$_l1" = "$(readlink -f "$2" 2>/dev/null)" ]
}

# 0 = the localized splash.png $1 is not a real override: on the device
# /var/local/eink/images/splash.png is a symlink to STOCK_SPLASH
# (docs/DEVICE-FACTS.md), so f_display draws p1's file through it. A copy
# with the same bytes shows the same picture too.
localized_is_stock() {
    links_to "$1" "$STOCK_SPLASH" || same_bytes "$1" "$STOCK_SPLASH"
}

# 0 = our splash $1 is on screen already: the stock display job drew p1's
# splash.png before the gate (system_setup waits for battery_ready, which
# waits for display_ready), and that file is byte-identical to ours
# (scripts/install-boot-splash.sh). Not
# if f_display drew a real localized /var/local/eink/images/splash.* instead
# (splash.png linking to p1's file does not count), nor
# with a charger connected: the stock battery job then may have put its
# low-battery screen (critbatt.png) over the splash and never redraws it
# (without a charger it powers off instead of reaching the gate).
early_splash_on_screen() {
    for _x in raw raw.gz; do
        [ -e "$VAR_LOCAL/eink/images/splash.$_x" ] && return 1
    done
    _x="$VAR_LOCAL/eink/images/splash.png"
    [ -e "$_x" ] && ! localized_is_stock "$_x" && return 1
    _why="$WHY"
    if usb_present; then WHY="$_why"; return 1; fi
    WHY="$_why"
    same_bytes "$1" "$STOCK_SPLASH"
}

# Wait (at most $1 s) for our eips to finish; 0 = it drew the splash.
early_splash_done() {
    [ "$EARLY_SPLASH" = 1 ] || return 1
    _w=0
    while [ ! -s "$EIPS_RC" ] && [ "$_w" -lt $(($1 * NAPS_PER_SEC)) ]; do
        nap
        _w=$((_w + 1))
    done
    [ "$(cat "$EIPS_RC" 2>/dev/null)" = 0 ]
}

# Put the stock splash back. Never blocks: a stuck eips must not hold up
# the stock boot (bounded wait for our own eips, the redraw in background).
early_splash_restore() {
    [ "$EARLY_SPLASH" = 1 ] || return 0
    early_splash_done 5
    EARLY_SPLASH=0
    # Same choice as the stock f_display: a localized screen in /var/local
    # first, unless it is just a link to STOCK_SPLASH (as on the device).
    # scripts/install-boot-splash.sh puts our splash in STOCK_SPLASH's
    # place and keeps Amazon's as splash.png.amazon: prefer that one, so a
    # stock boot still looks stock.
    _png="$VAR_LOCAL/eink/images/splash.png"
    if [ ! -s "$_png" ] || localized_is_stock "$_png"; then
        _png="$STOCK_SPLASH.amazon"
        [ -s "$_png" ] || _png="$STOCK_SPLASH"
    fi
    [ -s "$_png" ] || return 0
    log "early: restoring the stock splash ($_png)"
    "$EIPS" -f -g "$_png" </dev/null >/dev/null 2>&1 &
    return 0
}

# Stock system.conf sets cpu0 to "performance" for the boot, and
# home_wait.conf (start on dbus_ready, i.e. below system_setup) puts it back
# to "ondemand" once Home is up. In early mode home_wait never runs, so do
# its job, a little after Code Kindling's own boot (only if still performance).
early_governor() {
    _gov="$SYSFS/devices/system/cpu/cpu0/cpufreq/scaling_governor"
    [ -w "$_gov" ] || return 0
    log "early: cpu0 governor -> ondemand in ${GOVERNOR_DELAY}s (stock home_wait does not run)"
    (
        [ "$GOVERNOR_DELAY" -gt 0 ] 2>/dev/null && sleep "$GOVERNOR_DELAY"
        [ "$(cat "$_gov" 2>/dev/null)" = performance ] && echo ondemand >"$_gov"
    ) </dev/null >/dev/null 2>&1 &
    return 0
}

# Stock is booting and nothing of ours took effect (the gate job's goal is
# start): unmount, put the counter back. $1 = keep|drop: drop the lock only
# when early mode itself cannot work here, so the bridge path (framework_ready)
# switches this boot instead. $2 = restore|keep: keep the counter when phase 1
# died after "ready" without answering (not a clean "no", so it counts as a
# failed attempt: repeats trip the 3-strike guard). Called ONLY after the
# gate job was seen with goal start.
early_undo() {
    _lk="$1"
    _cnt="$2"
    shift 2
    EARLY_OUTCOME=stock
    SERVICES_STOPPED=0
    unmount_root
    if [ "$_cnt" = keep ]; then
        log "early: $*; stock boots this time (boot.attempts kept at $_n)"
    else
        log "early: $*; stock boots this time (boot.attempts back to ${_prev:-0})"
        if [ "${_prev:-0}" -gt 0 ] 2>/dev/null; then
            write_attempts "$_prev"
        else
            rm -f "$ATTEMPTS" 2>/dev/null
            sync 2>/dev/null
        fi
    fi
    if [ "$_lk" = drop ]; then
        rm -f "$LOCK" 2>/dev/null
        log "early: lock dropped; the bridge path (framework_ready) will try this boot"
    fi
    exit 0
}

# Last resort after the gate job may have been stopped: reboot -f into a
# clean boot (the counter is kept, so repeated failures trip the guard).
# Never while an OTA runs.
early_reboot() {
    if ota_job_running; then
        log "$1, but an OTA is running ($WHY): NOT rebooting"
        return 0
    fi
    log "$1; rebooting (boot.attempts guards against loops)"
    sync 2>/dev/null
    reboot -f
    return 0
}

# The gate job settled with goal start ($1), but phase 1 sent a stop (or died
# after "ready" without answering, maybe with its stop in flight). A stop cut
# short by a SIGKILL or a stalled upstart can still be processed after this
# decision (re-review N1, case x1b): system_setup then goes to stop/waiting
# next to a half-started stack (dbus stopped, no devcap_ready), and neither
# OS comes up. So, image unmounted, watch the gate EARLY_SETTLE s more: a
# late stop/* -> bail (reboot -f if the stack started, else resume stock).
# Otherwise undo. Lock and counter are KEPT when the stop may still be in
# flight: phase 1 died without answering, or its stop was killed by our
# timeout (rc 137: upstart may hold the request). After a clear answer (the
# stop was processed, yet goal start) early mode does not work here: lock
# dropped, counter back, the bridge path tries this boot.
early_late_stop() {
    unmount_root
    [ "$EARLY_NO_RESTORE" = 1 ] || early_splash_restore
    log "early: $GATE_JOB is '$1' after the hook's answer '${_ans:-nothing (hook gone)}'; watching ${EARLY_SETTLE}s for a stop that lands late"
    _ldl="$(deadline "$EARLY_SETTLE")"
    _li=0
    _lcap=$(( (EARLY_SETTLE + 1) * NAPS_PER_SEC ))
    while :; do
        if past "$_ldl" || [ "$_li" -ge "$_lcap" ]; then break; fi
        nap
        _li=$((_li + 1))
        _ls="$(gate_status)"
        case "$_ls" in
            *stop/*)
                SERVICES_STOPPED=1
                early_stack_started && EARLY_REBOOT=1
                bail "late stop: $GATE_JOB went from '$1' to '$_ls' after the decision (hook: '${_ans:-gone}')" ;;
        esac
    done
    case "$_ans" in
        '') early_undo keep keep "$GATE_JOB is '$1' and the hook died after 'ready' without answering (no late stop within ${EARLY_SETTLE}s)" ;;
        unconfirmed\ rc=137*)
            early_undo keep keep "$GATE_JOB is '$1'; the hook's stop was cut off (upstart stalled: '$_ans'), no late stop within ${EARLY_SETTLE}s" ;;
    esac
    early_undo drop restore "$GATE_JOB is '$1' (goal start) after the hook's answer '$_ans': early mode does not work here"
}

# Point of no return in early mode (replaces stop_services): count the
# attempt, ask phase 1 (which holds the gate) to stop the gate job, then let
# the settled state of the gate job decide (see EARLY MODE at the top).
early_take_gate() {
    early_check_hook "the point of no return"
    _prev="$(read_attempts)"
    _n=$((_prev + 1))
    write_attempts "$_n" || bail "cannot record boot attempt (refusing to risk a boot loop)"
    log "boot attempt $_n/$MAX_ATTEMPTS"
    ORIG_HOSTNAME="$(hostname 2>/dev/null)"
    early_put "$REQUEST" ready
    log "early: ready; the hook stops $GATE_JOB itself while it holds it"
    _ans="$(early_wait_answer)"
    log "early: hook answered '${_ans:-nothing (hook gone)}'"
    _kind="${_ans%% *}"
    case "$_ans" in released\ timeout*|released\ not-held*|'') EARLY_NO_RESTORE=1 ;; esac
    _st="$(early_gate_settle)"
    case "$_st" in
        *start/*)
            # Phase 1 never sent a stop ("released ..."): nothing can land late.
            case "$_ans" in
                released\ not-held*|released\ no-status*)
                    early_undo drop restore "$GATE_JOB is '$_st' (goal start) after the hook's answer '$_ans': early mode does not work here" ;;
                released*)
                    early_undo keep restore "$GATE_JOB is '$_st': the hook did not stop it ($_ans)" ;;
            esac
            # "stopped ...", "unconfirmed ..." or nothing (phase 1 gone).
            early_late_stop "$_st" ;;
        *stop/*)
            if early_stack_started; then
                SERVICES_STOPPED=1
                EARLY_REBOOT=1
                bail "Amazon UI stack started ($WHY) although $GATE_JOB is '$_st'; not running Code Kindling next to it"
            fi
            case "$_st" in
                *stop/waiting*) ;;
                *) log "WARN: early: $GATE_JOB still '$_st' after ${EARLY_SETTLE}s; its goal is stop, continuing" ;;
            esac ;;
        *)
            # status never answered after phase 1 let go.
            case "$_kind" in
                released) early_undo keep restore "status of $GATE_JOB unknown, but the hook never stopped it ($_ans)" ;;
            esac
            SERVICES_STOPPED=1
            bail "state of $GATE_JOB unknown after the stop (hook: '${_ans:-gone}'; no status for ${EARLY_SETTLE}s)" ;;
    esac
    SERVICES_STOPPED=1
    EARLY_OUTCOME=go
    log "early: $GATE_JOB is '$_st'; Amazon UI stack held off"
    return 0
}

# ---- failure / success exits ------------------------------------------------------
# Nothing stopped yet, nothing wrong with the image: just go back to stock.
stay_stock() {
    log "staying on stock: $*"
    [ "$CHECK_ONLY" = 1 ] && echo "CHECK NOTE: $*"
    unmount_root
    exit 0
}

# Called on every failure path in the handoff. Always exits 0.
bail() {
    log "ABORT: $*"
    [ "$CHECK_ONLY" = 1 ] && echo "CHECK FAILED: $*"
    if [ "$SERVICES_STOPPED" = 1 ]; then
        kill_root_procs
        unmount_root
        if [ -n "$ORIG_HOSTNAME" ]; then
            hostname "$ORIG_HOSTNAME" 2>/dev/null || log "WARN: could not restore hostname"
        fi
        if [ "$EARLY" = 1 ]; then
            # The gate job may have been stopped: this must end with stock
            # resumed or a reboot, never with neither OS (the counter stays).
            EARLY_OUTCOME=stock
            if [ "$EARLY_REBOOT" = 1 ]; then
                # Jobs below the gate already run: start --no-wait would not
                # bring their dependants (dbus) back. A clean boot does.
                early_reboot "early: the stock stack is half started"
                exit 0
            fi
            # Nothing of the Amazon UI stack ever ran: just let upstart go on
            # from where the hook held it. Starting jobs by hand here would
            # start them out of order; upstart starts them itself.
            log "early: resuming the stock boot (start --no-wait $GATE_JOB)"
            ic start --no-wait "$GATE_JOB" >/dev/null 2>&1
            _rc=$?
            early_splash_restore
            _dl="$(deadline "$EARLY_SETTLE")"
            _i=0
            _cap=$(( (EARLY_SETTLE + 1) * NAPS_PER_SEC ))
            _st=""
            while :; do
                _s="$(gate_status)"
                [ -n "$_s" ] && _st="$_s"
                case "$_s" in *start/*) break ;; esac
                if past "$_dl" || [ "$_i" -ge "$_cap" ]; then break; fi
                nap
                _i=$((_i + 1))
            done
            case "$_st" in
                *start/*) log "stock boot resumed ($GATE_JOB: $_st)" ;;
                '') if [ "$_rc" = 0 ]; then
                        log "status of $GATE_JOB unknown, but start returned 0: trusting it, stock boot resumes"
                    else
                        early_reboot "$GATE_JOB did not start (start rc=$_rc, no status)"
                    fi ;;
                *)  early_reboot "$GATE_JOB did not start (start rc=$_rc, status: $_st)" ;;
            esac
            exit 0
        fi
        log "services were stopped; restarting stock services"
        start_services
        if framework_running; then
            log "stock framework is running again"
        elif ota_job_running; then
            log "framework did not come back, but an OTA is running ($WHY): NOT rebooting"
        else
            log "framework did not come back; rebooting (boot.attempts guards against loops)"
            sync 2>/dev/null
            reboot -f
            # If reboot somehow returns, there's nothing else we can do.
        fi
    else
        unmount_root
        # A freshly applied update that fails before stock is touched (does
        # not mount, lacks runit stages, ...) is rolled back.
        rollback_update
    fi
    exit 0
}

# After stage 3 (or stage 2, if there is no stage 3): clean up from outside
# the chroot and reboot / power off.
finish() {
    _action=reboot
    [ -e "$MNT/run/runit/poweroff" ] && _action=poweroff
    log "supervisor: shutting down ($_action)"
    kill_root_procs
    unmount_root
    # An OTA rewriting p1 must never be cut short.
    while ota_job_running; do
        log "OTA running ($WHY); waiting before $_action"
        sleep 10
    done
    log "supervisor: remounting $STORAGE_SRC read-only, then $_action -f"
    # Drop our own fd on the log file (stdio of the detached copy points at
    # it), otherwise the FAT remount fails with EBUSY.
    exec </dev/null >/dev/null 2>&1
    sync 2>/dev/null
    if ! mount -o remount,ro "$STORAGE_SRC"; then
        log "WARN: remount,ro $STORAGE_SRC failed"
    fi
    if [ "$STORAGE_SRC" != "$BASEUS" ] && is_mounted "$BASEUS"; then
        mount -o remount,ro "$BASEUS" || log "WARN: remount,ro $BASEUS failed"
    fi
    sync 2>/dev/null
    "$_action" -f || reboot -f
    exit 0
}

# ---- phase 1: quick checks, inside the bridge pre-start ---------------------
precheck() {
    # Early mode: the gate is held from now on; deadlines count from here,
    # and every initctl call (status ota-update, ...) is bounded (N1).
    if [ "$EARLY" = 1 ]; then
        EARLY_T0="$(uptime_secs)"
        early_init
    fi
    # Not mounted (USB mass storage) or no kindling dir: nothing to do, quietly.
    [ -d "$KDIR" ] || exit 0
    rotate_log
    [ "$EARLY" = 1 ] && log "early: hook fired ($GATE_JOB is starting; storage $US)"

    if [ ! -f "$FLAG" ]; then
        log "no boot.flag; continuing stock boot"
        exit 0
    fi

    if [ -f "$LOCK" ]; then
        log "already attempted this boot (lock $LOCK: $(head -n 1 "$LOCK" 2>/dev/null)); continuing stock boot"
        exit 0
    fi

    _n="$(read_attempts)"
    if [ "$_n" -ge "$MAX_ATTEMPTS" ]; then
        log "boot.attempts=$_n >= $MAX_ATTEMPTS: disabling Code Kindling (boot.flag -> boot.flag.disabled)"
        if mv -f "$FLAG" "$FLAG.disabled" 2>/dev/null; then
            rm -f "$ATTEMPTS" "$TRIAL" 2>/dev/null
        else
            # Could not rename. Delete the flag so we never loop.
            rm -f "$FLAG" 2>/dev/null || log "WARN: could not rename or remove boot.flag"
        fi
        sync 2>/dev/null
        exit 0
    fi

    if [ ! -f "$KDIR/rootfs.ext3" ] && [ ! -f "$KDIR/rootfs.ext3.new" ] && [ ! -f "$KDIR/rootfs.ext3.old" ]; then
        log "boot.flag present but $KDIR/rootfs.ext3 missing; continuing stock boot"
        exit 0
    fi

    if usb_escape; then
        log "USB/charger connected at boot ($WHY): staying on stock (escape hatch; create kindling/usb-escape.disabled to turn off)"
        early_decided "USB/charger connected"
        exit 0
    fi
    if ota_pending; then
        log "OTA pending or running ($WHY): staying on stock"
        early_decided "OTA pending or running"
        exit 0
    fi
    if [ "$EARLY" = 1 ] && userstore_suspect; then
        log "user partition suspect ($WHY): staying on stock (the stock framework deals with it; see docs/RECOVERY.md)"
        early_decided "user partition suspect"
        exit 0
    fi

    if ! mkdir -p "$RUNDIR" 2>/dev/null; then
        log "cannot create $RUNDIR; continuing stock boot"
        exit 0
    fi
    _who=bridge
    [ "$EARLY" = 1 ] && _who=early
    if ! echo "$_who" >"$LOCK" 2>/dev/null; then
        log "cannot create lock $LOCK; continuing stock boot"
        exit 0
    fi

    # Copy ourselves to tmpfs. sh reads scripts lazily, and /mnt/us (FUSE)
    # may go away while the handoff is running.
    _self="$RUNDIR/emergency.sh"
    if ! cp -f "$0" "$_self" 2>/dev/null; then
        log "cannot copy $0 to $_self; continuing stock boot"
        exit 0
    fi

    # Early mode: the handoff learns it from its second argument, and finds
    # the process that holds the gate (us) in $HOOK_FILE.
    _mode=""
    if [ "$EARLY" = 1 ]; then
        _mode="--early"
        rm -f "$REQUEST" "$ANSWER" 2>/dev/null
        if ! early_put "$HOOK_FILE" "$$ $EARLY_T0"; then
            log "cannot write $HOOK_FILE; continuing stock boot"
            exit 0
        fi
    fi
    if [ "$DETACH" = 1 ]; then
        log "spawning detached handoff"
        # shellcheck disable=SC2086 # $_mode is empty or one word
        if command -v setsid >/dev/null 2>&1; then
            setsid "$SH" "$_self" --handoff $_mode </dev/null >>"$LOG" 2>&1 &
        elif command -v nohup >/dev/null 2>&1; then
            nohup "$SH" "$_self" --handoff $_mode </dev/null >>"$LOG" 2>&1 &
        else
            # handoff ignores HUP/TERM itself.
            "$SH" "$_self" --handoff $_mode </dev/null >>"$LOG" 2>&1 &
        fi
        [ "$EARLY" = 1 ] && early_hold_gate
        exit 0
    fi
    if [ "$EARLY" = 1 ]; then
        # Tests: same protocol, the handoff just isn't detached (it keeps our
        # stdout, so the test harness can wait for it).
        log "running handoff in the background (KINDLING_DETACH=$DETACH)"
        "$SH" "$_self" --handoff --early </dev/null &
        early_hold_gate
    fi
    log "running handoff inline (KINDLING_DETACH=$DETACH)"
    "$SH" "$_self" --handoff
    exit 0
}

# ---- phase 2: detached handoff ---------------------------------------------
handoff() {
    # We may outlive the bridge job, so ignore hangups and stray TERMs from
    # upstart tearing down the job. reboot -f is still available to us.
    trap '' HUP TERM
    if [ "$EARLY" = 1 ]; then
        # The hook waits for a request: every exit before "go" says "stock".
        trap 'early_exit' EXIT
        early_init
        if ! early_hook_read; then
            # Not spawned by phase 1 (or its file is gone): nobody holds the
            # gate for us, so there is nothing to take over.
            EARLY_NO_RESTORE=1
            log "early: no hook process recorded in $HOOK_FILE; staying on stock"
            exit 0
        fi
    fi
    # Never keep a cwd on p4 (it would block the read-only remount at the end).
    cd / 2>/dev/null

    # The bridge path lets the freshly started stock UI settle first; in
    # early mode there is nothing to settle (and the hook is waiting).
    if [ "$CHECK_ONLY" != 1 ] && [ "$EARLY" != 1 ]; then
        [ "$SETTLE" -gt 0 ] 2>/dev/null && sleep "$SETTLE"
    fi

    # Re-check: things may have changed during the settle delay (USB plugged).
    if [ "$CHECK_ONLY" != 1 ]; then
        [ -f "$FLAG" ] || { log "boot.flag vanished; abort"; exit 0; }
        if usb_escape; then log "USB/charger connected ($WHY): staying on stock"; exit 0; fi
        if ota_pending; then log "OTA pending or running ($WHY): staying on stock"; exit 0; fi
        if [ "$EARLY" = 1 ] && userstore_suspect; then log "user partition suspect ($WHY): staying on stock"; exit 0; fi
    fi
    # F1: the hook may have given up already (slow start): don't draw over
    # the stock boot, don't touch the image.
    early_check_hook "drawing the splash"

    # Pick the storage path: raw vfat if available, else the FUSE view.
    if is_mounted "$BASEUS" && { [ -f "$BASEUS/kindling/rootfs.ext3" ] ||
            [ -f "$BASEUS/kindling/rootfs.ext3.new" ] || [ -f "$BASEUS/kindling/rootfs.ext3.old" ]; }; then
        STORAGE_SRC="$BASEUS"
    else
        STORAGE_SRC="$US"
    fi
    IMAGE="$STORAGE_SRC/kindling/rootfs.ext3"
    log "handoff: image=$IMAGE storage=$STORAGE_SRC mnt=$MNT"
    # From now on use the same storage path for everything (log, counter, flag),
    # so they keep working if the FUSE /mnt/us goes away when jobs stop.
    [ "$STORAGE_SRC" != "$US" ] && set_kdir "$STORAGE_SRC"
    splash_step storage ok
    [ "$EARLY" = 1 ] && early_splash_show

    early_check_hook "the image checks"
    recover_image
    trial_check
    apply_update
    [ -f "$IMAGE" ] || bail "image $IMAGE missing"
    splash_step rootfs ok

    if ! mkdir -p "$MNT" 2>/dev/null; then
        bail "cannot mkdir $MNT"
    fi
    resolve_mnt
    if root_is_mounted; then
        # Not ours: don't let bail unmount it.
        log "ABORT: $MNT already mounted (stale attempt?)"
        [ "$CHECK_ONLY" = 1 ] && echo "CHECK FAILED: $MNT already mounted"
        exit 0
    fi

    loop_available || bail "no free loop device for $IMAGE"
    early_check_hook "e2fsck"
    if ! fsck_image; then
        # Killed at the end of the hook's wait (N7): not the image's fault, so
        # leave like F1 does (no rollback of a fresh update, nothing counted).
        # But drop the lock: an e2fsck too slow for the early window (a full
        # check after an error) would be killed at every boot and never
        # finish; the bridge path (framework_ready) checks without a time
        # limit and switches this boot, as before early mode existed.
        if [ "$EARLY" = 1 ] && [ -n "$_fwrap" ] && [ "$_rc" = 137 ]; then
            early_hook_waiting || EARLY_NO_RESTORE=1
            unmount_root
            rm -f "$LOCK" 2>/dev/null
            log "early: e2fsck was still running when the hook stopped waiting (killed, rc=137); stock boots, lock dropped: the bridge path (framework_ready) checks the image without a time limit this boot"
            exit 0
        fi
        bail "e2fsck reported uncorrectable errors in $IMAGE (rc=$_rc)"
    fi

    early_check_hook "mounting the image"
    if ! mount -t ext3 -o loop,rw,noatime "$IMAGE" "$MNT" 2>>"$LOG"; then
        bail "loop mount of $IMAGE failed (corrupt image?)"
    fi
    ROOT_MOUNTED=1
    log "mounted rootfs at $MNT"

    for _f in /etc/runit/1 /etc/runit/2; do
        if [ ! -f "$MNT$_f" ] || [ ! -x "$MNT$_f" ]; then
            bail "$_f missing or not executable inside rootfs"
        fi
    done
    if [ ! -x "$MNT/bin/sh" ] && [ ! -L "$MNT/bin/sh" ]; then
        bail "/bin/sh missing inside rootfs"
    fi
    [ -x "$MNT/etc/runit/3" ] || log "WARN: /etc/runit/3 missing; supervisor will clean up after stage 2"

    # Pre-flight: can this kernel actually run the image's userspace?
    if ! in_root /bin/sh -c 'exit 0' >>"$LOG" 2>&1; then
        bail "pre-flight: /bin/sh inside the image does not run (libc/ABI?)"
    fi
    if [ -x "$MNT/usr/bin/kindling-launcher" ]; then
        _v="$(in_root /usr/bin/kindling-launcher --version 2>>"$LOG")" ||
            bail "pre-flight: kindling-launcher --version failed"
        log "pre-flight ok: $_v"
    else
        log "WARN: /usr/bin/kindling-launcher missing in the image"
    fi

    if [ "$CHECK_ONLY" = 1 ]; then
        log "CHECK OK: image checks, mounts, runs and has runit stages; unmounting (no services touched)"
        echo "CHECK OK: $IMAGE mounts, runs and has runit stages"
        unmount_root
        exit 0
    fi
    for _d in proc sys dev mnt/storage; do
        if [ ! -d "$MNT/$_d" ]; then
            mkdir -p "$MNT/$_d" 2>/dev/null || bail "mountpoint /$_d missing in rootfs"
        fi
    done

    # Last look before the point of no return (USB plugged / OTA started
    # during the checks above).
    if usb_escape; then stay_stock "USB/charger connected ($WHY)"; fi
    if ota_pending; then stay_stock "OTA pending or running ($WHY)"; fi
    if [ "$EARLY" = 1 ] && userstore_suspect; then stay_stock "user partition suspect ($WHY)"; fi

    # Point of no return for stock: count the attempt, then stop Amazon.
    if [ "$EARLY" = 1 ]; then
        # Early: none of the Amazon services exist yet; keep it that way by
        # stopping the job the hook is holding.
        early_take_gate
    else
        _n="$(read_attempts)"
        _n=$((_n + 1))
        write_attempts "$_n" || bail "cannot record boot attempt (refusing to risk a boot loop)"
        log "boot attempt $_n/$MAX_ATTEMPTS"

        ORIG_HOSTNAME="$(hostname 2>/dev/null)"
        stop_services
        kill_stock_leftovers
    fi
    splash_step amazon gone

    # Bind the kernel filesystems. Bind instead of --move: upstart (PID 1)
    # still lives in the old root and needs its /proc, /sys and /dev.
    for _src in /proc /sys /dev; do
        if mount -o bind "$_src" "$MNT$_src" 2>>"$LOG"; then
            track_mount "$MNT$_src"
        else
            bail "bind $_src failed"
        fi
    done
    if is_mounted /dev/pts && [ -d "$MNT/dev/pts" ]; then
        if mount -o bind /dev/pts "$MNT/dev/pts" 2>>"$LOG"; then
            track_mount "$MNT/dev/pts"
        else
            log "WARN: bind /dev/pts failed (non-fatal)"
        fi
    fi
    if mount -o bind "$STORAGE_SRC" "$MNT/mnt/storage" 2>>"$LOG"; then
        track_mount "$MNT/mnt/storage"
    else
        bail "bind $STORAGE_SRC -> /mnt/storage failed"
    fi

    run_stages "$_n"
}

in_root() {
    # Run a command inside the new root with a clean PATH. chroot is resolved
    # with the stock PATH first, so test stubs still apply.
    # KINDLING_SUPERVISED tells /etc/runit/3 to return to us instead of
    # rebooting itself. KINDLING_EARLY_SPLASH=1 tells stage 1 that our splash
    # is already on screen (no second full-screen flash).
    # IN_ROOT_WRAP: optional bounding prefix (timeout -t N -s KILL).
    _chroot="$(command -v chroot 2>/dev/null)"
    [ -n "$_chroot" ] || return 127
    # shellcheck disable=SC2086 # IN_ROOT_WRAP is empty or several words
    PATH="$NEWROOT_PATH" KINDLING_SUPERVISED=1 KINDLING_EARLY_SPLASH="$EARLY_SPLASH_DRAWN" \
        $IN_ROOT_WRAP "$_chroot" "$MNT" "$@"
}

run_stages() {
    _attempt="$1"
    echo "$$" >"$RUNDIR/supervisor.pid" 2>/dev/null

    if [ "$EARLY" = 1 ]; then
        # Tell stage 1 the splash is already up only if eips really drew it.
        early_splash_done 3 && EARLY_SPLASH_DRAWN=1
        # After the gate job was stopped nothing else brings stock back: a
        # hung stage 1 is killed and bail resumes stock (bridge mode: the
        # stock services were running a moment ago; unchanged).
        _to="$(command -v timeout 2>/dev/null)"
        [ -n "$_to" ] && IN_ROOT_WRAP="$_to -t $STAGE1_LIMIT -s KILL"
    fi
    log "runit stage 1"
    in_root /etc/runit/1 >>"$LOG" 2>&1
    _rc=$?
    IN_ROOT_WRAP=""
    if [ "$_rc" != 0 ]; then
        bail "runit stage 1 failed (rc=$_rc)"
    fi

    [ "$EARLY" = 1 ] && early_governor
    log "runit stage 2"
    _t0="$(uptime_secs)"
    # Stage 2 sends its own (service) output to tmpfs; only its first lines
    # land here.
    in_root /etc/runit/2 >>"$LOG" 2>&1
    _rc=$?
    _t1="$(uptime_secs)"
    log "runit stage 2 exited rc=$_rc (uptime ${_t0:-?}s -> ${_t1:-?}s)"

    # Only kindling-launcher's "boot good" clears the counter, and it needs
    # >= 60 s. Older images cleared it at the start of stage 2: if stage 2
    # died that quickly, put the counter back so a crash loop still trips
    # the guard.
    if [ -n "$_t0" ] && [ -n "$_t1" ] && [ $((_t1 - _t0)) -lt "$MIN_UPTIME" ]; then
        if [ "$(read_attempts)" -lt "$_attempt" ]; then
            log "stage 2 lived $((_t1 - _t0))s < ${MIN_UPTIME}s and the counter was cleared: restoring it"
            write_attempts "$_attempt"
        fi
    fi

    if [ -x "$MNT/etc/runit/3" ]; then
        log "runit stage 3"
        in_root /etc/runit/3 >>"$LOG" 2>&1
        log "runit stage 3 returned rc=$?"
    fi
    finish
}

# ---- entry -----------------------------------------------------------------
# --check: on-device dry run, safe to run by hand from a stock SSH shell.
#          e2fsck -p, mount, verify, pre-flight exec, unmount. Never stops
#          services, never touches boot.attempts, ignores boot.flag, the
#          lock, USB and OTA state.
# --early: run by /etc/upstart/kindling-early.conf on "starting system_setup"
#          (see EARLY MODE above). Without it (bridge, framework_ready):
#          the original flow.
CHECK_ONLY=0
case "${1:-}" in
    --handoff) if [ "${2:-}" = --early ]; then EARLY=1; early_use_base; fi
               handoff ;;
    --check)   CHECK_ONLY=1
               [ -n "${KINDLING_MNT:-}" ] || MNT="$RUNDIR/check-root"
               handoff ;;
    --early)   EARLY=1
               early_use_base
               precheck ;;
    *)         precheck ;;
esac
exit 0
