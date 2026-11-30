#!/bin/sh
# shellcheck shell=sh
#
# rehearse-early-gate.sh: rehearse the early boot hook's gate on a STOCK
# Kindle with two harmless dummy upstart jobs, before installing the real
# hook (scripts/install-early-boot.sh). No reboot; no real stock job is
# touched.
#
# The real hook relies on upstart 0.6.6 behaviour that no Amazon job on this
# firmware uses ("start on starting X" holding X; only NiLuJe's USBNetwork
# job usbnet-preinit does, with "start on starting volumd"). This runs exactly
# that, and the stop of a held job, on the real init, while stock is fully up
# and nothing is at risk:
#   kgt-target  a "gate" job like system_setup: pre-start only (plus a
#               post-start that logs, i.e. would-be "started"), NO "start on":
#               it only ever starts by hand
#   kgt-hook    a task with "start on starting kgt-target" that runs a waiter
#               under `/usr/bin/timeout -t HOLD -s KILL`, like kindling-early
# Tests (PASS/FAIL per line):
#   T0  busybox timeout -t 2 -s KILL kills the one PID it runs, rc 137
#   R0  a *.conf.tmp is ignored; the renamed *.conf is loaded by inotify
#   A   the holder holds the target in start/starting; released when it exits
#   B   stop --no-wait while held: returns at once, stop/starting, then
#       stop/waiting; pre-start/post-start never run (no "started")
#   C   start again after a held stop: the holder runs again (bail path)
#   D   the holder killed by its timeout releases the target (45 s bound)
#   E   the holder itself stops the target while holding it (the pattern
#       emergency.sh --early uses), then exits: stop/waiting, no pre-start
#   F   status never prints nothing during the stop transition
#
# The two .conf files are the only p1 change, made like the installer does
# (mntroot rw, copy as .tmp, mv, sync, mntroot ro). The device side runs
# DETACHED (setsid) from /tmp/kgt-rehearse.<pid>.sh with its output in
# /tmp/kgt-rehearse.<pid>.out (one pair per run, so a second upload never
# rewrites a script that is still being read), and always removes the dummy
# jobs and puts / back to read-only at the end, also when a test fails, when
# the ssh session drops (it does not depend on it), or on HUP/INT/TERM. If
# the connection drops, this script reconnects to collect the result;
# --cleanup removes leftovers by hand. One run at a time: the running device
# side holds /tmp/kgt-rehearse.lock (its PID inside); a second run or
# --cleanup refuses while that PID is a live rehearsal, and takes over a
# stale lock.
#
# Usage: scripts/rehearse-early-gate.sh [--dry-run] [--cleanup] [--only "T0 R0 A B C D E F"]
#                                       [--hold SECS] [--ip ADDR]
#   --hold SECS  the holder's timeout for test D (default 20; the hook uses 45)
# Env:   KINDLE_IP (default 192.168.15.244), KINDLE_USER, SSH_OPTS, DRY_RUN=1
# Exit:  0 all PASS and cleaned up; 1 some test FAILED; 2 result or cleanup
#        unknown, or another rehearsal still running on the device

HERE="$(cd "$(dirname "$0")" && pwd)"
# shellcheck source=scripts/lib/remote.sh
. "$HERE/lib/remote.sh"
# shellcheck source=scripts/lib/early-boot.sh
. "$HERE/lib/early-boot.sh"

# Test hooks (defaults are for the real device).
TIMEOUT_BIN="${REHEARSE_TIMEOUT:-/usr/bin/timeout}"
TICK_US="${REHEARSE_TICK_US:-1000000}"         # "let upstart act" pause
F_ROUNDS="${REHEARSE_F_ROUNDS:-3}"
F_CALLS="${REHEARSE_F_CALLS:-150}"
FOLLOW_SECS="${REHEARSE_FOLLOW_SECS:-400}"     # max wait for the device side
RETRIES="${REHEARSE_RETRIES:-36}"              # reconnect attempts after a drop
RETRY_SECS="${REHEARSE_RETRY_SECS:-5}"
HOLD=20
ONLY=""
MODE=run

usage() { sed -n '2,49p' "$0" | sed 's/^# \{0,1\}//'; exit "${1:-0}"; }

