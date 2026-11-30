#!/bin/sh
# shellcheck shell=sh
#
# Host tests for the early boot hook (docs/specs/2026-11-29-early-boot-design.md):
#   * board/kindle/pw2/stock-addons/kindling-early.conf: stanza checks, and its
#     script body run under "sh -e" (as upstart 0.6 does) against fake
#     emergency.sh files: missing, no API marker, syntax error, failing,
#     hanging (killed by the busybox-1.28 timeout stub), timeout missing;
#   * scripts/emergency.sh --early / --handoff --early: every row of the
#     failure-mode table (stay stock, gate held/not held, stop ignored or
#     failing, status failing after the stop (S1), gate released before the
#     stop (S2), failure after the stop, stage 1 hanging, hook timeout and
#     the late handoff (F1), the stock FAT flags (F2), raw vfat paths (M2),
#     atomic counter (M4), splash) and the coordination with the bridge
#     path (lock). The gate model (stubs/_gate) holds system_setup exactly
#     while phase 1's PID lives, as upstart does;
#   * scripts/install-early-boot.sh / uninstall-early-boot.sh against a fake
#     device root through a stub ssh: dry-run, checksum refusal, syntax
#     refusal, not-stock refusal, rw/ro handling, upstart rejection, no
#     automatic reload (F3), the measured kill (F4), dropped sessions (M1),
#     --check-only (read-only pre-checks);
#   * scripts/rehearse-early-gate.sh against a small upstart model
#     (stubs/_fakejobs): all tests pass, a non-blocking upstart fails them,
#     and the dummy jobs are always removed with / back to ro, also when the
#     session drops or hangs up (M1).
# The Kindle is never touched.
#
# Usage: tests/scripts/early-boot.sh     (TEST_SH=dash to pick the shell)

# shellcheck source=tests/scripts/harness.sh
. "$(cd "$(dirname "$0")" && pwd)/harness.sh"

JOB="$ROOT/board/kindle/pw2/stock-addons/kindling-early.conf"
INSTALL="$ROOT/scripts/install-early-boot.sh"
UNINSTALL="$ROOT/scripts/uninstall-early-boot.sh"

now() { date +%s; }
request() { cat "$SB/run/early.request" 2>/dev/null; }
answer() { cat "$SB/run/early.answer" 2>/dev/null; }
assert_request() { [ "$(request)" = "$1" ] && ok || bad "early.request = '$(request)', expected '$1'"; }
assert_answer() { case "$(answer)" in $1) ok ;; *) bad "early.answer = '$(answer)', expected '$1'" ;; esac; }
assert_lock_has() { grep -q -- "$1" "$SB/run/attempted" 2>/dev/null && ok || bad "lock lacks '$1' ($(cat "$SB/run/attempted" 2>/dev/null))"; }
assert_gate() { [ "$(cat "$SB/gate")" = "$1" ] && ok || bad "system_setup is '$(cat "$SB/gate")', expected '$1'"; }
# Ask the gate model (it moves on lazily, when status is called), then compare.
assert_gate_now() { PATH="$STUBS:$PATH" status system_setup >/dev/null 2>&1; assert_gate "$1"; }
with_splash() { echo png >"$SB/us/kindling/splash.png"; }
with_update() {
    echo old >"$SB/us/kindling/rootfs.ext3"
    echo new >"$SB/us/kindling/rootfs.ext3.new"
}
# eips runs in the background: wait (up to ~2 s) for the stub to record it.
wait_called() {
    _w=0
    while [ "$_w" -lt 40 ] && ! grep -q -- "$1" "$SB/stub.log"; do
        sleep 0.05 2>/dev/null || sleep 1
        _w=$((_w + 1))
    done
    assert_called "$1"
}
# A later framework_ready in the same boot: the bridge runs us without args.
bridge_again() { : >"$SB/stub.log"; run_script; }

# ===========================================================================
# kindling-early.conf
# ===========================================================================
t_job_stanzas() {
    CURRENT="kindling-early.conf stanzas"
    # shellcheck source=scripts/lib/upstart-check.sh
    . "$ROOT/scripts/lib/upstart-check.sh"
    if UPSTART_KNOWN_JOBS=system_setup upstart_check "$JOB"; then ok; else bad "upstart_check failed"; fi
    grep -q '^start on starting system_setup$' "$JOB" && ok || bad "not 'start on starting system_setup'"
    grep -q '^task$' "$JOB" && ok || bad "not a task (the gate needs one)"
    grep -q '^respawn' "$JOB" && bad "respawn in the gate job" || ok
    grep -q '^stop on' "$JOB" && bad "stop on in the gate job (a stopping gate would kill emergency.sh)" || ok
    grep -q '^console none$' "$JOB" && ok || bad "console none missing"
    # Everything that touches p4 must be inside the timeout line, and go
    # through the raw vfat mount, never the FUSE view (M2).
    n="$(awk '/^script/{f=1;next} /^end script/{f=0} f' "$JOB" | grep -c '/mnt/base-us')"
    [ "$n" = 1 ] && ok || bad "/mnt/base-us used on $n lines of the script (expected only the timeout line)"
    awk '/^script/{f=1;next} /^end script/{f=0} f' "$JOB" | grep -q '/mnt/us' && bad "the script uses the FUSE view /mnt/us" || ok
    awk '/^script/{f=1;next} /^end script/{f=0} f' "$JOB" | grep '/mnt/base-us' |
        grep -q '^ *[/a-z]*timeout -t 45 -s KILL ' && ok || bad "p4 access not under 'timeout -t 45 -s KILL'"
    awk '/^script/{f=1;next} /^end script/{f=0} f' "$JOB" | tail -n 1 | grep -q '^ *exit 0$' && ok || bad "script does not end with exit 0"
    # The validator must catch the mistakes it is there for.
    d="$(mktemp -d "${TMPDIR:-/tmp}/kindling-job.XXXXXX")"
    sed 's/^task$/task\nrespawn/' "$JOB" >"$d/respawn.conf"
    sed 's/^console none$/console log/' "$JOB" >"$d/console.conf"
    sed 's/^start on starting system_setup$/start on starting sytem_setup/' "$JOB" >"$d/typo.conf"
    sed 's/^end script$//' "$JOB" >"$d/open.conf"
    sed 's/|| true/|| if then/' "$JOB" >"$d/syntax.conf"
    sed 's/^task$/manual/' "$JOB" >"$d/manual.conf"
    for f in respawn console typo open syntax manual; do
        if UPSTART_KNOWN_JOBS=system_setup upstart_check "$d/$f.conf" 2>/dev/null; then
            bad "upstart_check accepted the broken job ($f)"
        else ok; fi
    done
    rm -rf "$d"
}

# Run the job's script body like upstart 0.6 would (sh -e), with /mnt/us,
# the timeout binary and its limit redirected into a sandbox.
run_job() {
    _limit="${1:-2}"; _timeout="${2:-$STUBS/timeout}"
    body="$(awk '/^script/{f=1;next} /^end script/{f=0} f' "$JOB" |
            sed -e "s#/usr/bin/timeout#$_timeout#" -e "s#/mnt/base-us/#$SB/us/#g" -e "s#-t 45 #-t $_limit #")"
    t0="$(now)"
    # shellcheck disable=SC2086 # TEST_SH may be "busybox sh"
    PATH="$STUBS:$PATH" $TEST_SH -e -c "$body" >"$SB/out" 2>&1
    RC=$?
    ELAPSED=$(( $(now) - t0 ))
}

fake_em() { printf '#!/bin/sh\n%s\n' "$1" >"$SB/us/emergency.sh"; }

t_job_runs() {
    setup "job: emergency.sh missing -> exit 0, nothing run"
    rm -f "$SB/us/emergency.sh"
    run_job
    assert_rc0
    [ "$ELAPSED" -le 1 ] && ok || bad "no-op took ${ELAPSED}s"
    teardown

    setup "job: marker present -> emergency.sh --early runs, exit 0"
    fake_em "KINDLING_EARLY_API=1
echo \"\$*\" >$SB/ran"
    run_job
    assert_rc0
    assert_content "$SB/ran" "--early"
    assert_called '^timeout -t 2 -s KILL /bin/sh -c '
    teardown

    for variant in "no marker" "indented marker" "marker as a comment"; do
        setup "job: $variant -> emergency.sh NOT run"
        case "$variant" in
            "no marker")       fake_em "touch $SB/ran" ;;
            "indented marker") fake_em "  KINDLING_EARLY_API=1
touch $SB/ran" ;;
            *)                 fake_em "# KINDLING_EARLY_API=1
touch $SB/ran" ;;
        esac
        run_job
        assert_rc0
        assert_missing "$SB/ran"
        teardown
    done

    setup "job: emergency.sh with a syntax error -> exit 0"
    fake_em "KINDLING_EARLY_API=1
if then fi"
    run_job
    assert_rc0
    teardown

    setup "job: emergency.sh exits 1 -> exit 0"
    fake_em "KINDLING_EARLY_API=1
exit 1"
    run_job
    assert_rc0
    teardown

    setup "job: emergency.sh hangs -> killed by timeout, exit 0"
    fake_em "KINDLING_EARLY_API=1
exec sleep 30"
    run_job 2
    assert_rc0
    [ "$ELAPSED" -le 6 ] && ok || bad "hang not cut off by the timeout (took ${ELAPSED}s)"
    teardown

    setup "job: timeout binary missing -> exit 0, emergency.sh not run"
    fake_em "KINDLING_EARLY_API=1
touch $SB/ran"
    run_job 2 /nonexistent/timeout
    assert_rc0
    assert_missing "$SB/ran"
    teardown

    setup "job: busybox >= 1.30 timeout (no -t) -> exit 0, emergency.sh not run"
    fake_em "KINDLING_EARLY_API=1
touch $SB/ran"
    STUB_TIMEOUT_NEW=1; export STUB_TIMEOUT_NEW
    run_job
    unset STUB_TIMEOUT_NEW
    assert_rc0
    assert_missing "$SB/ran"
    teardown

    setup "job: /mnt/us not mounted -> exit 0"
    rm -rf "$SB/us"
    run_job
    assert_rc0
    teardown
}

t_api_marker() {
    CURRENT="KINDLING_EARLY_API marker in emergency.sh"
    n="$(grep -c -x 'KINDLING_EARLY_API=1' "$SCRIPT")"
    [ "$n" = 1 ] && ok || bad "emergency.sh has $n exact KINDLING_EARLY_API=1 lines, expected 1"
    # The job's own test (grep -q -x) on the real switcher.
    grep -q -x KINDLING_EARLY_API=1 "$SCRIPT" && ok || bad "job's grep would not match emergency.sh"
}

# ===========================================================================
# emergency.sh --early
# ===========================================================================
t_early_flag_missing() {
    setup "early: no boot.flag -> stock, gate released at once"
    with_rootfs
    run_script --early
    assert_rc0
    assert_not_called '^mount '
    assert_not_called '^stop '
    assert_not_called '^setsid'
    assert_missing "$SB/run/attempted"
    assert_missing "$SB/run/early.hook"
    assert_log 'early: hook fired'
    assert_log 'no boot.flag'
    teardown
    setup "early: no kindling dir -> exit 0 quietly"
    rm -rf "$SB/us/kindling"
    run_script --early
    assert_rc0
    assert_not_called '^mount '
    teardown
}

