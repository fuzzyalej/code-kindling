# shellcheck shell=sh
# Shared bits of scripts/install-early-boot.sh, scripts/uninstall-early-boot.sh
# and scripts/rehearse-early-gate.sh. Source after scripts/lib/remote.sh.
#
# Test hooks (never needed on a real device):
#   REMOTE_ROOT    prefix for every absolute path used on the device (default: none)
#   REMOTE_MOUNTS  the device's mount table (default /proc/mounts)
#   REMOTE_UPTIME  the device's /proc/uptime
#   EARLY_VERIFY_TRIES  seconds to wait for upstart to (un)load the job (default 5)

REMOTE_ROOT="${REMOTE_ROOT:-}"
REMOTE_MOUNTS="${REMOTE_MOUNTS:-/proc/mounts}"
REMOTE_UPTIME="${REMOTE_UPTIME:-/proc/uptime}"
EARLY_VERIFY_TRIES="${EARLY_VERIFY_TRIES:-5}"
JOB_NAME=kindling-early
# Everything below is resolved on the device (inside the remote shell).
REMOTE_DIR='$R/etc/upstart'
REMOTE_DST='$R/etc/upstart/kindling-early.conf'
REMOTE_TMP='$R/etc/upstart/kindling-early.conf.tmp'     # not *.conf: upstart ignores it
REMOTE_UPLOAD='$R/tmp/kindling-early.conf.upload'       # stock /tmp is tmpfs
REMOTE_OUT='$R/tmp/kindling-early.remote.out'           # output of the last p1-changing script

# Common prelude of every remote script: PATH (an ssh shell on stock has no
# /sbin), paths, and helpers to check / restore the read-only root.
early_prelude() {
    cat <<EOF
PATH="\$PATH:/usr/sbin:/sbin"
R=$(squote "$REMOTE_ROOT")
M=$(squote "$REMOTE_MOUNTS")
U=$(squote "$REMOTE_UPTIME")
md5() { md5sum <"\$1" 2>/dev/null | cut -d' ' -f1; }
root_ro() { grep -q '^/dev/root / ext3 ro[, ]' "\$M"; }
root_rw() { grep -q '^/dev/root / ext3 rw[, ]' "\$M"; }
back_ro() { sync; mntroot ro >/dev/null 2>&1; root_ro || mount -o remount,ro / >/dev/null 2>&1; root_ro; }
up() { cut -d' ' -f1 "\$U" 2>/dev/null | cut -d. -f1; }
EOF
}

# Start of every remote script that changes p1 (M1). If the ssh session
# drops, the script must still put / back to read-only:
#   * its output goes to a file on the device ($REMOTE_OUT, tmpfs) and is only
#     copied to the session at the very end (inside the EXIT trap, after
#     back_ro), so a dead connection cannot SIGPIPE it half-way;
#   * HUP/INT/TERM/PIPE run "exit 1", which runs the EXIT trap (busybox ash
#     and dash do NOT run the EXIT trap when an untrapped signal kills them).
# The caller sets RW=1 *before* "mntroot rw" and installs
#   trap '...; early_finish' EXIT
early_guard() {
    cat <<EOF
OUT="$REMOTE_OUT"
exec 3>&1 >"\$OUT" 2>&1
trap 'exit 1' HUP INT TERM PIPE
RW=0
# EXIT: / back to read-only if we touched it, then show what happened.
early_finish() {
    if [ "\$RW" = 1 ]; then back_ro || echo "ERR / is still read-write"; fi
    cat "\$OUT" >&3 2>/dev/null
}
EOF
}

