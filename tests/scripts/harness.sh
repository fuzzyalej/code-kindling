# shellcheck shell=sh
# Shared sandbox, stubs and assertions for the host tests in tests/scripts/
# (run.sh: emergency.sh and host scripts; early-boot.sh: early boot hook).
# Source it; $0 must be a script in tests/scripts/.

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
SCRIPT="$ROOT/scripts/emergency.sh"
STUBS="$HERE/stubs"

if [ -z "${TEST_SH:-}" ]; then
    if command -v busybox >/dev/null 2>&1; then TEST_SH="busybox sh"
    elif command -v dash >/dev/null 2>&1; then TEST_SH="dash"
    else TEST_SH="sh"; fi
fi

PASS=0
FAIL=0
CURRENT=""

# ---- sandbox ---------------------------------------------------------------
setup() {
    CURRENT="$1"
    SB="$(mktemp -d "${TMPDIR:-/tmp}/kindling-test.XXXXXX")" || exit 1
    mkdir -p "$SB/us/kindling" "$SB/run" "$SB/tmpl/etc/runit" "$SB/tmpl/bin" \
             "$SB/tmpl/proc" "$SB/tmpl/sys" "$SB/tmpl/dev" "$SB/tmpl/mnt/storage" \
             "$SB/tmpl/usr/bin" "$SB/proc" "$SB/sys/class/power_supply" "$SB/varlocal"
    for s in 1 2 3; do
        printf '#!/bin/sh\nexit 0\n' >"$SB/tmpl/etc/runit/$s"
        chmod +x "$SB/tmpl/etc/runit/$s"
    done
    printf '#!/bin/sh\n' >"$SB/tmpl/bin/sh"; chmod +x "$SB/tmpl/bin/sh"
    printf '#!/bin/sh\n' >"$SB/tmpl/usr/bin/kindling-launcher"; chmod +x "$SB/tmpl/usr/bin/kindling-launcher"
    : >"$SB/mounts"
    : >"$SB/stub.log"
    echo "100.00 50.00" >"$SB/uptime"

    # Reset every knob.
    unset STUB_MOUNT_FAIL_LOOP STUB_MOUNT_FAIL_BIND STUB_MOUNT_FAIL_REMOUNT STUB_STAGE1_FAIL \
          STUB_FRAMEWORK_BACK STUB_STAGE2_DELETES STUB_STAGE1_MOUNTS STUB_STAGE2_UPTIME \
          STUB_STAGE3_POWEROFF STUB_PREFLIGHT_FAIL STUB_UMOUNT_FAIL STUB_UMOUNT_FAIL_LAZY \
          STUB_OTA_RUNNING STUB_OTA_AFTER_STOP STUB_X_RUNNING STUB_E2FSCK_RC STUB_E2FSCK_TOUCH \
          STUB_LIPC_CHARGING STUB_TERM_IGNORED KINDLING_MIN_UPTIME \
          STUB_GATE_STOP_IGNORED STUB_GATE_START_FAIL STUB_UPSTART_REJECT STUB_SSH_CORRUPT \
          STUB_SSH_DOWN STUB_MNTROOT_FAIL KINDLING_SETTLE_SECS KINDLING_LOG_MAX \
          KINDLING_GOVERNOR_DELAY STUB_SETSID_RUN STUB_TIMEOUT_NEW \
          STUB_GATE_STATUS_FAIL STUB_GATE_RELEASE_AFTER_STATUS STUB_GATE_STOP_RC STUB_STAGE1_HANG \
          STUB_EIPS_RC STUB_TIMEOUT_NOKILL STUB_TIMEOUT_BUMP STUB_SSH_DROP STUB_SSH_DOWN_IF \
          STUB_MNTROOT_HUP STUB_USLEEP_REAL STUB_JOBS_NOBLOCK KINDLING_HOOK_LIMIT \
          KINDLING_STAGE1_LIMIT KINDLING_EARLY_CONFIRM KINDLING_IC_LIMIT \
          STUB_GATE_STOP_LATE STUB_GATE_STOP_HANG STUB_GATE_STATUS_FAIL_FIRST \
          STUB_GATE_STATUS_SLOW STUB_REMOUNT_SLEEP STUB_E2FSCK_HANG EARLY_EXTRA_KNOWN_JOBS
    STUB_LOG="$SB/stub.log"
    # Early mode: system_setup starts out held by the hook (start/starting)
    # for as long as the PID in run/early.hook lives (see stubs/_gate).
    echo start/starting >"$SB/gate"
    STUB_GATE_FILE="$SB/gate"
    STUB_GATE_HOOK="$SB/run/early.hook"
    STUB_GATE_STACK="$SB/stack-started"
    STUB_GATE_VERDICT="$SB/run/early.verdict"   # legacy model only
    # "start system_setup" from stop/waiting runs the hook again, like upstart.
    STUB_GATE_HOOK_CMD="$TEST_SH $SCRIPT --early"
    export STUB_GATE_FILE STUB_GATE_HOOK STUB_GATE_STACK STUB_GATE_VERDICT STUB_GATE_HOOK_CMD
    # Remote scripts (install/uninstall/rehearsal) run under the test shell.
    STUB_REMOTE_SH="$TEST_SH"
    export STUB_REMOTE_SH
    STUB_ROOTFS_TEMPLATE="$SB/tmpl"
    STUB_MOUNTS="$SB/mounts"
    STUB_PROC="$SB/proc"
    STUB_UPTIME_FILE="$SB/uptime"
    export STUB_LOG STUB_ROOTFS_TEMPLATE STUB_MOUNTS STUB_PROC STUB_UPTIME_FILE

    KINDLING_US="$SB/us"
    KINDLING_BASEUS="$SB/base-us"
    KINDLING_PROC_MOUNTS="$SB/mounts"
    KINDLING_PROC="$SB/proc"
    KINDLING_UPTIME_FILE="$SB/uptime"
    KINDLING_SYSFS="$SB/sys"
    KINDLING_VAR_LOCAL="$SB/varlocal"
    KINDLING_E2FSCK="$STUBS/e2fsck"
    KINDLING_KILL="$STUBS/kill"
    KINDLING_KILL_WAIT=0
    KINDLING_RUNDIR="$SB/run"
    echo stock-splash >"$SB/stock-splash.png"
    KINDLING_STOCK_SPLASH="$SB/stock-splash.png"
    # Deadlines are in fake seconds: stubs/usleep advances $SB/uptime.
    KINDLING_EARLY_WAIT=20
    KINDLING_EARLY_SETTLE=2
    export KINDLING_STOCK_SPLASH KINDLING_EARLY_WAIT KINDLING_EARLY_SETTLE
    KINDLING_SETTLE_SECS=0
    KINDLING_DETACH=0
    # emergency.sh re-runs itself with "$KINDLING_SH"; wrap multi-word shells.
    printf '#!/bin/sh\nexec %s "$@"\n' "$TEST_SH" >"$SB/sh"; chmod +x "$SB/sh"
    KINDLING_SH="$SB/sh"
    export KINDLING_US KINDLING_BASEUS KINDLING_PROC_MOUNTS KINDLING_PROC KINDLING_UPTIME_FILE \
           KINDLING_SYSFS KINDLING_VAR_LOCAL KINDLING_E2FSCK KINDLING_KILL KINDLING_KILL_WAIT \
           KINDLING_RUNDIR KINDLING_SETTLE_SECS KINDLING_DETACH KINDLING_SH
    unset KINDLING_LOG KINDLING_MNT
}