while [ $# -gt 0 ]; do
    case "$1" in
        --dry-run) DRY_RUN=1 ;;
        --cleanup) MODE=cleanup ;;
        --only)    [ $# -ge 2 ] || usage 1; ONLY="$2"; shift ;;
        --hold)    [ $# -ge 2 ] || usage 1; HOLD="$2"; shift ;;
        --ip)      [ $# -ge 2 ] || usage 1; KINDLE_IP="$2"; shift ;;
        -h|--help) usage 0 ;;
        *)         warn "unknown argument: $1"; usage 1 ;;
    esac
    shift
done
case "$HOLD" in ''|*[!0-9]*) die "--hold needs whole seconds" ;; esac
[ "$HOLD" -ge 2 ] || die "--hold must be at least 2"
for t in $ONLY; do
    case "$t" in T0|R0|A|B|C|D|E|F) ;; *) die "unknown test '$t' (T0 R0 A B C D E F)" ;; esac
done

# Per run (N4): busybox ash reads a script lazily, so rewriting the file of
# a run that is still going would make it go on from a shifted offset.
DEV_SCRIPT="$REMOTE_ROOT/tmp/kgt-rehearse.$$.sh"
DEV_OUT="$REMOTE_ROOT/tmp/kgt-rehearse.$$.out"