# Device facts, one key=value per line. $1 = "full": also measure that busybox
# timeout -s KILL really kills (F4: it is what bounds the hook, R1).
early_facts_script() {
    early_prelude
    cat <<EOF
[ -f "\$R/etc/upstart/system_setup.conf" ] && echo stock=1 || echo stock=0
grep -q '^start on started system_setup' "\$R/etc/upstart/devcap.conf" 2>/dev/null && echo gate=1 || echo gate=0
timeout -t 1 true >/dev/null 2>&1 && echo timeout=1 || echo timeout=0
s="\$(status ota-update 2>/dev/null)"; case "\$s" in ''|*stop/waiting*) echo ota=0 ;; *) echo ota=1 ;; esac
if root_ro; then echo root=ro; elif root_rw; then echo root=rw; else echo root=unknown; fi
if [ -f "$REMOTE_DST" ]; then echo "installed=\$(md5 "$REMOTE_DST")"; else echo installed=none; fi
E="\$R/mnt/base-us/emergency.sh"; [ -d "\$R/mnt/base-us" ] || E="\$R/mnt/us/emergency.sh"
grep -q -x KINDLING_EARLY_API=1 "\$E" 2>/dev/null && echo api=1 || echo api=0
df -k "$REMOTE_DIR" 2>/dev/null | tail -n 1 | awk '{ print "free=" \$4 }'
EOF
    [ "${1:-}" = full ] || return 0
    cat <<'EOF'
a="$(up)"
timeout -t 1 -s KILL /bin/sh -c 'sleep 5' </dev/null >/dev/null 2>&1
rc=$?
b="$(up)"
echo "kill_rc=$rc"
[ -n "$a" ] && [ -n "$b" ] && echo "kill_secs=$((b - a))"
EOF
}

# fact KEY : value of KEY in $FACTS
fact() { printf '%s\n' "$FACTS" | sed -n "s/^$1=//p" | head -n 1; }

# Remote script: is / read-only again? Prints ro/rw/unknown.
early_root_state_script() {
    early_prelude
    echo 'if root_ro; then echo ro; elif root_rw; then echo rw; else echo unknown; fi'
}

# Remote script after an interrupted or failed p1 change: what is there now,
# and what did the device-side script print.
early_state_script() {
    early_prelude
    cat <<EOF
if [ -f "$REMOTE_DST" ]; then echo "installed=\$(md5 "$REMOTE_DST")"; else echo installed=none; fi
[ -e "$REMOTE_TMP" ] && echo tmp=1 || echo tmp=0
if root_ro; then echo root=ro; elif root_rw; then echo root=rw; else echo root=unknown; fi
[ -f "$REMOTE_OUT" ] && sed 's/^/log=/' "$REMOTE_OUT"
exit 0
EOF
}

# Host: advice whenever the device's state could not be confirmed (M1).
early_unknown_state() {
    cat >&2 <<EOF
ERROR: $1
       The state of p1 is UNKNOWN. When $(target) is reachable again:
         * re-run $2 (it is idempotent) or scripts/uninstall-early-boot.sh;
         * / may still be read-write: run 'mntroot ro' on the device (or a
           clean 'reboot'), and do NOT hold the power button (hard reset)
           while / is read-write.
       The device-side log of the last attempt: /tmp/kindling-early.remote.out
EOF
    exit 1
}

# Host: re-query the device after an interrupted p1 change. Sets STATE (the
# key=value lines) or calls early_unknown_state. $1 = what was interrupted,
# $2 = script to re-run.
early_requery() {
    STATE="$(remote_capture "$(early_state_script)" "installed=none
root=ro")" || early_unknown_state "$1, and the device does not answer any more" "$2"
    _log="$(printf '%s\n' "$STATE" | sed -n 's/^log=//p')"
    [ -n "$_log" ] && printf '%s\n' "$_log" | sed 's/^/   device log: /'
    case "$(printf '%s\n' "$STATE" | sed -n 's/^root=//p')" in
        ro) say "/ is read-only on the device" ;;
        *)  warn "/ is NOT read-only on the device: run 'mntroot ro' there (or a clean 'reboot'); do not hold the power button until it is read-only" ;;
    esac
}
state() { printf '%s\n' "$STATE" | sed -n "s/^$1=//p" | head -n 1; }

# Remote script: ask upstart about the job, waiting up to EARLY_VERIFY_TRIES s.
# $1 = "loaded" (expect stop/waiting) or "gone" (expect Unknown job).
# $2 = "reload": if still not seen, run `initctl reload-configuration` once
# (opt-in only, F3: it re-parses every stock job on a running system, and
# idle jobs waiting on compound events may then not start until the next
# reboot) and wait again.
early_upstart_script() {
    early_prelude
    cat <<EOF
look() {
    i=0
    while :; do
        s="\$(status $JOB_NAME 2>&1)"
        case "$1:\$s" in
            loaded:*stop/waiting*) echo "OK \$s"; exit 0 ;;
            gone:*nknown*) echo "OK \$s"; exit 0 ;;
        esac
        i=\$((i + 1))
        [ "\$i" -ge $EARLY_VERIFY_TRIES ] && return 1
        sleep 1
    done
}
look
EOF
    if [ "${2:-}" = reload ]; then
        cat <<EOF