t_early_happy() {
    setup "early: happy path -> the hook stops the gate job itself, no Amazon job touched"
    with_flag; with_rootfs
    echo 1 >"$SB/us/kindling/boot.attempts"
    KINDLING_SETTLE_SECS=5; export KINDLING_SETTLE_SECS
    t0="$(now)"
    run_script --early
    elapsed=$(( $(now) - t0 ))
    assert_rc0
    [ "$elapsed" -lt 4 ] && ok || bad "early mode slept the bridge settle delay (${elapsed}s)"
    assert_order '^e2fsck -p' '^mount .*loop'
    assert_order '^chroot .* /usr/bin/kindling-launcher --version' '^status system_setup'
    assert_order '^status system_setup' '^stop --no-wait system_setup$'
    assert_order '^stop --no-wait system_setup$' '^mount -o bind /proc'
    assert_called '^stop --no-wait system_setup$'
    assert_not_called '^stop [^-]'
    assert_not_called '^start '
    assert_not_called '^killall'
    assert_called '^status devcap'
    assert_content "$SB/us/kindling/boot.attempts" 2
    assert_missing "$SB/us/kindling/boot.attempts.tmp"
    assert_request ready
    assert_answer 'stopped rc=0 system_setup stop/starting'
    assert_gate stop/waiting
    assert_missing "$SB/stack-started"
    assert_lock_has early
    assert_called "^chroot $SB/run/root /etc/runit/1 .*EARLY_SPLASH=0"
    assert_called "^timeout -t 120 -s KILL .*/chroot $SB/run/root /etc/runit/1"
    assert_called "^chroot $SB/run/root /etc/runit/2"
    assert_called "^chroot $SB/run/root /etc/runit/3"
    assert_order "^umount -d $SB/run/root\$" '^reboot -f'
    assert_not_called '^eips'
    assert_log 'early: hook: stop --no-wait system_setup (rc=0) while holding it'
    assert_log "early: hook answered 'stopped"
    assert_log 'Amazon UI stack held off'
    # N1: every initctl call in early mode (both phases) is bounded.
    for c in 'status system_setup' 'stop --no-wait system_setup' 'status devcap' 'status ota-update'; do
        a="$(grep -c "^$c" "$SB/stub.log")"; b="$(grep -c "^timeout -t 5 -s KILL $c" "$SB/stub.log")"
        [ "$a" -ge 1 ] && [ "$a" = "$b" ] && ok || bad "'$c': $a calls, $b of them under timeout -t 5 -s KILL"
    done
    # N7: e2fsck bounded by what is left of the hook's wait (T0 100 + 20 + 1).
    assert_called "^timeout -t 2[01] -s KILL $STUBS/e2fsck -p $SB/us/kindling/rootfs.ext3"
    # The stop came from the process holding the gate (phase 1), not the handoff.
    hook_pid="$(cut -d' ' -f1 "$SB/run/early.hook")"
    grep -q "\[$hook_pid\] early: hook: stop --no-wait" "$SB/us/kindling/boot.log" && ok || bad "the stop was not issued by the hook process ($hook_pid)"
    grep -q ' up=100.00 ' "$SB/us/kindling/boot.log" && ok || bad "boot.log lines lack the uptime"
    # Later framework_ready can't happen (no framework), but if the bridge ran: no-op.
    bridge_again
    assert_not_called '^mount '
    assert_not_called '^stop '
    assert_log 'already attempted this boot (lock .*: early)'
    teardown
}

t_early_splash() {
    setup "early: splash.png drawn with eips, stage 1 told so"
    with_flag; with_rootfs; with_splash
    run_script --early
    wait_called "^eips -f -g $SB/us/kindling/splash.png\$"
    # Drawn before the checks start (boot.log is written synchronously).
    a="$(grep -n 'early: drawing' "$SB/us/kindling/boot.log" | head -n 1 | cut -d: -f1)"
    b="$(grep -n 'e2fsck -p' "$SB/us/kindling/boot.log" | head -n 1 | cut -d: -f1)"
    [ -n "$a" ] && [ -n "$b" ] && [ "$a" -lt "$b" ] && ok || bad "splash not drawn before e2fsck (lines $a/$b)"
    assert_called "^chroot $SB/run/root /etc/runit/1 .*EARLY_SPLASH=1"
    assert_not_called "^eips .*stock-splash"
    teardown
    setup "early: eips fails to draw -> stage 1 draws its own splash (M5)"
    with_flag; with_rootfs; with_splash
    STUB_EIPS_RC=1; export STUB_EIPS_RC
    run_script --early
    assert_called "^eips -f -g $SB/us/kindling/splash.png\$"
    assert_called "^chroot $SB/run/root /etc/runit/1 .*EARLY_SPLASH=0"
    teardown
    setup "early: stock outcome after drawing -> stock splash restored"
    with_flag; with_rootfs; with_splash
    STUB_MOUNT_FAIL_LOOP=1; export STUB_MOUNT_FAIL_LOOP
    run_script --early
    assert_request stock
    wait_called "^eips -f -g $SB/stock-splash.png"
    assert_order "^eips -f -g $SB/us/kindling/splash.png" "^eips -f -g $SB/stock-splash.png"
    teardown
    setup "early: localized /var/local splash preferred on restore"
    with_flag; with_rootfs; with_splash
    mkdir -p "$SB/varlocal/eink/images"; echo loc >"$SB/varlocal/eink/images/splash.png"
    STUB_PREFLIGHT_FAIL=sh; export STUB_PREFLIGHT_FAIL
    run_script --early
    wait_called "^eips -f -g $SB/varlocal/eink/images/splash.png"
    teardown
    setup "early: no splash.png -> eips never called"
    with_flag; with_rootfs
    STUB_MOUNT_FAIL_LOOP=1; export STUB_MOUNT_FAIL_LOOP
    run_script --early
    assert_not_called '^eips'
    teardown
}

t_early_stays_stock_final() {
    setup "early: USB at boot -> stock, and the bridge does not switch later"
    with_flag; with_rootfs; with_splash
    usb_online max77696-charger 1
    run_script --early
    assert_stayed_stock
    assert_not_called '^mount '
    assert_not_called '^eips'
    assert_lock_has 'USB'
    usb_online max77696-charger 0      # unplugged before framework_ready
    bridge_again
    assert_not_called '^mount '
    assert_not_called '^stop '
    assert_log 'already attempted this boot'
    teardown
    setup "early: OTA pending -> stock, no bridge retry"
    with_flag; with_rootfs
    : >"$SB/varlocal/UPDATE_PWBIN"
    run_script --early
    assert_stayed_stock
    assert_lock_has 'OTA'
    rm -f "$SB/varlocal/UPDATE_PWBIN"
    bridge_again
    assert_not_called '^mount '
    teardown
    setup "early: boot.attempts >= 3 -> flag disabled"
    with_flag; with_rootfs
    echo 3 >"$SB/us/kindling/boot.attempts"
    run_script --early
    assert_stayed_stock
    assert_exists "$SB/us/kindling/boot.flag.disabled"
    teardown
    setup "early: USB plugged between phase 1 and the handoff -> request stock, no splash"
    with_flag; with_rootfs; with_splash
    fake_hook 'sleep 30'
    usb_online max77696-charger 1
    run_script --handoff --early
    assert_stayed_stock
    assert_request stock
    assert_not_called '^eips'
    assert_log 'USB/charger connected'
    teardown
    setup "early: USB plugged during the checks -> unmounted, request stock, splash restored"
    with_flag; with_rootfs; with_splash
    usb_online max77696-charger 0
    STUB_E2FSCK_TOUCH="$SB/sys/class/power_supply/max77696-charger/online"; export STUB_E2FSCK_TOUCH
    run_script --early
    assert_stayed_stock
    assert_request stock
    assert_answer 'released stock'
    assert_called "^umount -d $SB/run/root"
    wait_called "^eips -f -g $SB/stock-splash.png"
    teardown
    setup "early: handoff without a hook process (not spawned by phase 1) -> nothing done"
    with_flag; with_rootfs; with_splash
    run_script --handoff --early
    assert_stayed_stock
    assert_not_called '^mount '
    assert_not_called '^eips'
    assert_log 'no hook process recorded'
    teardown
}

t_early_fat_suspect() {
    for what in fsck_fail readonly_flag base_ro; do
        setup "early: stock FAT state suspect ($what) -> stock, lock kept (F2)"
        with_flag; with_rootfs
        case "$what" in
            fsck_fail)     mkdir -p "$SB/varlocal/system"; : >"$SB/varlocal/system/FSCK_FAIL_STARTUP" ;;
            readonly_flag) : >"$SB/varlocal/USERSTORE_READONLY" ;;
            base_ro)       mkdir -p "$SB/base-us"
                           echo "/dev/loop/0 $SB/base-us vfat ro,noatime,errors=remount-ro 0 0" >>"$SB/mounts" ;;
        esac
        run_script --early
        assert_stayed_stock
        assert_not_called '^setsid'
        assert_not_called '^mount '
        assert_lock_has 'user partition suspect'
        assert_log 'user partition suspect'
        bridge_again
        assert_not_called '^mount '
        teardown
    done
    setup "early: FAT error flag appears during the checks -> stock before the point of no return"
    with_flag; with_rootfs
    STUB_E2FSCK_TOUCH="$SB/varlocal/USERSTORE_READONLY"; export STUB_E2FSCK_TOUCH
    run_script --early
    assert_stayed_stock
    assert_request stock
    assert_called "^umount -d $SB/run/root"
    teardown
}

t_early_base_us() {
    setup "early: raw vfat mounted -> phase 1 and the handoff use /mnt/base-us, not FUSE (M2)"
    mkdir -p "$SB/base-us/kindling"
    echo "/dev/loop/0 $SB/base-us vfat rw,noatime,errors=remount-ro 0 0" >>"$SB/mounts"
    : >"$SB/base-us/kindling/boot.flag"; : >"$SB/base-us/kindling/rootfs.ext3"
    # The FUSE view must not be consulted: without a flag there it would say "no boot.flag".
    rm -f "$SB/us/kindling/boot.flag"
    run_script --early
    assert_rc0
    assert_called "^mount -t ext3 -o loop,rw,noatime $SB/base-us/kindling/rootfs.ext3 $SB/run/root"
    assert_called "^chroot $SB/run/root /etc/runit/2"
    assert_called "^mount -o bind $SB/base-us $SB/run/root/mnt/storage"
    assert_content "$SB/base-us/kindling/boot.attempts" 1
    assert_missing "$SB/us/kindling/boot.attempts"
    grep -q 'early: hook fired' "$SB/base-us/kindling/boot.log" && ok || bad "phase 1 did not log to base-us"
    grep -q 'early: hook: stop --no-wait' "$SB/base-us/kindling/boot.log" && ok || bad "phase 1's stop not logged on base-us"
    assert_missing "$SB/us/kindling/boot.log"
    teardown
}