with_flag()   { : >"$SB/us/kindling/boot.flag"; }
with_rootfs() { : >"$SB/us/kindling/rootfs.ext3"; }

run_script() {
    # TEST_SH may hold two words ("busybox sh"); word-splitting is intended.
    # The early handoff runs in the background (as on the device) and keeps
    # this stdout: cat only sees EOF once it has finished too.
    # shellcheck disable=SC2086
    { PATH="$STUBS:$PATH" $TEST_SH "$SCRIPT" "$@" 2>&1; echo "$?" >"$SB/rc"; } | cat >"$SB/out"
    RC="$(cat "$SB/rc" 2>/dev/null)"
    wait_supervisor
}

# finish() drops its stdout (the log fd) BEFORE sync, the p4 remount and
# reboot -f / poweroff -f, so the EOF above can come before those (re-review
# N6). Wait (<= 10 s) for the supervisor process itself to be gone.
wait_supervisor() {
    _sp="$(cat "$SB/run/supervisor.pid" 2>/dev/null)"
    case "$_sp" in ''|*[!0-9]*) return 0 ;; esac
    _w=0
    while [ "$_w" -lt 200 ] && kill -0 "$_sp" 2>/dev/null; do
        # An exited but not yet reaped process counts as gone.
        [ "$(cut -d' ' -f3 "/proc/$_sp/stat" 2>/dev/null)" = Z ] && break
        sleep 0.05 2>/dev/null || sleep 1
        _w=$((_w + 1))
    done
    return 0
}