echo "INFO not seen after ${EARLY_VERIFY_TRIES}s: initctl reload-configuration (--reload)"
initctl reload-configuration >/dev/null 2>&1
look
EOF
    fi
    cat <<'EOF'
echo "ERR $s"
exit 1
EOF
}

# Remote script: remove the job (and a leftover .tmp) with / rw for as short
# as possible; always back to ro, also if the session drops (early_guard).
early_remove_script() {
    early_prelude
    cat <<EOF
if [ ! -e "$REMOTE_DST" ] && [ ! -e "$REMOTE_TMP" ]; then echo "OK not installed"; exit 0; fi
EOF
    early_guard
    cat <<EOF
trap 'early_finish' EXIT
RW=1
mntroot rw >/dev/null 2>&1
root_rw || { echo "ERR could not remount / read-write"; exit 4; }
rm -f "$REMOTE_DST" "$REMOTE_TMP"
sync
if [ -e "$REMOTE_DST" ]; then echo "ERR could not remove $REMOTE_DST"; exit 5; fi
echo "OK removed"
exit 0
EOF
}

# Third-party upstart jobs known on this Kindle, pinned by md5: "name md5
# description" per line (re-review N2). --check-only's C2 lists them as INFO
# and leaves them out of the Amazon-job checks. None mentions system_setup;
# usbnet-preinit is the one job on the device with "start on starting" (of
# volumd, far below the gate: so this init's blocking "starting" has run at
# every boot already). md5s of the files in the p1 backup of 2026-11-29
# (bridge.conf also in the 2021 dump). A new USBNetwork / hotfix version
# FAILs C2 until its start on / stop on lines are read and its md5 added here.
EARLY_KNOWN_JOBS="bridge.conf eca37a466cb404ce3344108c70de831c jailbreak bridge (NiLuJe r17398): start on framework_ready, stop on stopping framework
usbnet.conf 23ed8688b62c5031e97ba3673fbe2d73 NiLuJe USBNetwork (r11141): start on started volumd, stop on (stopping volumd or ota-update)
usbnet-preinit.conf fdfda258a1a2cce536f8c8a9b53e2aa8 NiLuJe USBNetwork (r9696): start on starting volumd, stop on (stopped volumd or ota-update)"
# Job names of those packages (and the KindleModding hotfix): another version
# of one of them is reported as such.
EARLY_THIRD_PARTY="bridge.conf kmc.conf usbnet.conf usbnet-preinit.conf"
# EARLY_EXTRA_KNOWN_JOBS: more "name md5 description" lines (tests).

# Device-side helpers for C2: known_job NAME MD5 (prints the description) and
# third_party NAME.
early_known_jobs_script() {
    echo 'known_job() {'
    echo '    case "$1 $2" in'
    printf '%s\n%s\n' "$EARLY_KNOWN_JOBS" "${EARLY_EXTRA_KNOWN_JOBS:-}" | while read -r _kn _km _kd; do
        [ -n "$_km" ] || continue
        printf '        %s) echo %s ;;\n' "$(squote "$_kn $_km")" "$(squote "$_kd")"
    done
    echo '        *) return 1 ;;'
    echo '    esac'
    echo '}'
    _names="$({ printf '%s\n' "$EARLY_THIRD_PARTY" | tr ' ' '\n'
                printf '%s\n' "${EARLY_EXTRA_KNOWN_JOBS:-}" | cut -d' ' -f1; } |
        grep -v '^$' | tr '\n' '|' | sed 's/|$//')"
    printf 'third_party() { case "$1" in %s) return 0 ;; esac; return 1; }\n' "$_names"
}