t_early_counter_atomic() {
    setup "early: counter cannot be written -> stock, old counter intact, nothing stopped (M4)"
    with_flag; with_rootfs
    echo 1 >"$SB/us/kindling/boot.attempts"
    mkdir "$SB/us/kindling/boot.attempts.tmp"      # makes the temp write fail
    run_script --early
    assert_rc0
    assert_content "$SB/us/kindling/boot.attempts" 1
    assert_not_called '^stop '
    assert_not_called "^chroot .*/etc/runit"
    assert_request stock
    assert_log 'cannot record boot attempt'
    teardown
}

t_early_image_broken() {
    for what in mount e2fsck preflight runit1; do
        setup "early: broken image ($what) -> request stock, nothing stopped, no bridge retry"
        with_flag; with_rootfs
        case "$what" in
            mount)     STUB_MOUNT_FAIL_LOOP=1; export STUB_MOUNT_FAIL_LOOP ;;
            e2fsck)    STUB_E2FSCK_RC=4; export STUB_E2FSCK_RC ;;
            preflight) STUB_PREFLIGHT_FAIL=launcher; export STUB_PREFLIGHT_FAIL ;;
            runit1)    rm -f "$SB/tmpl/etc/runit/1" ;;
        esac
        run_script --early
        assert_stayed_stock
        assert_request stock
        assert_answer 'released stock'
        assert_not_called '^status system_setup'
        assert_gate_now start/running
        assert_lock_has early
        bridge_again
        assert_not_called '^mount '
        assert_not_called '^stop '
        teardown
    done
    setup "early: fresh update does not mount -> rolled back, request stock"
    with_flag; with_update
    STUB_MOUNT_FAIL_LOOP=1; export STUB_MOUNT_FAIL_LOOP
    run_script --early
    assert_stayed_stock
    assert_content "$SB/us/kindling/rootfs.ext3" old
    assert_content "$SB/us/kindling/rootfs.ext3.bad" new
    assert_request stock
    teardown
}

t_early_gate_not_held() {
    setup "early: system_setup not held (start/running) -> no stop, counter back, bridge path"
    with_flag; with_rootfs
    echo start/running >"$SB/gate"
    run_script --early
    assert_stayed_stock
    assert_called "^umount -d $SB/run/root"
    assert_answer 'released not-held system_setup start/running'
    assert_missing "$SB/run/attempted"
    assert_log 'although this hook should hold it'
    assert_log 'early mode does not work here'
    # framework_ready later: the bridge switches the old way.
    bridge_again
    assert_called '^stop framework'
    assert_called "^chroot $SB/run/root /etc/runit/2"
    assert_content "$SB/us/kindling/boot.attempts" 1
    teardown
}

t_early_stop_ignored() {
    for how in ignored failing; do
        setup "early: stop --no-wait $how -> unconfirmed, counter restored, bridge path"
        with_flag; with_rootfs
        echo 2 >"$SB/us/kindling/boot.attempts"
        case "$how" in
            ignored) STUB_GATE_STOP_IGNORED=1; export STUB_GATE_STOP_IGNORED ;;
            failing) STUB_GATE_STOP_RC=1; export STUB_GATE_STOP_RC ;;
        esac
        run_script --early
        assert_rc0
        assert_called '^stop --no-wait system_setup$'
        assert_answer 'unconfirmed *'
        assert_content "$SB/us/kindling/boot.attempts" 2
        assert_not_called '^chroot .*/etc/runit'
        assert_not_called '^start '
        assert_not_called '^reboot'
        assert_called "^umount -d $SB/run/root"
        assert_missing "$SB/run/attempted"
        assert_gate start/running
        assert_log 'not confirmed'
        assert_log 'early mode does not work here'
        teardown
    done
    setup "early: stop ignored, no previous counter -> counter removed again"
    with_flag; with_rootfs
    STUB_GATE_STOP_IGNORED=1; export STUB_GATE_STOP_IGNORED
    run_script --early
    assert_missing "$SB/us/kindling/boot.attempts"
    unset STUB_GATE_STOP_IGNORED
    bridge_again
    assert_called '^stop framework'
    teardown
}

t_early_fail_after_stop() {
    for what in bind stage1 stage1hang; do
        setup "early: failure after the stop ($what) -> cleanup, start system_setup only, hook re-runs"
        with_flag; with_rootfs; with_splash
        case "$what" in
            bind)   STUB_MOUNT_FAIL_BIND=/sys; export STUB_MOUNT_FAIL_BIND ;;
            stage1) STUB_STAGE1_FAIL=1; STUB_STAGE1_MOUNTS="/run /tmp"; export STUB_STAGE1_FAIL STUB_STAGE1_MOUNTS ;;
            stage1hang) STUB_STAGE1_HANG=1; KINDLING_STAGE1_LIMIT=1; export STUB_STAGE1_HANG KINDLING_STAGE1_LIMIT ;;
        esac
        t0="$(now)"
        run_script --early
        elapsed=$(( $(now) - t0 ))
        assert_rc0
        assert_called '^stop --no-wait system_setup$'
        assert_called '^start --no-wait system_setup$'
        assert_not_called '^start [^-]'
        assert_not_called '^start --no-wait [^s]'
        assert_order "^umount -d $SB/run/root\$" '^start --no-wait system_setup'
        wait_called "^eips -f -g $SB/stock-splash.png"
        assert_order '^start --no-wait system_setup' "^eips -f -g $SB/stock-splash.png"
        assert_not_called '^reboot'
        assert_gate start/running
        assert_content "$SB/us/kindling/boot.attempts" 1
        assert_lock_has early
        assert_log 'early: resuming the stock boot'
        assert_log 'stock boot resumed'
        # "starting system_setup" ran the hook again: it returned at once.
        assert_called '^hook --early'
        assert_log 'already attempted this boot'
        [ "$what" = stage1hang ] && { assert_log 'runit stage 1 failed (rc=137)'; [ "$elapsed" -le 8 ] && ok || bad "hung stage 1 not cut off (${elapsed}s)"; }
        teardown
    done
    setup "early: failure after the stop, system_setup does not come back -> reboot -f"
    with_flag; with_rootfs
    STUB_MOUNT_FAIL_BIND=/dev; STUB_GATE_START_FAIL=1; export STUB_MOUNT_FAIL_BIND STUB_GATE_START_FAIL
    run_script --early
    assert_called '^start --no-wait system_setup$'
    assert_called '^reboot -f'
    assert_content "$SB/us/kindling/boot.attempts" 1
    teardown
    setup "early: ... but an OTA is running -> no reboot"
    with_flag; with_rootfs
    STUB_MOUNT_FAIL_BIND=/dev; STUB_GATE_START_FAIL=1; STUB_OTA_AFTER_STOP="$SB/ota-running"
    export STUB_MOUNT_FAIL_BIND STUB_GATE_START_FAIL STUB_OTA_AFTER_STOP
    run_script --early
    assert_not_called '^reboot'
    assert_log 'NOT rebooting'
    teardown
}

t_early_hook_timeout() {
    setup "early: no request in time -> hook answers 'released timeout' and returns"
    with_flag; with_rootfs; with_splash
    KINDLING_DETACH=1; KINDLING_EARLY_WAIT=1; export KINDLING_DETACH KINDLING_EARLY_WAIT
    t0="$(now)"
    run_script --early         # setsid stub: the handoff never runs
    elapsed=$(( $(now) - t0 ))
    assert_rc0
    [ "$elapsed" -le 3 ] && ok || bad "hook waited ${elapsed}s with EARLY_WAIT=1"
    assert_called "^setsid .*$SB/run/emergency.sh --handoff --early"
    assert_answer 'released timeout'
    assert_not_called '^stop '
    assert_lock_has early
    assert_log 'no request from the handoff within 1s'
    # The slow handoff gets there afterwards: it leaves before touching anything (F1).
    : >"$SB/stub.log"
    KINDLING_DETACH=0; export KINDLING_DETACH
    run_script --handoff --early
    assert_rc0
    assert_not_called '^e2fsck'
    assert_not_called '^mount '
    assert_not_called '^eips'
    assert_not_called '^stop '
    assert_not_called '^chroot .*/etc/runit'
    assert_missing "$SB/us/kindling/boot.attempts"
    assert_log 'the hook stopped waiting (released timeout) before drawing the splash'
    bridge_again
    assert_not_called '^mount '
    teardown

    setup "early: hook gives up while the handoff checks the image -> unmounted, nothing counted (F1)"
    with_flag; with_rootfs
    # Phase 1 answers (gives up) while e2fsck runs.
    fake_hook 'sleep 30'
    STUB_E2FSCK_TOUCH="$SB/run/early.answer"; export STUB_E2FSCK_TOUCH
    run_script --handoff --early
    assert_rc0
    assert_called '^e2fsck'
    assert_not_called '^mount -t ext3'
    assert_not_called '^stop '
    assert_missing "$SB/us/kindling/boot.attempts"
    assert_log 'before mounting the image'
    teardown

    setup "early: hook times out just as the handoff is ready -> counter back, unmounted, no stop"
    with_flag; with_rootfs
    echo 1 >"$SB/us/kindling/boot.attempts"
    fake_hook "while [ ! -s $SB/run/early.request ]; do sleep 0.02; done; echo 'released timeout' >$SB/run/early.answer"
    run_script --handoff --early
    assert_rc0
    assert_called '^mount -t ext3'
    assert_called "^umount -d $SB/run/root"
    assert_not_called '^stop '
    assert_not_called '^chroot .*/etc/runit'
    assert_content "$SB/us/kindling/boot.attempts" 1
    assert_log 'the hook did not stop it (released timeout)'
    teardown

    setup "early: hook killed right after its stop, no answer -> gate stop/waiting, Code Kindling runs"
    with_flag; with_rootfs
    fake_hook "while [ ! -s $SB/run/early.request ]; do sleep 0.02; done; stop --no-wait system_setup"
    run_script --handoff --early
    assert_rc0
    assert_called "^chroot $SB/run/root /etc/runit/2"
    assert_content "$SB/us/kindling/boot.attempts" 1
    assert_log "hook answered 'nothing (hook gone)'"
    teardown

    setup "early: hook stops, then hangs (D-state) -> goal stop stays held: Code Kindling runs"
    with_flag; with_rootfs
    KINDLING_HOOK_LIMIT=1; export KINDLING_HOOK_LIMIT
    fake_hook "while [ ! -s $SB/run/early.request ]; do sleep 0.02; done; stop --no-wait system_setup; sleep 30"
    run_script --handoff --early
    assert_rc0
    assert_called "^chroot $SB/run/root /etc/runit/2"
    assert_log "still 'system_setup stop/starting' after"
    teardown

    # N1: no answer is not a clean "no": a stop may still be in flight, so
    # the gate is watched, and the attempt counts (repeats trip the guard).
    setup "early: hook killed before stopping, no answer -> gate watched, stock, counter kept (N1)"
    with_flag; with_rootfs
    fake_hook "while [ ! -s $SB/run/early.request ]; do sleep 0.02; done; exit 0"
    run_script --handoff --early
    assert_rc0
    assert_not_called '^stop '
    assert_not_called '^start '
    assert_not_called '^reboot'
    assert_not_called '^chroot .*/etc/runit'
    assert_content "$SB/us/kindling/boot.attempts" 1
    assert_log 'watching 2s for a stop that lands late'
    assert_log "the hook died after 'ready' without answering (no late stop within 2s)"
    assert_log 'boot.attempts kept at 1'
    assert_called "^umount -d $SB/run/root"
    teardown

    setup "early: hook stuck (never answers, never exits) -> handoff gives up, nothing stopped, counter kept"
    with_flag; with_rootfs
    KINDLING_HOOK_LIMIT=1; export KINDLING_HOOK_LIMIT
    fake_hook 'sleep 30'
    t0="$(now)"
    run_script --handoff --early
    elapsed=$(( $(now) - t0 ))
    assert_rc0
    [ "$elapsed" -le 6 ] && ok || bad "handoff waited ${elapsed}s for a stuck hook"
    assert_not_called '^stop '
    assert_not_called '^chroot .*/etc/runit'
    assert_content "$SB/us/kindling/boot.attempts" 1
    teardown

    setup "early: hook fires again after a lock (second start of system_setup) -> immediate"
    with_flag; with_rootfs
    echo early >"$SB/run/attempted"
    KINDLING_DETACH=1; export KINDLING_DETACH
    run_script --early
    assert_rc0
    assert_not_called '^setsid'
    assert_missing "$SB/run/early.answer"
    teardown
}