# fake_hook 'shell code': a stand-in for phase 1 (runs in the background,
# recorded in run/early.hook as the process that holds the gate).
FAKE_HOOKS=""
fake_hook() {
    mkdir -p "$SB/run"
    # shellcheck disable=SC2086
    PATH="$STUBS:$PATH" $TEST_SH -c "$1" </dev/null >/dev/null 2>&1 &
    FAKE_HOOKS="$FAKE_HOOKS $!"
    echo "$! 100" >"$SB/run/early.hook"
}

teardown() {
    for _p in $FAKE_HOOKS; do kill "$_p" 2>/dev/null; done
    FAKE_HOOKS=""
    rm -rf "$SB" 2>/dev/null
    # A background stub (eips, the governor) may still write into the
    # sandbox while it is removed: try once more.
    if [ -e "$SB" ]; then
        sleep 0.3 2>/dev/null || sleep 1
        rm -rf "$SB"
    fi
}

# ---- assertions ------------------------------------------------------------
ok()   { PASS=$((PASS + 1)); }
bad()  { FAIL=$((FAIL + 1)); echo "  FAIL [$CURRENT]: $*"; }

assert_rc0()          { [ "$RC" = 0 ] && ok || bad "exit code $RC, expected 0"; }
assert_called()       { grep -q -- "$1" "$SB/stub.log" && ok || bad "expected call matching '$1'"; }
assert_not_called()   { grep -q -- "$1" "$SB/stub.log" && bad "unexpected call matching '$1'" || ok; }
assert_exists()       { [ -e "$1" ] && ok || bad "expected file $1"; }
assert_missing()      { [ -e "$1" ] && bad "file should not exist: $1" || ok; }
assert_content()      { [ "$(cat "$1" 2>/dev/null)" = "$2" ] && ok || bad "$1 = '$(cat "$1" 2>/dev/null)', expected '$2'"; }
assert_log()          { grep -q -- "$1" "$SB/us/kindling/boot.log" 2>/dev/null && ok || bad "boot.log lacks '$1'"; }
assert_not_log()      { grep -q -- "$1" "$SB/us/kindling/boot.log" 2>/dev/null && bad "boot.log has '$1': $(grep -- "$1" "$SB/us/kindling/boot.log" | head -n 1)" || ok; }
assert_order()        {
    # assert_order A B: first line matching A comes before first line matching B
    a="$(grep -n -- "$1" "$SB/stub.log" | head -n1 | cut -d: -f1)"
    b="$(grep -n -- "$2" "$SB/stub.log" | head -n1 | cut -d: -f1)"
    if [ -n "$a" ] && [ -n "$b" ] && [ "$a" -lt "$b" ]; then ok; else bad "'$1' (line $a) not before '$2' (line $b)"; fi
}


usb_online() { mkdir -p "$SB/sys/class/power_supply/$1"; echo "$2" >"$SB/sys/class/power_supply/$1/online"; }

assert_stayed_stock() {
    assert_rc0
    assert_not_called '^stop '
    assert_not_called '^chroot .*/etc/runit'
    assert_not_called '^reboot'
    assert_missing "$SB/us/kindling/boot.attempts"
}