# Remote script: the on-device pre-checks of the safety review (C0-C11),
# strictly read-only: no remount, no file written (the grep test reads
# stdin), nothing drawn. One line per check: PASS/FAIL/INFO/MANUAL, then
# "SUMMARY pass=N fail=M". Expected values are from the FW 5.12.2.2 dump.
early_precheck_script() {
    early_prelude
    early_known_jobs_script
    cat <<'EOF'
P=0; F=0
pass() { P=$((P + 1)); echo "PASS $*"; }
fail() { F=$((F + 1)); echo "FAIL $*"; }
info() { echo "INFO $*"; }
want() { if [ "$4" = "$3" ]; then pass "$1 $2: $4"; else fail "$1 $2: expected '$3', got '$4'"; fi; }
like() { case "$4" in $3) pass "$1 $2: $4" ;; *) fail "$1 $2: expected '$3', got '$4'" ;; esac; }
ours() { case "$1" in kindling-early.conf|kgt-*.conf) return 0 ;; esac; return 1; }
cd / 2>/dev/null

# C1. upstart and initctl (Q1-Q4 baseline)
like C1 "initctl version" '*upstart 0.6.6*' "$(initctl version 2>&1)"
want C1 "status system_setup" "system_setup start/running" "$(status system_setup 2>&1)"
# devcap-daemon is one-shot on this firmware: it emits devcap_ready and exits
# ("Stopping DevCap" in messages), so after boot it is normally stop/waiting.
# What matters for the gate is that devcap.conf starts on "started system_setup"
# (C2 md5); this only shows that the job exists and is not stuck mid-transition.
s="$(status devcap 2>&1)"
case "$s" in
    "devcap start/running, process "*|"devcap stop/waiting") pass "C1 status devcap: $s (one-shot daemon: either is normal)" ;;
    *) fail "C1 status devcap: expected 'devcap stop/waiting' or 'devcap start/running, process N', got '$s'" ;;
esac
like C1 "status dbus" "dbus start/running, process *" "$(status dbus 2>&1)"
want C1 "status ota-update" "ota-update stop/waiting" "$(status ota-update 2>&1)"
s="$(status kindling-early 2>&1)"
case "$s" in *nknown*) info "C1 kindling-early not installed ($s)" ;; *) info "C1 kindling-early is installed: $s" ;; esac

# C2. the upstart graph and binaries match the analysed dump
while read -r sum f; do
    want C2 "md5 $f" "$sum" "$(md5 "$R$f")"
done <<'SUMS'
2c4798a64e9f96f80934044e52ea0e44 /sbin/init.exe
5e859ed707d7bd8a744a7808c57e4da8 /sbin/initctl
af20be8ac62b588d811439f742b00333 /bin/busybox
7f4ff2e90ca5f55786c1993f8a12f2ba /usr/sbin/mntroot
1a30382d7a5e68ba60ba942088d3d2ce /usr/bin/setsid
92017ae6d01c6ba2eea07bedf237d8d5 /etc/upstart/system_setup.conf
5787bb228cb700d7196c4341f0b7d919 /etc/upstart/devcap.conf
43c7cfb77444ca129e6392896c721859 /etc/upstart/dbus.conf
14fccb44f2921b2c37641f18755cd702 /etc/upstart/system_setup_after_shpm.conf
f48f9eeb0fc3de012e600df88e7b6e33 /etc/upstart/system_monitor.conf
757dd3d83a2293024430a1ba88b5c90e /etc/upstart/filesystems_userstore.conf
7c4f47a6cebb55ea3a10313432408ce0 /etc/upstart/userstore
SUMS
# Amazon's jobs: everything but ours and the known third-party jobs (N2).
# Any other unknown job changes the count; an unknown version of a known
# third-party job FAILs on its own line.
n=0; refs=""; starting=""
for c in "$R"/etc/upstart/*.conf; do
    [ -f "$c" ] || continue
    b="${c##*/}"
    ours "$b" && continue
    s="$(md5 "$c")"
    if d="$(known_job "$b" "$s")"; then
        info "C2 known third-party job $b (md5 $s): $d"
        continue
    fi
    if third_party "$b"; then
        fail "C2 $b: not a known version (md5 $s; $(grep -E '^[[:space:]]*(start|stop) on' "$c" | tr '\n' ';')): read it; if it does not touch system_setup, add its md5 to EARLY_KNOWN_JOBS in scripts/lib/early-boot.sh"
        continue
    fi
    n=$((n + 1))
    grep -q system_setup "$c" && refs="$refs $b"
    grep -E '^[[:space:]]*start on' "$c" | grep -q -w starting && starting="$starting $b"