t_early_detached_spawn() {
    setup "early: detached spawn passes --early to the handoff"
    with_flag; with_rootfs
    KINDLING_DETACH=1; KINDLING_EARLY_WAIT=1; export KINDLING_DETACH KINDLING_EARLY_WAIT
    run_script --early
    assert_called "^setsid .*/sh $SB/run/emergency.sh --handoff --early\$"
    assert_exists "$SB/run/emergency.sh"
    teardown
    setup "bridge: detached spawn has no --early"
    with_flag; with_rootfs
    KINDLING_DETACH=1; export KINDLING_DETACH
    run_script
    i=0; while [ $i -lt 20 ] && ! grep -q '^setsid' "$SB/stub.log"; do sleep 0.1 2>/dev/null || sleep 1; i=$((i + 1)); done
    assert_called "^setsid .*/sh $SB/run/emergency.sh --handoff\$"
    assert_missing "$SB/run/early.hook"
    teardown
}

t_early_governor() {
    gov_setup() {
        mkdir -p "$SB/sys/devices/system/cpu/cpu0/cpufreq"
        echo performance >"$SB/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor"
        KINDLING_GOVERNOR_DELAY=0; export KINDLING_GOVERNOR_DELAY
    }
    gov() { cat "$SB/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor"; }
    setup "early: cpu0 back to ondemand (stock home_wait never runs)"
    with_flag; with_rootfs; gov_setup
    run_script --early
    i=0; while [ $i -lt 40 ] && [ "$(gov)" != ondemand ]; do sleep 0.05 2>/dev/null || sleep 1; i=$((i + 1)); done
    [ "$(gov)" = ondemand ] && ok || bad "governor is '$(gov)', expected ondemand"
    assert_log 'governor -> ondemand'
    teardown
    setup "early: image broken -> governor untouched (stock home_wait will run)"
    with_flag; with_rootfs; gov_setup
    STUB_MOUNT_FAIL_LOOP=1; export STUB_MOUNT_FAIL_LOOP
    run_script --early
    sleep 0.2 2>/dev/null || sleep 1
    [ "$(gov)" = performance ] && ok || bad "governor changed on a stock outcome"
    teardown
    setup "bridge: governor untouched (home_wait already ran)"
    with_flag; with_rootfs; gov_setup
    run_script
    sleep 0.2 2>/dev/null || sleep 1
    [ "$(gov)" = performance ] && ok || bad "bridge mode changed the governor"
    unset KINDLING_GOVERNOR_DELAY
    teardown
}

t_early_concurrent() {
    for outcome in go stock; do
        setup "early: real detached handoff (setsid), hook holds the gate until the answer ($outcome)"
        with_flag; with_rootfs
        KINDLING_DETACH=1; STUB_SETSID_RUN=1
        export KINDLING_DETACH STUB_SETSID_RUN
        [ "$outcome" = stock ] && { STUB_PREFLIGHT_FAIL=sh; export STUB_PREFLIGHT_FAIL; }
        t0="$(now)"
        run_script --early
        elapsed=$(( $(now) - t0 ))
        assert_rc0
        [ "$elapsed" -lt 8 ] && ok || bad "hook took ${elapsed}s"
        if [ "$outcome" = go ]; then
            assert_answer 'stopped *'
            assert_called '^stop --no-wait system_setup$'
            # Let the background handoff finish (stub reboot) before cleaning up.
            i=0; while [ $i -lt 100 ] && ! grep -q '^reboot -f' "$SB/stub.log"; do sleep 0.05 2>/dev/null || sleep 1; i=$((i + 1)); done
            assert_called '^reboot -f'
            assert_called "^chroot $SB/run/root /etc/runit/2"
        else
            assert_answer 'released stock'
            assert_not_called '^stop '
            sleep 1
        fi
        unset STUB_SETSID_RUN
        teardown
    done
}

# ===========================================================================
# install-early-boot.sh / uninstall-early-boot.sh (stub ssh, fake device)
# ===========================================================================
dev_setup() {
    setup "$1"
    D="$SB/dev"
    mkdir -p "$D/etc/upstart" "$D/tmp" "$D/mnt/us" "$D/mnt/base-us" "$D/proc"
    echo 'start on battery_ready and loaded_touch' >"$D/etc/upstart/system_setup.conf"
    echo 'start on started system_setup' >"$D/etc/upstart/devcap.conf"
    printf '#!/bin/sh\nKINDLING_EARLY_API=1\n' >"$D/mnt/base-us/emergency.sh"
    cp "$D/mnt/base-us/emergency.sh" "$D/mnt/us/emergency.sh"
    printf 'rootfs / rootfs rw 0 0\n/dev/root / ext3 ro,noatime,nodiratime 0 0\n' >"$D/mounts"
    echo 'console=ttymxc0,115200 root=/dev/mmcblk0p1 ro debug' >"$D/proc/cmdline"
    REMOTE_ROOT="$D"; REMOTE_MOUNTS="$D/mounts"; REMOTE_UPTIME=/proc/uptime; EARLY_VERIFY_TRIES=1
    export REMOTE_ROOT REMOTE_MOUNTS REMOTE_UPTIME EARLY_VERIFY_TRIES
    unset DRY_RUN
}
dev_teardown() { unset REMOTE_ROOT REMOTE_MOUNTS REMOTE_UPTIME EARLY_VERIFY_TRIES STUB_JOBS_DIR; teardown; }
run_host() {
    # shellcheck disable=SC2086
    PATH="$STUBS:$PATH" KINDLE_IP=10.9.9.9 $TEST_SH "$@" >"$SB/out" 2>&1
    RC=$?
}
assert_out()     { grep -q -- "$1" "$SB/out" && ok || bad "output lacks '$1': $(tail -n 3 "$SB/out")"; }
assert_rc_fail() { [ "$RC" != 0 ] && ok || bad "expected failure, got rc 0: $(tail -n 3 "$SB/out")"; }
assert_root_ro() { grep -q '^/dev/root / ext3 ro,' "$D/mounts" && ok || bad "device / not read-only: $(grep /dev/root "$D/mounts")"; }
job_md5() { md5sum <"$JOB" | cut -d' ' -f1; }