# ---- the device side ----------------------------------------------------------
# $1 = run | cleanup
device_script() {
    echo '#!/bin/sh'
    echo "# Code Kindling gate rehearsal (scripts/rehearse-early-gate.sh); safe to delete."
    early_prelude
    cat <<EOF
MODE=$1
HOLD=$HOLD
TO=$(squote "$TIMEOUT_BIN")
TICK=$TICK_US
ONLY=$(squote "$ONLY")
F_ROUNDS=$F_ROUNDS
F_CALLS=$F_CALLS
EOF
    cat <<'EOF'
T="$R/tmp"
CONF="$R/etc/upstart"
LOGF="$T/kgt.log"          # kgt-target's pre-start/post-start
HOOKF="$T/kgt.hook"        # kgt-hook and its waiter
GO="$T/kgt.go"             # waiter: exit (release the target)
SELFSTOP="$T/kgt.selfstop" # waiter: stop the target from inside, then exit
WAITPID="$T/kgt-wait.pid"
WAITER="$T/kgt-wait.sh"
LOCKD="$T/kgt-rehearse.lock"  # held by the run that owns the dummy jobs (its PID inside)
TPS=$((1000000 / TICK)); [ "$TPS" -ge 1 ] || TPS=1   # ticks per second
P=0; F=0; RW=0; INTR=0; WD=""
pass() { P=$((P + 1)); echo "PASS $*"; }
fail() { F=$((F + 1)); echo "FAIL $*"; }
note() { echo "     $*"; }
tick() { usleep "$TICK" 2>/dev/null || sleep 1; }
ic() { "$TO" -t 10 -s KILL "$@" </dev/null 2>&1; }      # initctl call that cannot hang us
st() { ic status "$1"; }
expect() { case "$4" in $3) pass "$1 $2: $4" ;; *) fail "$1 $2: expected '$3', got '$4'" ;; esac; }
# wait_for JOB PATTERN SECONDS: poll status until it matches; prints the last one
wait_for() {
    _n=0
    while :; do
        _s="$(st "$1")"
        case "$_s" in $2) echo "$_s"; return 0 ;; esac
        _n=$((_n + 1))
        [ "$_n" -ge $(($3 * TPS)) ] && { echo "$_s"; return 1; }
        tick
    done
}
# wait_idle JOB SECONDS: poll until JOB is not start/* (idle or unknown)
wait_idle() {
    _n=0
    while :; do
        case "$(st "$1")" in *start/*) ;; *) return 0 ;; esac
        _n=$((_n + 1))
        [ "$_n" -ge $(($2 * TPS)) ] && return 1
        tick
    done
}
wait_file() {   # wait_file FILE PATTERN SECONDS
    _n=0
    while :; do
        case "$(tr '\n' ' ' <"$1" 2>/dev/null)" in $2) return 0 ;; esac
        _n=$((_n + 1))
        [ "$_n" -ge $(($3 * TPS)) ] && return 1
        tick
    done
}
logs() { if [ -s "$1" ]; then tr '\n' ' ' <"$1"; else echo absent; fi; }
selected() { [ -z "$ONLY" ] && return 0; case " $ONLY " in *" $1 "*) return 0 ;; esac; return 1; }
reset_run() { rm -f "$LOGF" "$HOOKF" "$GO" "$SELFSTOP" "$WAITPID" "$T/kgt.status"; }
# Bring the dummy jobs back to idle between tests.
idle() {
    : >"$GO"
    wait_idle kgt-hook 25
    case "$(st kgt-target)" in *start/*) ic stop --no-wait kgt-target >/dev/null ;; esac
    wait_idle kgt-target 5
    reset_run
}
ours_on_p1() {
    for _f in kgt-target.conf kgt-hook.conf kgt-target.conf.tmp kgt-hook.conf.tmp; do
        [ -e "$CONF/$_f" ] && return 0
    done
    return 1
}

# Always: release and stop the dummy jobs, delete their files from p1, / ro.
cleanup() {
    trap '' HUP INT TERM PIPE      # finish this no matter what
    [ -n "$WD" ] && kill "$WD" 2>/dev/null
    : >"$GO"                       # releases a waiting holder, if any
    wait_idle kgt-hook 25
    case "$(st kgt-target)" in *start/*) ic stop --no-wait kgt-target >/dev/null ;; esac
    wait_idle kgt-target 5
    if ours_on_p1 || [ "$RW" = 1 ] || ! root_ro; then
        RW=1
        mntroot rw >/dev/null 2>&1
        rm -f "$CONF/kgt-target.conf" "$CONF/kgt-hook.conf" "$CONF/kgt-target.conf.tmp" "$CONF/kgt-hook.conf.tmp"
        sync
        back_ro && RW=0
    fi
    if ours_on_p1; then echo "CLEANUP-FAIL dummy job files still on p1: $(ls "$CONF"/kgt-* 2>/dev/null | tr '\n' ' ')"
    else echo "CLEANUP dummy job files removed from p1"; fi
    if root_ro; then echo "CLEANUP / is read-only"
    else echo "CLEANUP-FAIL / is still read-write: run 'mntroot ro' (or a clean reboot); do not hold the power button"; fi
    s="$(wait_for kgt-target '*nknown*' 5)"
    case "$s" in *nknown*) echo "CLEANUP upstart forgot the dummy jobs" ;;
        *) echo "CLEANUP note: upstart still lists kgt-target ($s); its file is gone, so it is gone after the next reboot" ;; esac
    rm -f "$LOGF" "$HOOKF" "$GO" "$SELFSTOP" "$WAITPID" "$WAITER" "$T/kgt.status"
}

# One rehearsal at a time (N4): a second run or --cleanup must not stop,
# start or delete the dummy jobs (or remount /) under a run still going.
# A lock whose PID is gone (that run was SIGKILLed), or now belongs to
# something else (PID reused: its command line does not name a rehearsal
# script), is stale: taken over. (/proc, not $R/proc: PIDs are always real.)
live_run() {
    [ -n "$1" ] && [ "$1" != $$ ] && kill -0 "$1" 2>/dev/null &&
        tr '\0' ' ' <"/proc/$1/cmdline" 2>/dev/null | grep -q 'kgt-rehearse\.[0-9]*\.sh'
}
take_lock() {
    if mkdir "$LOCKD" 2>/dev/null; then echo $$ >"$LOCKD/pid"; return 0; fi
    _o="$(cat "$LOCKD/pid" 2>/dev/null)"
    if live_run "$_o"; then
        echo "KGT-BUSY a rehearsal is still running on the device (pid $_o; output in $T/kgt-rehearse.*.out). It removes its dummy jobs and remounts / read-only by itself when it ends. Nothing was done."
        return 1
    fi
    rm -rf "$LOCKD"
    if mkdir "$LOCKD" 2>/dev/null; then
        echo $$ >"$LOCKD/pid"
        note "took over the stale lock of pid ${_o:-?} (that run is gone)"
        return 0
    fi
    echo "KGT-BUSY another rehearsal took the lock just now. Nothing was done."
    return 1
}
drop_lock() { [ "$(cat "$LOCKD/pid" 2>/dev/null)" = "$$" ] && rm -rf "$LOCKD"; }

finish() {
    cleanup
    [ "$INTR" = 1 ] && echo "KGT-INTERRUPTED (signal): the remaining tests did not run"
    echo "KGT-SUMMARY pass=$P fail=$F"
    drop_lock
    echo "KGT-DONE"
}
# Before the traps: a refused run must not clean up after the live one.
if ! take_lock; then
    echo "KGT-DONE"
    exit 3
fi
trap 'INTR=1; exit 1' HUP INT TERM PIPE
trap 'finish' EXIT

if [ "$MODE" = cleanup ]; then
    echo "KGT-CLEANUP only"
    exit 0
fi

# Backstop: whatever hangs, cleanup still runs (TERM -> exit -> EXIT trap).
( trap 'kill "$s" 2>/dev/null; exit 0' TERM
  sleep $((240 + 3 * HOLD)) & s=$!
  wait "$s" && kill -TERM $$ ) </dev/null >/dev/null 2>&1 &
WD=$!

echo "KGT-START hold=${HOLD}s $(date 2>/dev/null)"
if ours_on_p1; then
    note "removing leftovers of an earlier rehearsal first"
    RW=1; mntroot rw >/dev/null 2>&1
    rm -f "$CONF/kgt-target.conf" "$CONF/kgt-hook.conf" "$CONF/kgt-target.conf.tmp" "$CONF/kgt-hook.conf.tmp"
    sync; back_ro && RW=0
    wait_for kgt-target '*nknown*' 5 >/dev/null
fi

# ---- T0: the kill that bounds the hook ----
if selected T0; then
    # The inner sleep must not hold the captured stdout: it outlives the
    # killed shell (busybox timeout signals one PID, not the tree).
    a="$(up)"
    o="$("$TO" -t 2 -s KILL /bin/sh -c 'sleep 10 >/dev/null 2>&1; echo not-reached' </dev/null 2>&1)"; rc=$?
    b="$(up)"
    expect T0 "timeout -t 2 -s KILL rc" 137 "$rc"
    case "$o" in
        *not-reached*) fail "T0 the shell under timeout went on after the kill: '$o'" ;;
        *) pass "T0 the shell under timeout was killed (did not go on)" ;;
    esac
    e=$(( ${b:-0} - ${a:-0} ))
    if [ "$e" -ge 1 ] && [ "$e" -le 4 ]; then pass "T0 killed after ${e}s"; else fail "T0 killed after ${e}s, expected ~2"; fi
fi

# ---- the dummy jobs ----
cat >"$WAITER" <<WAIT
#!/bin/sh
# kgt-hook's waiter: holds kgt-target until $GO exists; with $SELFSTOP it
# stops kgt-target from inside (while holding it), then exits.
PATH="\$PATH:/usr/sbin:/sbin"
echo \$\$ >"$WAITPID"
while [ ! -e "$GO" ]; do
    if [ -e "$SELFSTOP" ]; then
        rm -f "$SELFSTOP"
        stop --no-wait kgt-target >>"$HOOKF" 2>&1
        echo "selfstop rc=\$?" >>"$HOOKF"
        echo "selfstatus \$(status kgt-target 2>&1)" >>"$HOOKF"
        exit 0
    fi
    usleep 200000 2>/dev/null || sleep 1
done
exit 0
WAIT
write_confs() {   # $1 = file suffix
    cat >"$CONF/kgt-target$1" <<JOB
description "Code Kindling gate rehearsal: dummy gate job (manual start only; safe to delete)"
pre-start script
    echo "pre-start \$(cut -d' ' -f1 /proc/uptime)" >>"$LOGF"
end script
post-start script
    echo "post-start \$(cut -d' ' -f1 /proc/uptime)" >>"$LOGF"
end script
JOB
    cat >"$CONF/kgt-hook$1" <<JOB
description "Code Kindling gate rehearsal: holder task (only when kgt-target starts; safe to delete)"
start on starting kgt-target
task
console none
script
    echo "hook \$(cut -d' ' -f1 /proc/uptime)" >>"$HOOKF"
    $TO -t $HOLD -s KILL /bin/sh $WAITER </dev/null >/dev/null 2>&1 || true
    exit 0
end script
JOB
    chmod 644 "$CONF/kgt-target$1" "$CONF/kgt-hook$1"
}

# ---- R0: install (.tmp ignored, rename loaded by inotify) ----
RW=1
mntroot rw >/dev/null 2>&1
if ! root_rw; then
    fail "R0 mntroot rw did not make / read-write"
    exit 1
fi
write_confs .conf.tmp && sync
tick
expect R0 "kgt-target.conf.tmp ignored" '*nknown job*' "$(st kgt-target)"
expect R0 "kgt-hook.conf.tmp ignored" '*nknown job*' "$(st kgt-hook)"
mv -f "$CONF/kgt-target.conf.tmp" "$CONF/kgt-target.conf" &&
    mv -f "$CONF/kgt-hook.conf.tmp" "$CONF/kgt-hook.conf" && sync
if back_ro; then RW=0; pass "R0 / back to read-only"; else fail "R0 / still read-write after mntroot ro"; exit 1; fi
expect R0 "kgt-target loaded (inotify)" '*kgt-target stop/waiting*' "$(wait_for kgt-target '*stop/waiting*' 5)"
expect R0 "kgt-hook loaded (inotify)" '*kgt-hook stop/waiting*' "$(wait_for kgt-hook '*stop/waiting*' 5)"
case "$(st kgt-target) $(st kgt-hook)" in
    *nknown*) fail "R0 the dummy jobs are not loaded; the other tests cannot run"; exit 1 ;;
esac

# ---- A: hold and release ----
if selected A; then
    reset_run
    expect A "start --no-wait prints" '*kgt-target start/starting*' "$(ic start --no-wait kgt-target)"
    tick
    expect A "target held" '*kgt-target start/starting*' "$(st kgt-target)"
    expect A "holder running" '*kgt-hook start/running*' "$(st kgt-hook)"
    expect A "pre-start not run while held" absent "$(logs "$LOGF")"
    : >"$GO"
    expect A "target released when the holder exits" '*start/running*' "$(wait_for kgt-target '*start/running*' 5)"
    expect A "holder finished" '*stop/waiting*' "$(wait_for kgt-hook '*stop/waiting*' 5)"
    expect A "pre-start and post-start ran" '*pre-start*post-start*' "$(logs "$LOGF")"
    idle
fi

# ---- B: stop while held (the core of the design) ----
if selected B; then
    reset_run
    ic start --no-wait kgt-target >/dev/null
    tick
    expect B "target held" '*kgt-target start/starting*' "$(st kgt-target)"
    a="$(up)"; o="$(ic stop --no-wait kgt-target)"; rc=$?; b="$(up)"
    if [ "$rc" = 0 ] && [ $(( ${b:-0} - ${a:-0} )) -le 2 ]; then pass "B stop --no-wait returned at once (rc 0)"
    else fail "B stop --no-wait: rc=$rc after $(( ${b:-0} - ${a:-0} ))s (expected rc 0, at once)"; fi
    expect B "stop prints" '*kgt-target stop/starting*' "$o"
    expect B "still held, goal stop" '*kgt-target stop/starting*' "$(st kgt-target)"
    : >"$GO"
    expect B "after the release" '*kgt-target stop/waiting*' "$(wait_for kgt-target '*stop/waiting*' 5)"
    tick
    expect B "pre-start/post-start never ran (no 'started')" absent "$(logs "$LOGF")"
    # leave it in stop/waiting for C
fi

# ---- C: start again after a held stop (bail -> start --no-wait system_setup) ----
if selected C; then
    rm -f "$GO" "$HOOKF" "$LOGF"
    ic start --no-wait kgt-target >/dev/null
    tick
    expect C "target held again" '*kgt-target start/starting*' "$(st kgt-target)"
    expect C "holder ran again" '*hook*' "$(logs "$HOOKF")"
    : >"$GO"
    expect C "target started" '*start/running*' "$(wait_for kgt-target '*start/running*' 5)"
    expect C "pre-start ran" '*pre-start*' "$(logs "$LOGF")"
    idle
fi

# ---- D: the holder's timeout releases the target ----
if selected D; then
    reset_run
    a="$(up)"
    ic start --no-wait kgt-target >/dev/null
    n=0
    while [ $(( $(up) - ${a:-0} )) -lt $((HOLD / 2)) ] && [ "$n" -lt $((HOLD * TPS)) ]; do tick; n=$((n + 1)); done
    expect D "still held at ~$((HOLD / 2))s" '*kgt-target start/starting*' "$(st kgt-target)"
    s="$(wait_for kgt-target '*start/running*' $((HOLD + 8)))"; b="$(up)"
    expect D "released by the SIGKILL" '*start/running*' "$s"
    e=$(( ${b:-0} - ${a:-0} ))
    if [ "$e" -ge $((HOLD - 1)) ] && [ "$e" -le $((HOLD + 4)) ]; then pass "D released after ${e}s (timeout ${HOLD}s)"
    else fail "D released after ${e}s, expected about ${HOLD}s"; fi
    expect D "pre-start ran after the release" '*pre-start*' "$(logs "$LOGF")"
    w="$(cat "$WAITPID" 2>/dev/null)"
    if [ -n "$w" ] && kill -0 "$w" 2>/dev/null; then fail "D the waiter (pid $w) is still alive"; else pass "D the waiter is gone"; fi
    idle
fi

# ---- E: the holder stops the target itself while holding it ----
if selected E; then
    reset_run
    ic start --no-wait kgt-target >/dev/null
    tick
    expect E "target held" '*kgt-target start/starting*' "$(st kgt-target)"
    : >"$SELFSTOP"
    wait_file "$HOOKF" '*selfstatus*' 5
    expect E "holder's stop" '*selfstop rc=0*' "$(logs "$HOOKF")"
    expect E "status seen inside the holder" '*selfstatus kgt-target stop/starting*' "$(logs "$HOOKF")"
    expect E "target after the holder exited" '*kgt-target stop/waiting*' "$(wait_for kgt-target '*stop/waiting*' 5)"
    expect E "holder" '*kgt-hook stop/waiting*' "$(wait_for kgt-hook '*stop/waiting*' 5)"
    tick
    expect E "pre-start never ran" absent "$(logs "$LOGF")"
    idle
fi

# ---- F: status during the stop transition never prints nothing ----
if selected F; then
    r=1
    while [ "$r" -le "$F_ROUNDS" ]; do
        reset_run
        ic start --no-wait kgt-target >/dev/null
        tick
        ic stop --no-wait kgt-target >/dev/null
        ( i=0
          while [ "$i" -lt "$F_CALLS" ]; do
              s="$("$TO" -t 10 -s KILL status kgt-target </dev/null 2>/dev/null)"
              [ -n "$s" ] || s=EMPTY
              echo "$s"
              i=$((i + 1))
          done ) >"$T/kgt.status" &
        sp=$!
        tick
        : >"$GO"
        wait "$sp"
        empty="$(grep -c '^EMPTY$' "$T/kgt.status")"
        other="$(grep -v -e '^kgt-target stop/starting$' -e '^kgt-target stop/waiting$' "$T/kgt.status" | sort -u | tr '\n' ' ')"
        if [ "$empty" = 0 ] && [ -z "$other" ]; then
            pass "F round $r: $F_CALLS status calls, only stop/starting and stop/waiting"
        else
            fail "F round $r: $empty empty answers; other lines: '$other'"
        fi
        idle
        r=$((r + 1))
    done
fi
exit 0
EOF
}

# ---- host side ------------------------------------------------------------------
SCRIPT_TEXT="$(device_script "$MODE")"

if [ "$DRY_RUN" = 1 ]; then
    say "dry run: nothing is sent to $(target). Device script ($DEV_SCRIPT, mode $MODE):"
    printf '%s\n' "$SCRIPT_TEXT" | sed 's/^/   | /'
    printf '[dry-run] ssh %s %s\n' "$(target)" "<facts: stock, OTA, timeout -t, / read-only>"
    printf '[dry-run] ssh %s cat > %s\n' "$(target)" "$DEV_SCRIPT"
    if [ "$MODE" = cleanup ]; then
        printf '[dry-run] ssh %s sh %s   (cleanup only)\n' "$(target)" "$DEV_SCRIPT"
    else
        printf '[dry-run] ssh %s setsid sh %s </dev/null >%s 2>&1 &\n' "$(target)" "$DEV_SCRIPT" "$DEV_OUT"
        printf '[dry-run] ssh %s <follow %s until KGT-DONE; reconnect if the session drops>\n' "$(target)" "$DEV_OUT"
        printf '[dry-run] ssh %s <check: no kgt-* files on p1, / read-only>\n' "$(target)"
    fi
    say "dry run complete: nothing was changed"
    exit 0
fi

# Facts: refuse unless it is stock, idle and / is read-only.
FACTS="$(remote_capture "$(early_facts_script)" "stock=1
timeout=1
ota=0
root=ro")" || die "cannot reach $(target) (USBNetwork up? see docs/BUILD.md)"
[ "$(fact stock)" = 1 ] || die "$(target) is not running stock (no /etc/upstart/system_setup.conf); boot stock (cable plugged in at boot) first"
[ "$(fact ota)" = 0 ] || die "an OTA update is running on the device; try again later"
[ "$(fact timeout)" = 1 ] || die "busybox timeout on the device does not take -t; the hook could never work there"
case "$(fact root)" in
    ro) ;;
    *) [ "$MODE" = cleanup ] || die "/ is not read-only right now ($(fact root)); refusing (something else is changing p1?)" ;;
esac

say "uploading the device script to $DEV_SCRIPT"
# shellcheck disable=SC2086 # option lists are meant to split
printf '%s\n' "$SCRIPT_TEXT" | ssh $SSH_BASE_OPTS ${SSH_OPTS:-} "$(target)" "cat > $(squote "$DEV_SCRIPT")" ||
    die "upload failed; nothing was changed on the device"

# The device-side result: PASS/FAIL lines, CLEANUP lines, KGT-SUMMARY, KGT-DONE.
RESULT=""
summarize() {
    printf '%s\n' "$RESULT" | grep -q '^KGT-DONE' || return 2
    _rc=0
    if printf '%s\n' "$RESULT" | grep -q '^CLEANUP-FAIL'; then
        warn "cleanup on the device did not finish: see the CLEANUP-FAIL lines; run scripts/rehearse-early-gate.sh --cleanup"
        _rc=2
    fi
    _sum="$(printf '%s\n' "$RESULT" | sed -n 's/^KGT-SUMMARY //p' | tail -n 1)"
    if printf '%s\n' "$RESULT" | grep -q -e '^FAIL' -e '^KGT-INTERRUPTED'; then
        say "rehearsal FAILED ($_sum): do NOT install the early boot hook; investigate with stock fully up"
        [ "$_rc" = 2 ] || _rc=1
    elif [ "$MODE" = run ]; then
        say "rehearsal PASSED ($_sum). Next: scripts/install-early-boot.sh (staged test plan in docs/specs/2026-11-29-early-boot-design.md)"
    else
        say "cleanup done"
    fi
    return "$_rc"
}

# The device side refused: another rehearsal still owns the dummy jobs (N4).
busy_exit() {
    printf '%s\n' "$RESULT" | grep -q '^KGT-BUSY' || return 0
    remote "rm -f $(squote "$DEV_SCRIPT")" >/dev/null 2>&1
    warn "$1"
    exit 2
}

if [ "$MODE" = cleanup ]; then
    say "removing the dummy jobs and putting / back to read-only"
    RESULT="$(remote_capture "sh $(squote "$DEV_SCRIPT") </dev/null 2>&1; rm -f $(squote "$DEV_SCRIPT")" "CLEANUP dummy job files removed from p1
CLEANUP / is read-only
KGT-SUMMARY pass=0 fail=0
KGT-DONE")" || true
    printf '%s\n' "$RESULT"
    busy_exit "a rehearsal is still running on the device: nothing was cleaned up (it cleans up by itself). Run --cleanup again once it has ended."
    summarize
    rc=$?
    [ "$rc" = 2 ] && ! printf '%s\n' "$RESULT" | grep -q '^KGT-DONE' &&
        early_unknown_state "the cleanup did not report back" "scripts/rehearse-early-gate.sh --cleanup"
    exit "$rc"
fi

say "starting the rehearsal on the device (detached; it cleans up by itself)"
START_OUT="$(remote_capture "$(early_prelude)
S=$(squote "$DEV_SCRIPT"); O=$(squote "$DEV_OUT")
rm -f \"\$O\"
if command -v setsid >/dev/null 2>&1; then setsid sh \"\$S\" </dev/null >\"\$O\" 2>&1 &
elif command -v nohup >/dev/null 2>&1; then nohup sh \"\$S\" </dev/null >\"\$O\" 2>&1 &
else sh \"\$S\" </dev/null >\"\$O\" 2>&1 &
fi
echo KGT-STARTED" "KGT-STARTED")"
case "$START_OUT" in
    *KGT-STARTED*) ;;
    *) early_unknown_state "could not confirm that the rehearsal started" "scripts/rehearse-early-gate.sh --cleanup" ;;
esac

# Follow the device output until KGT-DONE (one ssh session; the device side
# does not depend on it).
FOLLOW="O=$(squote "$DEV_OUT")
n=0; i=0
while :; do
    if [ -f \"\$O\" ]; then
        t=\$(wc -l <\"\$O\"); t=\$((t + 0))
        if [ \"\$t\" -gt \"\$n\" ]; then sed -n \"\$((n + 1)),\${t}p\" \"\$O\"; n=\$t; fi
        if grep -q '^KGT-DONE' \"\$O\"; then sed -n \"\$((n + 1)),\\\$p\" \"\$O\"; exit 0; fi
    fi
    i=\$((i + 1))
    [ \"\$i\" -ge $((FOLLOW_SECS * 2)) ] && { echo KGT-FOLLOW-TIMEOUT; exit 3; }
    usleep 500000 2>/dev/null || sleep 1   # KGT-FOLLOW
done"
TMP_OUT="$(mktemp "${TMPDIR:-/tmp}/kgt-follow.XXXXXX")" || die "mktemp failed"
{ remote "$FOLLOW"; echo "$?" >"$TMP_OUT.rc"; } | tee "$TMP_OUT"
FRC="$(cat "$TMP_OUT.rc" 2>/dev/null)"
RESULT="$(cat "$TMP_OUT")"
rm -f "$TMP_OUT" "$TMP_OUT.rc"

if ! printf '%s\n' "$RESULT" | grep -q '^KGT-DONE'; then
    # The session dropped (or the follow timed out): the device side carries
    # on and cleans up by itself. Reconnect to collect its result.
    warn "lost the device output (ssh rc ${FRC:-?}); the device finishes the rehearsal and its cleanup by itself. Reconnecting..."
    tries=0
    while [ "$tries" -lt "$RETRIES" ]; do
        tries=$((tries + 1))
        sleep "$RETRY_SECS"
        if GOT="$(remote_capture "cat $(squote "$DEV_OUT") 2>/dev/null" "KGT-DONE")"; then
            if printf '%s\n' "$GOT" | grep -q '^KGT-DONE'; then
                say "device output (complete):"
                printf '%s\n' "$GOT"
                RESULT="$GOT"
                break
            fi
        fi
    done
    printf '%s\n' "$RESULT" | grep -q '^KGT-DONE' ||
        early_unknown_state "the rehearsal's result could not be collected (device unreachable or still running). The device side removes the dummy jobs and remounts / read-only by itself; check with scripts/rehearse-early-gate.sh --cleanup" "scripts/rehearse-early-gate.sh --cleanup"
fi

busy_exit "another rehearsal is still running on the device; this one changed nothing. Wait for it to end (--cleanup refuses until then)."

# Double-check the cleanup from here; fix it if needed.
CHECK="$(remote_capture "$(early_prelude)
ls \"\$R\"/etc/upstart/kgt-* 2>/dev/null | sed 's/^/left=/'
if root_ro; then echo root=ro; else echo root=rw; fi
rm -f $(squote "$DEV_SCRIPT")" "root=ro")" ||
    early_unknown_state "could not verify the cleanup" "scripts/rehearse-early-gate.sh --cleanup"
case "$CHECK" in
    *left=*|*root=rw*)
        warn "the device still has dummy job files or a read-write /: $(printf '%s\n' "$CHECK" | tr '\n' ' ')"
        warn "run: scripts/rehearse-early-gate.sh --cleanup"
        summarize
        exit 2 ;;
esac
say "verified: no dummy job files on p1, / is read-only"
summarize
exit $?