done
want C2 "Amazon *.conf files (ours and known third-party jobs excluded)" 96 "$n"
want C2 "jobs that mention system_setup" " dbus.conf devcap.conf lab126.conf modules.conf system_setup_after_shpm.conf" "$(for b in $refs; do echo "$b"; done | sort | sed 's/^/ /' | tr -d '\n')"
want C2 "Amazon jobs that 'start on starting'" "" "$starting"
if grep -q system_setup "$R/etc/upstart/system_monitor.conf" 2>/dev/null; then
    fail "C2 system_monitor.conf watches system_setup"
else
    pass "C2 system_monitor.conf does not watch system_setup"
fi
want C2 "readlink /etc/init" /etc/upstart "$(readlink "$R/etc/init" 2>&1)"
want C2 "readlink /etc/mtab" /proc/mounts "$(readlink "$R/etc/mtab" 2>&1)"

# C3. root filesystem state and space
rl="$(grep '^/dev/root / ' "$M")"
like C3 "/ mount" '/dev/root / ext3 ro,*' "$rl"
case "$rl" in *barrier=0*|*writeback*) info "C3 p1 uses barrier=0,data=writeback: never hard-reset while / is read-write" ;; esac
cmd="$(cat "$R/proc/cmdline" 2>/dev/null)"
case " $cmd " in *" ro "*) pass "C3 kernel command line mounts / ro" ;; *) fail "C3 kernel command line lacks ' ro ': $cmd" ;; esac
free="$(df -k "$R/etc/upstart" 2>/dev/null | tail -n 1 | awk '{ print $4 }')"
case "$free" in ''|*[!0-9]*) fail "C3 free space on /: unknown" ;;
    *) if [ "$free" -ge 16 ]; then pass "C3 free space on /: ${free} KiB"; else fail "C3 free space on /: ${free} KiB < 16"; fi ;; esac
info "C3 kindling-early files: $(ls "$R"/etc/upstart/kindling-early.conf* 2>/dev/null | tr '\n' ' ')"

# C4. p4 mounts and the stock FAT state (F2)
like C4 "/mnt/us" '* /mnt/us fuse.fsp rw*' "$(grep ' /mnt/us ' "$M")"
like C4 "/mnt/base-us" '* /mnt/base-us vfat rw,*' "$(grep ' /mnt/base-us ' "$M")"
for f in /var/local/system/FSCK_FAIL_STARTUP /var/local/USERSTORE_READONLY; do
    if [ -e "$R$f" ]; then fail "C4 $f exists (early mode stays on stock while it does)"; else pass "C4 no $f"; fi
done
info "C4 vfat flags: $(ls "$R"/var/local/system/vfat_* 2>/dev/null | tr '\n' ' ') (vfat_bootup present is normal)"

# C5. no OTA pending
ota=""
for f in "$R"/mnt/us/update*.bin "$R"/mnt/base-us/update*.bin "$R"/var/local/UPDATE_PWBIN; do
    [ -e "$f" ] && ota="$ota $f"
done
if [ -z "$ota" ]; then pass "C5 no OTA pending"; else fail "C5 OTA pending:$ota"; fi

# C6. busybox timeout really kills, and kills only the one PID (R1, F4)
a="$(up)"; timeout -t 2 -s KILL /bin/sh -c 'sleep 10' </dev/null >/dev/null 2>&1; rc=$?; b="$(up)"
if [ "$rc" = 137 ] && [ -n "$a" ] && [ -n "$b" ] && [ $((b - a)) -ge 1 ] && [ $((b - a)) -le 3 ]; then
    pass "C6 timeout -t 2 -s KILL: rc=$rc after $((b - a))s"
else
    fail "C6 timeout -t 2 -s KILL: expected rc=137 after 2-3s, got rc=$rc after $(( ${b:-0} - ${a:-0} ))s"