t_install() {
    dev_setup "install: happy path"
    run_host "$INSTALL"
    assert_rc0
    assert_exists "$D/etc/upstart/kindling-early.conf"
    [ "$(md5sum <"$D/etc/upstart/kindling-early.conf" | cut -d' ' -f1)" = "$(job_md5)" ] && ok || bad "installed file differs"
    assert_missing "$D/etc/upstart/kindling-early.conf.tmp"
    assert_missing "$D/tmp/kindling-early.conf.upload"
    assert_root_ro
    assert_order '^mntroot rw' '^mntroot ro'
    assert_called '^status kindling-early'
    assert_out 'upstart loaded it'
    # Nothing else on p1 changed.
    [ "$(ls "$D/etc/upstart" | tr '\n' ' ')" = "devcap.conf kindling-early.conf system_setup.conf " ] && ok ||
        bad "unexpected files in /etc/upstart: $(ls "$D/etc/upstart")"
    # Again: identical, so no remount at all.
    : >"$SB/stub.log"
    run_host "$INSTALL"
    assert_rc0
    assert_out 'already installed'
    assert_not_called '^mntroot'
    dev_teardown

    dev_setup "install: --dry-run runs nothing"
    run_host "$INSTALL" --dry-run
    assert_rc0
    assert_not_called '^ssh'
    assert_missing "$D/etc/upstart/kindling-early.conf"
    assert_out 'mntroot rw'
    assert_out 'mntroot ro'
    assert_out "$(job_md5)"
    assert_out 'kindling-early.conf.tmp'
    dev_teardown

    dev_setup "install: upload corrupted -> refused, p1 untouched"
    STUB_SSH_CORRUPT=1; export STUB_SSH_CORRUPT
    run_host "$INSTALL"
    assert_rc_fail
    assert_out 'checksum mismatch'
    assert_missing "$D/etc/upstart/kindling-early.conf"
    assert_missing "$D/tmp/kindling-early.conf.upload"
    assert_not_called '^mntroot'
    assert_root_ro
    dev_teardown

    dev_setup "install: job with a syntax error -> refused before ssh"
    sed 's/|| true/|| if then/' "$JOB" >"$SB/bad.conf"
    run_host "$INSTALL" --job "$SB/bad.conf"
    assert_rc_fail
    assert_not_called '^ssh'
    assert_out 'failed the upstart checks'
    dev_teardown

    for mut in respawn notimeout gate; do
        dev_setup "install: unsafe job ($mut) -> refused before ssh"
        case "$mut" in
            respawn)   sed 's/^task$/respawn/' "$JOB" >"$SB/bad.conf" ;;
            notimeout) sed 's#/usr/bin/timeout -t 45 -s KILL ##' "$JOB" >"$SB/bad.conf" ;;
            gate)      sed 's/^start on starting system_setup$/start on started filesystems/' "$JOB" >"$SB/bad.conf" ;;
        esac
        run_host "$INSTALL" --job "$SB/bad.conf"
        assert_rc_fail
        assert_not_called '^ssh'
        dev_teardown
    done

    dev_setup "install: not stock (Code Kindling root) -> refused"
    rm -f "$D/etc/upstart/system_setup.conf"
    run_host "$INSTALL"
    assert_rc_fail
    assert_out 'not running stock'
    assert_not_called '^mntroot'
    dev_teardown

    dev_setup "install: different upstart graph -> refused, --force installs"
    echo 'start on started foo' >"$D/etc/upstart/devcap.conf"
    run_host "$INSTALL"
    assert_rc_fail
    assert_out 'upstart graph differs'
    assert_missing "$D/etc/upstart/kindling-early.conf"
    run_host "$INSTALL" --force
    assert_rc0
    assert_exists "$D/etc/upstart/kindling-early.conf"
    dev_teardown

    dev_setup "install: timeout without -t (newer busybox) -> refused"
    STUB_TIMEOUT_NEW=1; export STUB_TIMEOUT_NEW
    run_host "$INSTALL"
    unset STUB_TIMEOUT_NEW
    assert_rc_fail
    assert_out "does not accept '-t'"
    dev_teardown

    dev_setup "install: OTA running -> refused"
    STUB_OTA_RUNNING=1; export STUB_OTA_RUNNING
    run_host "$INSTALL"
    assert_rc_fail
    assert_out 'OTA'
    assert_not_called '^mntroot'
    dev_teardown

    dev_setup "install: / already read-write -> refused"
    sed -i 's#ext3 ro,#ext3 rw,#' "$D/mounts"
    run_host "$INSTALL"
    assert_rc_fail
    assert_out 'read-write right now'
    assert_not_called '^mntroot'
    dev_teardown

    dev_setup "install: mntroot rw fails -> nothing installed, still ro"
    STUB_MNTROOT_FAIL=rw; export STUB_MNTROOT_FAIL
    run_host "$INSTALL"
    assert_rc_fail
    assert_out 'could not remount / read-write'
    assert_missing "$D/etc/upstart/kindling-early.conf"
    assert_missing "$D/etc/upstart/kindling-early.conf.tmp"
    assert_root_ro
    dev_teardown

    dev_setup "install: mntroot ro fails -> loud warning"
    STUB_MNTROOT_FAIL=ro; export STUB_MNTROOT_FAIL
    run_host "$INSTALL"
    assert_out 'not read-only'
    dev_teardown

    dev_setup "install: upstart does not load it -> removed again, no automatic reload (F3)"
    STUB_UPSTART_REJECT=1; export STUB_UPSTART_REJECT
    run_host "$INSTALL"
    assert_rc_fail
    assert_out 'did not pick up'
    assert_out 'Retry with --reload'
    assert_not_called '^initctl reload-configuration'
    assert_missing "$D/etc/upstart/kindling-early.conf"
    assert_root_ro
    dev_teardown

    dev_setup "install: --reload -> one reload-configuration, then removed if still not loaded (F3)"
    STUB_UPSTART_REJECT=1; export STUB_UPSTART_REJECT
    run_host "$INSTALL" --reload
    assert_rc_fail
    assert_called '^initctl reload-configuration'
    [ "$(grep -c '^initctl reload-configuration' "$SB/stub.log")" = 1 ] && ok || bad "reload-configuration not run exactly once"
    assert_missing "$D/etc/upstart/kindling-early.conf"
    dev_teardown

    dev_setup "install: timeout does not kill (F4) -> refused before any change"
    STUB_TIMEOUT_NOKILL=1; export STUB_TIMEOUT_NOKILL
    run_host "$INSTALL"
    assert_rc_fail
    assert_out "did not kill within 3 s"
    assert_not_called '^mntroot'
    assert_missing "$D/etc/upstart/kindling-early.conf"
    dev_teardown

    dev_setup "install: timeout kills far too late (F4) -> refused"
    : >"$SB/uptime.dev"; echo "500.00 1.00" >"$SB/uptime.dev"
    REMOTE_UPTIME="$SB/uptime.dev"; STUB_UPTIME_FILE="$SB/uptime.dev"; STUB_TIMEOUT_BUMP=9
    export REMOTE_UPTIME STUB_UPTIME_FILE STUB_TIMEOUT_BUMP
    run_host "$INSTALL"
    assert_rc_fail
    assert_out "did not kill within 3 s"
    assert_not_called '^mntroot'
    STUB_UPTIME_FILE="$SB/uptime"; export STUB_UPTIME_FILE
    dev_teardown

    dev_setup "install: the measured kill passes on a normal device (F4)"
    run_host "$INSTALL" --dry-run
    assert_out "timeout -t 1 -s KILL /bin/sh -c 'sleep 5'"
    dev_teardown

    dev_setup "install: old emergency.sh on the device -> warning, still installed"
    printf '#!/bin/sh\necho old\n' >"$D/mnt/base-us/emergency.sh"
    run_host "$INSTALL"
    assert_rc0
    assert_out 'lacks KINDLING_EARLY_API=1'
    dev_teardown

    dev_setup "install: device unreachable -> error"
    STUB_SSH_DOWN=1; export STUB_SSH_DOWN
    run_host "$INSTALL"
    assert_rc_fail
    assert_out 'cannot reach'
    dev_teardown
}

t_check_only() {
    dev_setup "install --check-only: read-only pre-checks, nothing changed"
    mkdir -p "$D/var/local/system" "$D/sys/class/power_supply/max77696-charger" "$D/mnt/base-us/kindling"
    echo 1 >"$D/sys/class/power_supply/max77696-charger/online"
    printf 'rootfs / rootfs rw 0 0\n/dev/root / ext3 ro,noatime,nodiratime,barrier=0,data=writeback 0 0\nfsp /mnt/us fuse.fsp rw,nosuid 0 0\n/dev/loop/0 /mnt/base-us vfat rw,noatime,errors=remount-ro 0 0\n' >"$D/mounts"
    tree0="$(cd "$D" && find . -exec ls -ld {} + | sort | md5sum)"
    run_host "$INSTALL" --check-only
    tree1="$(cd "$D" && find . -exec ls -ld {} + | sort | md5sum)"
    [ "$tree0" = "$tree1" ] && ok || bad "--check-only changed the device tree"
    assert_not_called '^mntroot'
    assert_not_called '^start '
    assert_not_called '^stop '
    assert_not_called '^initctl reload'
    assert_not_called '^eips'
    assert_out '^PASS C1 initctl version'
    assert_out '^FAIL C2 md5 /sbin/init.exe'            # the fake device has no stock binaries
    assert_out '^PASS C3 / mount'
    assert_out '^INFO C3 p1 uses barrier=0'
    assert_out '^PASS C3 kernel command line'
    assert_out '^PASS C4 /mnt/base-us'
    assert_out '^PASS C4 no /var/local/system/FSCK_FAIL_STARTUP'
    assert_out '^PASS C5 no OTA pending'
    assert_out '^PASS C6 timeout -t 2 -s KILL: rc=137'
    assert_out '^PASS C6 the shell under timeout is killed'
    assert_out '^PASS C7 grep -q -x'
    assert_out '^PASS C9 charger online'
    assert_out '^MANUAL C10 eips'
    assert_out '^SUMMARY pass='
    assert_rc_fail                                     # some FAILs on a fake device
    assert_out 'some checks FAILED'
    dev_teardown

    dev_setup "install --check-only: FAT flag and pending OTA are reported"
    mkdir -p "$D/var/local/system"; : >"$D/var/local/system/FSCK_FAIL_STARTUP"; : >"$D/mnt/base-us/update_kindle.bin"
    run_host "$INSTALL" --check-only
    assert_out '^FAIL C4 /var/local/system/FSCK_FAIL_STARTUP exists'
    assert_out '^FAIL C5 OTA pending'
    dev_teardown

    dev_setup "install --check-only --dry-run: prints the script, runs nothing"
    run_host "$INSTALL" --check-only --dry-run
    assert_rc0
    assert_not_called '^ssh'
    assert_out 'C6'
    dev_teardown
}

t_uninstall() {
    dev_setup "uninstall: removes the job, / back to ro"
    cp "$JOB" "$D/etc/upstart/kindling-early.conf"
    : >"$D/etc/upstart/kindling-early.conf.tmp"
    run_host "$UNINSTALL"
    assert_rc0
    assert_missing "$D/etc/upstart/kindling-early.conf"
    assert_missing "$D/etc/upstart/kindling-early.conf.tmp"
    assert_exists "$D/etc/upstart/system_setup.conf"
    assert_root_ro
    assert_order '^mntroot rw' '^mntroot ro'
    assert_out 'no longer knows kindling-early'
    dev_teardown

    dev_setup "uninstall: --dry-run runs nothing"
    cp "$JOB" "$D/etc/upstart/kindling-early.conf"
    run_host "$UNINSTALL" --dry-run
    assert_rc0
    assert_not_called '^ssh'
    assert_exists "$D/etc/upstart/kindling-early.conf"
    assert_out 'rm -f'
    dev_teardown

    dev_setup "uninstall: not installed -> no remount"
    run_host "$UNINSTALL"
    assert_rc0
    assert_out 'nothing to do'
    assert_not_called '^mntroot'
    dev_teardown

    dev_setup "uninstall: not stock -> refused"
    rm -f "$D/etc/upstart/system_setup.conf"
    run_host "$UNINSTALL"
    assert_rc_fail
    assert_out 'chroot /proc/1/root'
    dev_teardown

    dev_setup "uninstall: mntroot rw fails -> error, file kept, ro"
    cp "$JOB" "$D/etc/upstart/kindling-early.conf"
    STUB_MNTROOT_FAIL=rw; export STUB_MNTROOT_FAIL
    run_host "$UNINSTALL"
    assert_rc_fail
    assert_exists "$D/etc/upstart/kindling-early.conf"
    assert_root_ro
    dev_teardown
}

# ===========================================================================
# Review findings S1 / S2 / M1: regression tests (they fail on the switcher
# and installer from before the fixes; see the early boot design).
# ===========================================================================
t_early_s1_status_after_stop() {
    setup "S1: status fails once right after the stop -> Code Kindling runs, counter kept"
    with_flag; with_rootfs
    echo 1 >"$SB/us/kindling/boot.attempts"
    STUB_GATE_STATUS_FAIL=1; export STUB_GATE_STATUS_FAIL
    run_script --early
    assert_rc0
    assert_called '^stop --no-wait system_setup$'
    assert_called "^chroot $SB/run/root /etc/runit/2"
    assert_content "$SB/us/kindling/boot.attempts" 2
    assert_lock_has early
    assert_not_called '^start '
    assert_gate stop/waiting
    teardown

    setup "S1: status never answers after the stop -> stock resumed, counter kept"
    with_flag; with_rootfs
    echo 1 >"$SB/us/kindling/boot.attempts"
    STUB_GATE_STATUS_FAIL=999; export STUB_GATE_STATUS_FAIL
    run_script --early
    assert_rc0
    assert_not_called "^chroot .*/etc/runit"
    assert_called '^start --no-wait system_setup$'
    assert_not_called '^reboot'
    assert_content "$SB/us/kindling/boot.attempts" 2
    assert_lock_has early
    teardown

    setup "S1: ... and start fails as well -> reboot -f, counter kept"
    with_flag; with_rootfs
    echo 1 >"$SB/us/kindling/boot.attempts"
    STUB_GATE_STATUS_FAIL=999; STUB_GATE_START_FAIL=1; export STUB_GATE_STATUS_FAIL STUB_GATE_START_FAIL
    run_script --early
    assert_rc0
    assert_not_called "^chroot .*/etc/runit"
    assert_called '^reboot -f'
    assert_content "$SB/us/kindling/boot.attempts" 2
    teardown
}

t_early_s2_released_before_stop() {
    setup "S2: gate released right after status said start/starting -> no Code Kindling next to the stack"
    with_flag; with_rootfs
    echo 1 >"$SB/us/kindling/boot.attempts"
    STUB_GATE_RELEASE_AFTER_STATUS=1; export STUB_GATE_RELEASE_AFTER_STATUS
    run_script --early
    assert_rc0
    assert_not_called "^chroot $SB/run/root /etc/runit/1"
    assert_not_called '^mount -o bind /proc'
    assert_called '^reboot -f'
    assert_not_called '^start '
    assert_content "$SB/us/kindling/boot.attempts" 2
    assert_log 'Amazon UI stack started'
    teardown
}

t_m1_ssh_drop() {
    dev_setup "M1 install: ssh drops under the install script (SIGPIPE) -> / back to ro, state re-checked"
    STUB_SSH_DROP='*OK installed*'; export STUB_SSH_DROP
    run_host "$INSTALL"
    assert_called '^ssh-dropped'
    assert_root_ro
    assert_exists "$D/etc/upstart/kindling-early.conf"
    assert_missing "$D/etc/upstart/kindling-early.conf.tmp"
    assert_rc0
    assert_out 'confirmation was lost'
    dev_teardown

    dev_setup "M1 install: session hangs up right after mntroot rw -> / back to ro, nothing installed"
    STUB_MNTROOT_HUP=rw; export STUB_MNTROOT_HUP
    run_host "$INSTALL"
    assert_called '^mntroot-hup'
    assert_root_ro
    assert_rc_fail
    assert_missing "$D/etc/upstart/kindling-early.conf"
    assert_missing "$D/etc/upstart/kindling-early.conf.tmp"
    dev_teardown

    dev_setup "M1 uninstall: session hangs up right after mntroot rw -> / back to ro"
    cp "$JOB" "$D/etc/upstart/kindling-early.conf"
    STUB_MNTROOT_HUP=rw; export STUB_MNTROOT_HUP
    run_host "$UNINSTALL"
    assert_called '^mntroot-hup'
    assert_root_ro
    dev_teardown

    dev_setup "M1 uninstall: ssh drops under the removal (SIGPIPE) -> / back to ro, state re-checked"
    cp "$JOB" "$D/etc/upstart/kindling-early.conf"
    STUB_SSH_DROP='*OK removed*'; export STUB_SSH_DROP
    run_host "$UNINSTALL"
    assert_called '^ssh-dropped'
    assert_root_ro
    assert_missing "$D/etc/upstart/kindling-early.conf"
    assert_rc0
    dev_teardown
}

# ===========================================================================
# rehearse-early-gate.sh (stub ssh, fake device, stubs/_fakejobs as upstart)
# ===========================================================================
REHEARSE="$ROOT/scripts/rehearse-early-gate.sh"
rehearse_env() {
    REHEARSE_TIMEOUT="$STUBS/timeout"; REHEARSE_TICK_US=100000
    REHEARSE_F_ROUNDS=1; REHEARSE_F_CALLS=20; REHEARSE_RETRIES=20; REHEARSE_RETRY_SECS=1
    STUB_USLEEP_REAL=1; STUB_SETSID_RUN=1; STUB_JOBS_DIR="$D/.upstart"
    export REHEARSE_TIMEOUT REHEARSE_TICK_US REHEARSE_F_ROUNDS REHEARSE_F_CALLS REHEARSE_RETRIES \
           REHEARSE_RETRY_SECS STUB_USLEEP_REAL STUB_SETSID_RUN STUB_JOBS_DIR
}
rehearse_unenv() {
    unset REHEARSE_TIMEOUT REHEARSE_TICK_US REHEARSE_F_ROUNDS REHEARSE_F_CALLS REHEARSE_RETRIES \
          REHEARSE_RETRY_SECS STUB_USLEEP_REAL STUB_SETSID_RUN STUB_SSH_DROP STUB_SSH_DOWN_IF \
          STUB_JOBS_NOBLOCK STUB_MNTROOT_HUP
}
assert_not_out() { grep -q -- "$1" "$SB/out" && bad "output has '$1': $(grep -- "$1" "$SB/out" | head -n 2)" || ok; }
assert_dev_clean() {
    ls "$D"/etc/upstart/kgt-* >/dev/null 2>&1 && bad "dummy jobs left on p1: $(ls "$D"/etc/upstart/kgt-*)" || ok
    assert_root_ro
}
# The device side runs detached: wait (<= 30 s) for it to finish by itself.
wait_device_done() {
    _w=0
    while [ "$_w" -lt 300 ] && ! cat "$D"/tmp/kgt-rehearse.*.out 2>/dev/null | grep -q '^KGT-DONE'; do
        sleep 0.1 2>/dev/null || sleep 1
        _w=$((_w + 1))
    done
    cat "$D"/tmp/kgt-rehearse.*.out 2>/dev/null | grep -q '^KGT-DONE' && ok || bad "device side never finished"
}

t_rehearse() {
    dev_setup "rehearsal: every test passes on an upstart that behaves like 0.6.6; cleaned up"
    rehearse_env
    run_host "$REHEARSE" --hold 2
    assert_rc0
    for tt in T0 R0 A B C D E F; do assert_out "^PASS $tt "; done
    assert_not_out '^FAIL'
    assert_out 'rehearsal PASSED'
    assert_out '^CLEANUP / is read-only'
    assert_out 'verified: no dummy job files on p1'
    assert_dev_clean
    assert_order '^mntroot rw' '^mntroot ro'
    # Only the dummy jobs were ever started or stopped.
    assert_not_called '^start .*system_setup'
    assert_not_called '^stop .*system_setup'
    grep '^\(start\|stop\) ' "$SB/stub.log" | grep -v ' kgt-target$' | grep -q . && bad "a non-dummy job was started/stopped" || ok
    # The generated dummy jobs pass the same upstart 0.6.6 checks as the hook,
    # and neither starts on a real stock event.
    # shellcheck source=scripts/lib/upstart-check.sh
    . "$ROOT/scripts/lib/upstart-check.sh"
    for c in kgt-target kgt-hook; do
        if [ -f "$D/.upstart/seen/$c.conf" ] && UPSTART_KNOWN_JOBS=kgt-target upstart_check "$D/.upstart/seen/$c.conf"; then ok
        else bad "generated $c.conf missing or fails upstart_check"; fi
    done
    grep -q '^start on' "$D/.upstart/seen/kgt-target.conf" && bad "kgt-target has a 'start on' (must be manual only)" || ok
    [ "$(grep '^start on' "$D/.upstart/seen/kgt-hook.conf")" = "start on starting kgt-target" ] && ok || bad "kgt-hook must only 'start on starting kgt-target'"
    grep -q '^task$' "$D/.upstart/seen/kgt-hook.conf" && ok || bad "kgt-hook is not a task"
    rehearse_unenv
    dev_teardown

    dev_setup "rehearsal: an upstart whose 'starting' does not block -> FAIL, do not install, cleaned up"
    rehearse_env
    STUB_JOBS_NOBLOCK=1; export STUB_JOBS_NOBLOCK
    run_host "$REHEARSE" --hold 2 --only "R0 A B"
    assert_rc_fail
    assert_out '^FAIL A target held'
    assert_out '^FAIL B'
    assert_out 'do NOT install'
    assert_dev_clean
    rehearse_unenv
    dev_teardown

    dev_setup "rehearsal: ssh drops while following -> reconnects, collects the result, cleaned up (M1)"
    rehearse_env
    STUB_SSH_DROP='*KGT-FOLLOW*'; export STUB_SSH_DROP
    run_host "$REHEARSE" --hold 2 --only "R0 B E"
    assert_called '^ssh-dropped'
    assert_out 'lost the device output'
    assert_out 'device output (complete)'
    assert_out '^PASS E holder'
    assert_rc0
    assert_dev_clean
    rehearse_unenv
    dev_teardown

    dev_setup "rehearsal: device unreachable after the drop -> state unknown; the device cleans up by itself (M1)"
    rehearse_env
    STUB_SSH_DROP='*KGT-FOLLOW*'; STUB_SSH_DOWN_IF="$SB/stub.log.dropped"; REHEARSE_RETRIES=2
    export STUB_SSH_DROP STUB_SSH_DOWN_IF REHEARSE_RETRIES
    run_host "$REHEARSE" --hold 2 --only "R0 B"
    assert_rc_fail
    assert_out 'UNKNOWN'
    assert_out 'rehearse-early-gate.sh --cleanup'
    wait_device_done
    assert_dev_clean
    rehearse_unenv
    dev_teardown

    dev_setup "rehearsal: the device side is hung up right after mntroot rw -> still cleaned up (M1)"
    rehearse_env
    STUB_MNTROOT_HUP=rw; export STUB_MNTROOT_HUP
    run_host "$REHEARSE" --hold 2 --only "R0"
    assert_called '^mntroot-hup'
    assert_out 'KGT-INTERRUPTED'
    assert_rc_fail
    assert_dev_clean
    rehearse_unenv
    dev_teardown

    dev_setup "rehearsal: --cleanup removes leftovers and puts / back to ro"
    rehearse_env
    printf 'description "left over"\n' >"$D/etc/upstart/kgt-target.conf"
    : >"$D/etc/upstart/kgt-hook.conf.tmp"
    sed -i 's#ext3 ro,#ext3 rw,#' "$D/mounts"
    run_host "$REHEARSE" --cleanup
    assert_rc0
    assert_out '^CLEANUP dummy job files removed'
    assert_dev_clean
    assert_exists "$D/etc/upstart/system_setup.conf"
    rehearse_unenv
    dev_teardown

    dev_setup "rehearsal: --dry-run prints the device script, runs nothing"
    run_host "$REHEARSE" --dry-run
    assert_rc0
    assert_not_called '^ssh'
    assert_out 'start on starting kgt-target'
    assert_out '\$TO -t \$HOLD -s KILL'
    assert_out 'dry run complete'
    dev_teardown

    dev_setup "rehearsal: refuses when / is read-write or the device is not stock"
    sed -i 's#ext3 ro,#ext3 rw,#' "$D/mounts"
    run_host "$REHEARSE"
    assert_rc_fail
    assert_out 'not read-only'
    assert_not_called '^mntroot'
    rm -f "$D/etc/upstart/system_setup.conf"
    run_host "$REHEARSE"
    assert_rc_fail
    assert_out 'not running stock'
    dev_teardown
}