fi
# (the orphaned sleep must not hold the captured stdout, hence its redirect)
o="$(timeout -t 2 -s KILL /bin/sh -c 'sleep 10 >/dev/null 2>&1; echo not-reached' 2>&1 </dev/null)"; rc=$?
if [ "$rc" = 137 ]; then
    case "$o" in
        *not-reached*) fail "C6 the shell under timeout went on after the kill: '$o'" ;;
        *) pass "C6 the shell under timeout is killed (rc=137, no 'not-reached')" ;;
    esac
else
    fail "C6 timeout -t 2 -s KILL sh -c ...: expected rc=137, got rc=$rc '$o'"
fi
timeout -t 1 true </dev/null >/dev/null 2>&1; want C6 "timeout -t 1 true, rc" 0 "$?"
like C6 "busybox version" 'BusyBox v1.28.3 *' "$(busybox 2>&1 | head -n 1)"
for l in /usr/bin/timeout /bin/usleep; do like C6 "$l" '*busybox' "$(readlink "$R$l" 2>&1)"; done
if [ -f "$R/usr/bin/setsid" ] && [ ! -L "$R/usr/bin/setsid" ]; then pass "C6 /usr/bin/setsid is a regular file"; else fail "C6 /usr/bin/setsid is not a regular file"; fi
for l in /sbin/start /sbin/stop /sbin/status; do like C6 "$l" '*initctl' "$(readlink "$R$l" 2>&1)"; done
usleep 0 >/dev/null 2>&1; want C6 "usleep 0, rc" 0 "$?"
e="$(command -v eips 2>/dev/null)"; if [ -n "$e" ]; then pass "C6 eips: $e"; else fail "C6 eips not found"; fi

# C7. grep -x as the hook uses it (stdin: no files written)
printf 'KINDLING_EARLY_API=1\n' | grep -q -x KINDLING_EARLY_API=1; r1=$?
printf '  KINDLING_EARLY_API=1\n# KINDLING_EARLY_API=1\n' | grep -q -x KINDLING_EARLY_API=1; r2=$?
want C7 "grep -q -x on exact / indented+commented marker" "0 1" "$r1 $r2"
E="$R/mnt/base-us/emergency.sh"
if grep -q -x KINDLING_EARLY_API=1 "$E" 2>/dev/null; then info "C7 $E has the KINDLING_EARLY_API=1 marker"; else info "C7 $E lacks the marker (the hook would be a no-op)"; fi

# C8. boot timing and baselines (Q9, Q12): for the record
info "C8 /tmp/milestones: $(tr '\n' ' ' <"$R/tmp/milestones" 2>/dev/null)"
grep -iE 'system_setup|sys99|bridge' "$R/var/log/messages" 2>/dev/null | head -n 5 | sed 's/^/INFO C8 messages: /'
dmesg 2>/dev/null | grep 'undefined instruction' | head -n 5 | sed 's/^/INFO C8 dmesg: /'
info "C8 /var/local/upstart: $(ls "$R/var/local/upstart" 2>/dev/null | tr '\n' ' ')"

# C9. USB escape node (Q5 baseline). This check runs over USB, so the cable is in.
c1="$(cat "$R/sys/class/power_supply/max77696-charger/online" 2>/dev/null)"
c2="$(cat "$R/sys/class/power_supply/max77696-uic/online" 2>/dev/null)"
if [ "$c1" = 1 ] || [ "$c2" = 1 ]; then pass "C9 charger online with the cable in (charger=$c1 uic=$c2)"
else fail "C9 no power_supply node reads 1 with the cable in (charger='$c1' uic='$c2')"; fi
dmesg 2>/dev/null | grep -i 'Main Charger' | head -n 2 | sed 's/^/INFO C9 dmesg: /'

# C10. splash drawing (Q6): changes the screen, so not run here
s=/opt/amazon/low_level_screens/splash.png; [ -f "$R$s.amazon" ] && s="$s.amazon"
echo "MANUAL C10 eips -f -g $s; echo rc=\$?   (expect the Amazon splash upright, rc=0)"

# C11. backups
if [ -f "$R/mnt/base-us/kindling/stock-backup.img" ]; then
    info "C11 kindling/stock-backup.img present; make sure a copy is OFF the device"
else
    fail "C11 no kindling/stock-backup.img (run scripts/backup-stock.sh and copy it off the device)"
fi
echo "SUMMARY pass=$P fail=$F"
exit 0
EOF
}