# ===========================================================================
# Re-review findings N1-N7 (early-rereview-report.md): regression tests
# ===========================================================================
t_n1_late_stop() {
    # x1b: phase 1 SIGKILLed while its stop is in flight; upstart processes
    # that stop only after the handoff saw goal start. Before the fix: undo,
    # counter 2 -> 1, then system_setup stop/waiting next to the started
    # stack, no Code Kindling, no reboot.
    setup "N1 x1b: hook gone with its stop in flight; the stop lands after the settle -> reboot -f, counter kept"
    with_flag; with_rootfs
    echo 1 >"$SB/us/kindling/boot.attempts"
    STUB_GATE_STOP_LATE=2; export STUB_GATE_STOP_LATE
    fake_hook "while [ ! -s $SB/run/early.request ]; do sleep 0.02; done; stop --no-wait system_setup"
    run_script --handoff --early
    assert_rc0
    assert_log "hook answered 'nothing (hook gone)'"
    assert_log 'watching 2s for a stop that lands late'
    assert_log "late stop: system_setup went from 'system_setup start/running' to 'system_setup stop/waiting'"
    assert_log 'the stock stack is half started; rebooting'
    assert_called '^reboot -f'
    assert_not_called '^start '
    assert_not_called '^chroot .*/etc/runit'
    assert_content "$SB/us/kindling/boot.attempts" 2
    assert_gate stop/waiting
    assert_exists "$SB/stack-started"
    teardown

    setup "N1: the stop lands late but the stack never started -> stock resumed, counter kept"
    with_flag; with_rootfs
    echo 1 >"$SB/us/kindling/boot.attempts"
    STUB_GATE_STOP_LATE=2; export STUB_GATE_STOP_LATE
    KINDLING_EARLY_STACK_JOBS=nothing-runs; export KINDLING_EARLY_STACK_JOBS
    echo early >"$SB/run/attempted"      # phase 1's lock: the resumed hook returns at once
    fake_hook "while [ ! -s $SB/run/early.request ]; do sleep 0.02; done; stop --no-wait system_setup"
    run_script --handoff --early
    unset KINDLING_EARLY_STACK_JOBS
    assert_rc0
    assert_log 'late stop'
    assert_called '^start --no-wait system_setup$'
    assert_called '^hook --early'
    assert_log 'already attempted this boot'
    assert_log 'stock boot resumed'
    assert_not_called '^reboot'
    assert_content "$SB/us/kindling/boot.attempts" 2
    teardown

    # The real phase 1 against a stalled upstart: its stop hangs, is killed
    # after IC_LIMIT (no 45 s SIGKILL of phase 1 itself), it still answers,
    # and the request it had sent is processed late.
    setup "N1: phase 1's stop hangs -> killed after IC_LIMIT, phase 1 answers; late stop -> reboot -f, counter kept"
    with_flag; with_rootfs
    echo 1 >"$SB/us/kindling/boot.attempts"
    KINDLING_IC_LIMIT=1; STUB_GATE_STOP_LATE=2; STUB_GATE_STOP_HANG=1
    export KINDLING_IC_LIMIT STUB_GATE_STOP_LATE STUB_GATE_STOP_HANG
    t0="$(now)"
    run_script --early
    elapsed=$(( $(now) - t0 ))
    assert_rc0
    [ "$elapsed" -le 10 ] && ok || bad "took ${elapsed}s"
    assert_called '^timeout -t 1 -s KILL stop --no-wait system_setup$'
    assert_answer 'unconfirmed rc=137 *'
    assert_log 'early: hook: stop --no-wait system_setup (rc=137) while holding it'
    assert_log 'late stop'
    assert_called '^reboot -f'
    assert_not_called '^chroot .*/etc/runit'
    assert_content "$SB/us/kindling/boot.attempts" 2
    teardown

    # Cut off by our timeout: upstart may still hold the request, so it is
    # not a clean "no": counter and lock kept, the bridge does not switch.
    setup "N1: ... and the queued stop never lands -> stock, counter and lock kept"
    with_flag; with_rootfs
    echo 1 >"$SB/us/kindling/boot.attempts"
    KINDLING_IC_LIMIT=1; STUB_GATE_STOP_LATE=999; STUB_GATE_STOP_HANG=1
    export KINDLING_IC_LIMIT STUB_GATE_STOP_LATE STUB_GATE_STOP_HANG
    run_script --early
    assert_rc0
    assert_answer 'unconfirmed rc=137 *'
    assert_not_called '^reboot'
    assert_not_called '^start '
    assert_content "$SB/us/kindling/boot.attempts" 2
    assert_lock_has early
    assert_log "the hook's stop was cut off (upstart stalled"
    assert_log 'boot.attempts kept at 2'
    bridge_again
    assert_not_called '^stop '
    assert_log 'already attempted this boot'
    teardown

    # Late-stop guard: upstart answers so slowly that less than
    # 2 * IC_LIMIT + EARLY_CONFIRM + 5 = 18 s are left before the hook's
    # 45 s kill when phase 1 would stop: it does not send the stop at all.
    # (One status call: T0 100 -> uptime >= 128, past 100 + 45 - 18 = 127.)
    setup "N1: phase 1 too close to the hook's kill -> 'released late', no stop sent, stock, counter back"
    with_flag; with_rootfs
    echo 1 >"$SB/us/kindling/boot.attempts"
    STUB_GATE_STATUS_SLOW=28; export STUB_GATE_STATUS_SLOW
    run_script --early
    assert_rc0
    assert_answer 'released late'
    assert_not_called '^stop '
    assert_not_called '^reboot'
    assert_not_called '^chroot .*/etc/runit'
    assert_log "less than 18s left before the hook's 45s kill"
    assert_log "the hook did not stop it (released late)"
    assert_content "$SB/us/kindling/boot.attempts" 1
    assert_lock_has early
    teardown
}

t_n5_status_retry() {
    setup "N5: status fails twice at phase 1's check -> retried, Code Kindling runs"
    with_flag; with_rootfs
    STUB_GATE_STATUS_FAIL_FIRST=2; export STUB_GATE_STATUS_FAIL_FIRST
    run_script --early
    assert_rc0
    assert_answer 'stopped rc=0 *'
    assert_called "^chroot $SB/run/root /etc/runit/2"
    assert_content "$SB/us/kindling/boot.attempts" 1
    teardown

    setup "N5: status never answers at phase 1's check -> 'released no-status' (not 'not-held'), nothing stopped"
    with_flag; with_rootfs
    STUB_GATE_STATUS_FAIL_FIRST=1000; export STUB_GATE_STATUS_FAIL_FIRST
    run_script --early
    assert_rc0
    assert_answer 'released no-status'
    assert_not_called '^stop '
    assert_not_called '^reboot'
    assert_log 'status of system_setup unavailable (initctl failed for ~1 s); not stopping it'
    grep -q 'not-held\|although this hook should hold it' "$SB/us/kindling/boot.log" && bad "reported as not held" || ok
    assert_missing "$SB/us/kindling/boot.attempts"
    teardown

    # Only phase 1's check fails (its first call + 5 retries at 5 naps/s):
    # stock boots, the lock is dropped, and the bridge switches this boot.
    setup "N5: status fails only during phase 1's ~1 s of retries -> 'released no-status', bridge path switches"
    with_flag; with_rootfs
    STUB_GATE_STATUS_FAIL_FIRST=6; export STUB_GATE_STATUS_FAIL_FIRST
    run_script --early
    assert_rc0
    assert_answer 'released no-status'
    assert_not_called '^stop '
    assert_log 'early mode does not work here'
    assert_missing "$SB/run/attempted"
    assert_missing "$SB/us/kindling/boot.attempts"
    bridge_again
    assert_called '^stop framework'
    assert_called "^chroot $SB/run/root /etc/runit/2"
    teardown
}

t_n2_check_only_allowlist() {
    CURRENT="N2: C2 allow-list pins the third-party jobs found on the device"
    for m in eca37a466cb404ce3344108c70de831c 23ed8688b62c5031e97ba3673fbe2d73 fdfda258a1a2cce536f8c8a9b53e2aa8; do
        grep -q "$m" "$ROOT/scripts/lib/early-boot.sh" && ok || bad "md5 $m not in EARLY_KNOWN_JOBS"
    done
    grep -q 'want C2 "Amazon \*.conf files (ours and known third-party jobs excluded)" 96 ' "$ROOT/scripts/lib/early-boot.sh" && ok || bad "C2 count not 96 Amazon jobs"

    dev_setup "N2 --check-only: known third-party job -> INFO, not counted; unknown version or unknown 'starting' job -> FAIL"
    printf 'description "USBNetwork stand-in"\nstart on starting volumd\n' >"$D/etc/upstart/usbnet-preinit.conf"
    m="$(md5sum <"$D/etc/upstart/usbnet-preinit.conf" | cut -d' ' -f1)"
    EARLY_EXTRA_KNOWN_JOBS="usbnet-preinit.conf $m USBNetwork stand-in: start on starting volumd"; export EARLY_EXTRA_KNOWN_JOBS
    printf 'start on framework_ready\nstop on stopping framework\n' >"$D/etc/upstart/bridge.conf"
    printf 'start on starting system_setup\n' >"$D/etc/upstart/evil.conf"
    run_host "$INSTALL" --check-only
    assert_out "^INFO C2 known third-party job usbnet-preinit.conf (md5 $m): USBNetwork stand-in"
    assert_out '^FAIL C2 bridge.conf: not a known version (md5 [0-9a-f]*; start on framework_ready;stop on stopping framework;)'
    assert_out "^FAIL C2 Amazon jobs that 'start on starting': expected '', got ' evil.conf'"
    assert_out "^FAIL C2 Amazon \*.conf files (ours and known third-party jobs excluded): expected '96', got '3'"
    assert_not_out 'usbnet-preinit.conf.*expected'
    dev_teardown

    dev_setup "N2 --check-only: the same job without its md5 in the allow-list -> FAIL"
    printf 'description "USBNetwork stand-in"\nstart on starting volumd\n' >"$D/etc/upstart/usbnet-preinit.conf"
    run_host "$INSTALL" --check-only
    assert_out '^FAIL C2 usbnet-preinit.conf: not a known version'
    assert_not_out '^INFO C2 known third-party job'
    dev_teardown
}

t_n4_rehearse_lock() {
    dev_setup "N4 rehearsal: per-run device script and output names"
    rehearse_env
    run_host "$REHEARSE" --hold 2 --only "R0"
    assert_rc0
    grep -q "^ssh cat > '$D/tmp/kgt-rehearse\.[0-9][0-9]*\.sh'" "$SB/stub.log" && ok || bad "device script name is not per run: $(grep '^ssh cat' "$SB/stub.log")"
    ls "$D"/tmp/kgt-rehearse.[0-9]*.out >/dev/null 2>&1 && ok || bad "no per-run output file"
    assert_missing "$D/tmp/kgt-rehearse.lock"
    assert_dev_clean
    rehearse_unenv
    dev_teardown

    dev_setup "N4 rehearsal: --cleanup or a second run while a run is live -> refused, nothing touched"
    rehearse_env
    # A live run: its lock (the PID of a live rehearsal script) and its
    # dummy jobs on p1.
    printf 'while :; do sleep 1; done\n' >"$SB/kgt-rehearse.4242.sh"
    sh "$SB/kgt-rehearse.4242.sh" </dev/null >/dev/null 2>&1 & live=$!
    mkdir -p "$D/tmp/kgt-rehearse.lock"; echo "$live" >"$D/tmp/kgt-rehearse.lock/pid"
    printf 'description "in use"\n' >"$D/etc/upstart/kgt-target.conf"
    sed -i 's#ext3 ro,#ext3 rw,#' "$D/mounts"       # the live run is in R0 right now
    run_host "$REHEARSE" --cleanup
    assert_rc_fail
    assert_out '^KGT-BUSY a rehearsal is still running on the device (pid '"$live"
    assert_out 'nothing was cleaned up'
    assert_exists "$D/etc/upstart/kgt-target.conf"
    assert_not_called '^mntroot'
    assert_not_called '^stop '
    grep -q '^/dev/root / ext3 rw,' "$D/mounts" && ok || bad "/ was remounted under the live run"
    assert_content "$D/tmp/kgt-rehearse.lock/pid" "$live"
    sed -i 's#ext3 rw,#ext3 ro,#' "$D/mounts"       # (a run starts only from a read-only /)
    : >"$SB/stub.log"
    run_host "$REHEARSE" --hold 2 --only "R0"
    assert_rc_fail
    assert_out 'this one changed nothing'
    assert_not_called '^mntroot'
    assert_exists "$D/etc/upstart/kgt-target.conf"
    assert_content "$D/tmp/kgt-rehearse.lock/pid" "$live"
    ls "$D"/tmp/kgt-rehearse.[0-9]*.sh >/dev/null 2>&1 && bad "the refused run left its script" || ok
    # The live run is gone (SIGKILL): its lock is stale, --cleanup takes over.
    kill -9 "$live" 2>/dev/null; wait "$live" 2>/dev/null
    run_host "$REHEARSE" --cleanup
    assert_rc0
    assert_out "took over the stale lock of pid $live"
    assert_out '^CLEANUP dummy job files removed'
    assert_missing "$D/tmp/kgt-rehearse.lock"
    assert_dev_clean
    rehearse_unenv
    dev_teardown

    # The dead run's PID now belongs to something else: still stale.
    dev_setup "N4 rehearsal: the lock's PID was reused by another process -> stale, taken over"
    rehearse_env
    sleep 60 </dev/null >/dev/null 2>&1 & other=$!
    mkdir -p "$D/tmp/kgt-rehearse.lock"; echo "$other" >"$D/tmp/kgt-rehearse.lock/pid"
    printf 'description "left over"\n' >"$D/etc/upstart/kgt-target.conf"
    run_host "$REHEARSE" --cleanup
    assert_rc0
    assert_not_out '^KGT-BUSY'
    assert_out "took over the stale lock of pid $other"
    assert_missing "$D/etc/upstart/kgt-target.conf"
    assert_missing "$D/tmp/kgt-rehearse.lock"
    assert_dev_clean
    kill "$other" 2>/dev/null; wait "$other" 2>/dev/null
    rehearse_unenv
    dev_teardown
}

t_n6_finish_race() {
    # finish() drops its stdout before sync, the p4 remount and reboot -f:
    # run_script must still return only after reboot -f was recorded.
    setup "N6: slow remount in finish() -> run_script returns after reboot -f"
    with_flag; with_rootfs
    STUB_REMOUNT_SLEEP=1; export STUB_REMOUNT_SLEEP
    run_script --early
    assert_called '^reboot -f'
    assert_order "^mount -o remount,ro $SB/us\$" '^reboot -f'
    teardown
}

t_n7_e2fsck_bounded() {
    setup "N7: e2fsck still running when the hook stops waiting -> killed, stock, update kept, bridge path checks and switches"
    with_flag; with_update
    echo early >"$SB/run/attempted"      # phase 1's lock
    KINDLING_EARLY_WAIT=1; STUB_E2FSCK_HANG=1; export KINDLING_EARLY_WAIT STUB_E2FSCK_HANG
    # Phase 1 (T0 100, waits 1 s) gives up while e2fsck runs.
    fake_hook "sleep 1.5; echo 'released timeout' >$SB/run/early.answer; sleep 30"
    t0="$(now)"
    run_script --handoff --early
    elapsed=$(( $(now) - t0 ))
    assert_rc0
    [ "$elapsed" -le 6 ] && ok || bad "e2fsck not cut off (${elapsed}s)"
    assert_called "^timeout -t 2 -s KILL $STUBS/e2fsck -p"
    assert_log 'e2fsck rc=137'
    assert_log 'e2fsck was still running when the hook stopped waiting (killed, rc=137); stock boots, lock dropped'
    assert_not_log 'ABORT'
    assert_content "$SB/us/kindling/rootfs.ext3" new
    assert_content "$SB/us/kindling/rootfs.ext3.old" old
    assert_missing "$SB/us/kindling/rootfs.ext3.bad"
    assert_not_called '^mount -t ext3'
    assert_missing "$SB/us/kindling/boot.attempts"
    assert_missing "$SB/run/attempted"
    # framework_ready: the bridge path checks without a time limit (an
    # e2fsck too slow for the early window would otherwise never finish).
    unset STUB_E2FSCK_HANG
    bridge_again
    assert_called '^e2fsck -p'
    assert_not_called '^timeout .*e2fsck'
    assert_called '^stop framework'
    assert_called "^chroot $SB/run/root /etc/runit/2"
    assert_content "$SB/us/kindling/boot.attempts" 1
    teardown

    setup "N7: bridge path -> e2fsck not bounded (no hook budget)"
    with_flag; with_rootfs
    run_script
    assert_called '^e2fsck -p'
    assert_not_called '^timeout .*e2fsck'
    teardown
}

# ===========================================================================
# Code Kindling side: kindling-early-splash, stage 1
# ===========================================================================
t_early_splash_render() {
    OVL="$ROOT/board/kindle/pw2/rootfs-overlay"
    ES="$OVL/usr/sbin/kindling-early-splash"
    setup "kindling-early-splash: renders splash.png once per version"
    # Stub kindling-splash: writes "png <message>" to its -o file.
    cat >"$SB/kindling-splash" <<STUB
#!/bin/sh
echo "kindling-splash \$*" >>"$SB/splash.calls"
while [ \$# -gt 0 ]; do case "\$1" in -o) echo png >"\$2"; shift ;; esac; shift; done
exit \${STUB_RENDER_RC:-0}
STUB
    chmod +x "$SB/kindling-splash"
    echo "git: v1-abc" >"$SB/release"
    KINDLING_SPLASH_BIN="$SB/kindling-splash"; KINDLING_RELEASE_FILE="$SB/release"
    export KINDLING_SPLASH_BIN KINDLING_RELEASE_FILE
    # shellcheck disable=SC2086
    $TEST_SH "$ES" "$SB/us" >"$SB/out" 2>&1; RC=$?
    assert_rc0
    assert_content "$SB/us/kindling/splash.png" png
    assert_content "$SB/us/kindling/splash.png.ver" v1-abc
    assert_missing "$SB/us/kindling/splash.tmp.png"
    grep -q -- "-o $SB/us/kindling/splash.tmp.png" "$SB/splash.calls" && ok || bad "temp name must end in .png"
    # shellcheck disable=SC2086
    $TEST_SH "$ES" "$SB/us" >"$SB/out" 2>&1
    [ "$(wc -l <"$SB/splash.calls")" -eq 1 ] && ok || bad "re-rendered although the version did not change"
    echo "git: v2-def" >"$SB/release"
    # shellcheck disable=SC2086
    $TEST_SH "$ES" "$SB/us" >"$SB/out" 2>&1
    [ "$(wc -l <"$SB/splash.calls")" -eq 2 ] && ok || bad "not re-rendered after a version change"
    assert_content "$SB/us/kindling/splash.png.ver" v2-def
    teardown

    setup "kindling-early-splash: render fails -> old splash kept, no temp file"
    printf '#!/bin/sh\nexit 1\n' >"$SB/kindling-splash"; chmod +x "$SB/kindling-splash"
    echo old >"$SB/us/kindling/splash.png"; echo v0 >"$SB/us/kindling/splash.png.ver"
    echo "git: v1" >"$SB/release"
    KINDLING_SPLASH_BIN="$SB/kindling-splash"; KINDLING_RELEASE_FILE="$SB/release"
    export KINDLING_SPLASH_BIN KINDLING_RELEASE_FILE
    # shellcheck disable=SC2086
    $TEST_SH "$ES" "$SB/us" >"$SB/out" 2>&1; RC=$?
    [ "$RC" = 1 ] && ok || bad "rc $RC, expected 1"
    assert_content "$SB/us/kindling/splash.png" old
    assert_missing "$SB/us/kindling/splash.tmp.png"
    teardown

    setup "kindling-early-splash: no kindling dir or no renderer -> nothing"
    rm -rf "$SB/us/kindling"
    KINDLING_SPLASH_BIN="$SB/kindling-splash"; export KINDLING_SPLASH_BIN
    printf '#!/bin/sh\ntouch %s/rendered\n' "$SB" >"$SB/kindling-splash"; chmod +x "$SB/kindling-splash"
    # shellcheck disable=SC2086
    $TEST_SH "$ES" "$SB/us" >"$SB/out" 2>&1; RC=$?
    assert_rc0
    assert_missing "$SB/us/kindling"
    assert_missing "$SB/rendered"
    unset KINDLING_SPLASH_BIN KINDLING_RELEASE_FILE
    teardown

    CURRENT="runit stage 1 and the early splash"
    sh -n "$ES" && ok || bad "syntax error in kindling-early-splash"
    grep -q 'KINDLING_EARLY_SPLASH:-0}" = 1' "$OVL/etc/runit/1" && ok || bad "stage 1 ignores KINDLING_EARLY_SPLASH"
    grep -q 'kindling-early-splash "\$STORAGE"' "$OVL/etc/runit/1" && ok || bad "stage 1 does not refresh kindling/splash.png"
    grep -q 'kindling-early-splash.*&$' "$OVL/etc/runit/1" && ok || bad "kindling-early-splash must run in the background"
}

t_host_scripts_early() {
    CURRENT="early host scripts parse"
    for f in scripts/install-early-boot.sh scripts/uninstall-early-boot.sh scripts/lib/early-boot.sh \
             scripts/lib/upstart-check.sh scripts/rehearse-early-gate.sh tests/scripts/harness.sh \
             tests/scripts/early-boot.sh tests/scripts/stubs/_gate tests/scripts/stubs/_fakejobs; do
        if sh -n "$ROOT/$f" 2>/dev/null; then ok; else bad "syntax error in $f"; fi
        if command -v busybox >/dev/null 2>&1; then
            if busybox sh -n "$ROOT/$f" 2>/dev/null; then ok; else bad "busybox sh -n fails on $f"; fi
        fi
    done
}

echo "early boot tests (shell: $TEST_SH)"
ALL="t_job_stanzas t_job_runs t_api_marker t_early_flag_missing t_early_happy t_early_splash \
     t_early_stays_stock_final t_early_fat_suspect t_early_base_us t_early_counter_atomic \
     t_early_image_broken t_early_gate_not_held t_early_stop_ignored t_early_fail_after_stop \
     t_early_hook_timeout t_early_detached_spawn t_early_governor t_early_concurrent \
     t_early_s1_status_after_stop t_early_s2_released_before_stop \
     t_install t_check_only t_uninstall t_m1_ssh_drop t_rehearse \
     t_n1_late_stop t_n5_status_retry t_n2_check_only_allowlist t_n4_rehearse_lock \
     t_n6_finish_race t_n7_e2fsck_bounded \
     t_early_splash_render t_host_scripts_early"
# EARLY_TESTS="t_a t_b": run only those.
for t in ${EARLY_TESTS:-$ALL}; do
    before=$FAIL
    $t
    if [ "$FAIL" = "$before" ]; then echo "  ok   $t"; else echo "  FAIL $t"; fi
done

echo "early boot: passed assertions: $PASS, failed: $FAIL"
[ "$FAIL" = 0 ]
