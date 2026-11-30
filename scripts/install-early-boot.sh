#!/bin/sh
# shellcheck shell=sh
#
# install-early-boot.sh: add the Code Kindling early boot hook to a STOCK Kindle.
#
# Installs board/kindle/pw2/stock-addons/kindling-early.conf as
# /etc/upstart/kindling-early.conf on the stock root (p1). That one file is
# the only change Code Kindling makes to p1: nothing there is edited, moved
# or removed. Runs on the HOST, over ssh to the Kindle booted into STOCK with
# USBNetwork (from Code Kindling, boot stock first: cable plugged in at boot).
# Before the first install: --check-only, then scripts/rehearse-early-gate.sh.
#
#   1. local: the job passes scripts/lib/upstart-check.sh (stanzas used by the
#      stock jobs, start-on syntax, sh -n of the script body); md5 computed
#   2. device: it is stock (/etc/upstart/system_setup.conf), devcap.conf still
#      starts on "started system_setup" (the gate assumption), busybox timeout
#      takes -t AND `timeout -t 1 -s KILL` really kills within 3 s (it is what
#      bounds the hook), no OTA running, / is the read-only /dev/root
#   3. upload to /tmp (tmpfs) and verify the md5 there
#   4. one remote shell: mntroot rw (the stock tool), copy to
#      kindling-early.conf.tmp, check md5, mv into place (atomic), sync, check
#      md5 again; mntroot ro also on any failure or a dropped session (trap);
#      if the session drops, the device is asked again what it has now
#   5. upstart itself must have loaded it (inotify): `status kindling-early`
#      says stop/waiting within 5 s. Otherwise the file is removed again
#      (--reload: try `initctl reload-configuration` once first).
#
# The hook stays a no-op until emergency.sh carries KINDLING_EARLY_API=1
# (scripts/deploy.sh / setup-first-time.sh install such a version). Remove
# with scripts/uninstall-early-boot.sh. Design, recovery and the staged
# on-device test plan: docs/specs/2026-11-29-early-boot-design.md
#
# Usage: scripts/install-early-boot.sh [--check-only] [--dry-run] [--force] [--reload] [--job PATH] [--ip ADDR]
#   --check-only  read-only on-device pre-checks (prints facts and expected values); changes nothing
#   --force       install even if the firmware's upstart graph or / state look unexpected
#   --reload      if upstart has not loaded the job after 5 s, run `initctl
#                 reload-configuration` once (re-parses EVERY stock job; idle
#                 jobs waiting on compound events may not start until the
#                 next reboot, so reboot afterwards)
# Env:   KINDLE_IP (default 192.168.15.244), KINDLE_USER, SSH_OPTS, DRY_RUN=1

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/.." && pwd)"
# shellcheck source=scripts/lib/remote.sh
. "$HERE/lib/remote.sh"
# shellcheck source=scripts/lib/early-boot.sh
. "$HERE/lib/early-boot.sh"
# shellcheck source=scripts/lib/upstart-check.sh
. "$HERE/lib/upstart-check.sh"

JOB="$ROOT/board/kindle/pw2/stock-addons/kindling-early.conf"
FORCE=0
RELOAD=""
CHECK_ONLY=0

# The upstart check printed an "OK ..." line (possibly after an INFO line).
verified() { case "$1" in OK*|*"
OK"*) return 0 ;; esac; return 1; }

usage() { sed -n '2,40p' "$0" | sed 's/^# \{0,1\}//'; exit "${1:-0}"; }

while [ $# -gt 0 ]; do
    case "$1" in
        --check-only) CHECK_ONLY=1 ;;
        --dry-run) DRY_RUN=1 ;;
        --force)   FORCE=1 ;;
        --reload)  RELOAD=reload ;;
        --job)     [ $# -ge 2 ] || usage 1; JOB="$2"; shift ;;
        --ip)      [ $# -ge 2 ] || usage 1; KINDLE_IP="$2"; shift ;;
        -h|--help) usage 0 ;;
        *)         warn "unknown argument: $1"; usage 1 ;;
    esac
    shift
done

# ---- --check-only: the safety review's pre-checks, read-only -------------------
if [ "$CHECK_ONLY" = 1 ]; then
    say "read-only pre-checks on $(target) (nothing is changed on the device)"
    OUT="$(remote_capture "$(early_precheck_script)" "SUMMARY pass=0 fail=0")" ||
        die "cannot reach $(target) (USBNetwork up? see docs/BUILD.md)"
    printf '%s\n' "$OUT"
    SUM="$(printf '%s\n' "$OUT" | sed -n 's/^SUMMARY //p' | tail -n 1)"
    case "$SUM" in
        *"fail=0") say "all checks passed ($SUM). Next: scripts/rehearse-early-gate.sh"; exit 0 ;;
        '')        die "the device script did not finish (no SUMMARY line)" ;;
        *)         die "some checks FAILED ($SUM): stop and review before installing (docs/specs/2026-11-29-early-boot-design.md)" ;;
    esac
fi

# ---- 1. local checks -------------------------------------------------------
[ -f "$JOB" ] || die "job file not found: $JOB"
say "checking $JOB"
UPSTART_KNOWN_JOBS="system_setup" upstart_check "$JOB" || die "$JOB failed the upstart checks; refusing to install it"
grep -q '^start on starting system_setup[ 	]*$' "$JOB" || die "$JOB does not 'start on starting system_setup'; refusing"
grep -q '^task[ 	]*$' "$JOB" || die "$JOB is not a task (the gate needs one); refusing"
grep -q 'timeout -t [0-9][0-9]* -s KILL' "$JOB" || die "$JOB does not bound its work with 'timeout -t N -s KILL'; refusing"
WANT="$(md5sum <"$JOB" | cut -d' ' -f1)"
say "job md5 $WANT; target $(target)"

# ---- 2. device checks --------------------------------------------------------
FACTS="$(remote_capture "$(early_facts_script full)" "stock=1
gate=1
timeout=1
ota=0
root=ro
installed=none
api=1
free=999999
kill_rc=137
kill_secs=1")" || die "cannot reach $(target) (USBNetwork up? see docs/BUILD.md)"

[ "$(fact stock)" = 1 ] ||
    die "$(target) is not running stock (no /etc/upstart/system_setup.conf). From Code Kindling: plug the USB cable in, reboot (stock boots), enable USBNetwork, retry."
if [ "$(fact gate)" != 1 ]; then
    [ "$FORCE" = 1 ] || die "this firmware's upstart graph differs (devcap.conf does not 'start on started system_setup'); the hook was designed for FW 5.12.2.2. Use --force only after checking docs/specs/2026-11-29-early-boot-design.md"
    warn "--force: upstart graph differs from FW 5.12.2.2"
fi
[ "$(fact timeout)" = 1 ] || die "busybox timeout on the device does not accept '-t' (busybox >= 1.30?); the hook would never run. Not installing."
KILL_RC="$(fact kill_rc)"; KILL_SECS="$(fact kill_secs)"
case "$KILL_SECS" in ''|*[!0-9]*) KILL_SECS=99 ;; esac
if [ "$KILL_RC" != 137 ] || [ "$KILL_SECS" -gt 3 ]; then
    die "busybox 'timeout -t 1 -s KILL' did not kill within 3 s on the device (rc=${KILL_RC:-?}, ${KILL_SECS}s; expected rc=137, <= 3s). The hook's 45 s bound would not hold: NOT installing."
fi
[ "$(fact ota)" = 0 ] || die "an OTA update is running on the device; try again later"
case "$(fact root)" in
    ro) ;;
    rw) [ "$FORCE" = 1 ] || die "/ is mounted read-write right now (something else is changing p1?); refusing (--force to override)"
        warn "--force: / is already read-write; it will be read-only afterwards" ;;
    *)  die "cannot tell whether / is read-only (no '/dev/root / ext3' in $REMOTE_MOUNTS)" ;;
esac
FREE="$(fact free)"
case "$FREE" in
    ''|*[!0-9]*) warn "could not read free space on /etc/upstart; continuing" ;;
    *) [ "$FREE" -ge 16 ] || die "only ${FREE} KiB free on p1; refusing" ;;
esac
[ "$(fact api)" = 1 ] ||
    warn "emergency.sh on the device lacks KINDLING_EARLY_API=1: the hook stays a no-op until you install a current one (scripts/deploy.sh --no-build --no-reboot)"

INSTALLED="$(fact installed)"
if [ "$INSTALLED" = "$WANT" ]; then
    say "already installed (identical md5); checking upstart"
    VERIFY="$(remote_capture "$(early_upstart_script loaded "$RELOAD")" "OK $JOB_NAME stop/waiting")"
    verified "$VERIFY" && { say "upstart: $(printf '%s\n' "$VERIFY" | sed -n 's/^OK //p')"; exit 0; }
    die "the installed job is not loaded by upstart (${VERIFY#ERR }); retry with --reload, or run scripts/uninstall-early-boot.sh"
fi
[ "$INSTALLED" = none ] || say "replacing the installed job (md5 $INSTALLED)"

# ---- 3. upload to tmpfs, verify -----------------------------------------------
UPLOAD="$REMOTE_ROOT/tmp/kindling-early.conf.upload"
say "uploading to $UPLOAD"
push "$JOB" "$UPLOAD" || die "upload failed"
GOT="$(remote_capture "md5sum <$(squote "$UPLOAD") | cut -d' ' -f1" "$WANT")"
if [ "$GOT" != "$WANT" ]; then
    remote "rm -f $(squote "$UPLOAD")"
    die "checksum mismatch after upload (device '$GOT', local $WANT); nothing installed, p1 untouched"
fi

# ---- 4. install with / rw for as short as possible ------------------------------
say "installing /etc/upstart/$JOB_NAME.conf (mntroot rw ... mntroot ro)"
INSTALL_OUT="$(remote_capture "$(early_prelude)
$(early_guard)
SRC=$REMOTE_UPLOAD
DST=$REMOTE_DST
TMP=$REMOTE_TMP
WANT=$WANT
trap 'rm -f \"\$TMP\"; early_finish' EXIT
[ \"\$(md5 \"\$SRC\")\" = \"\$WANT\" ] || { echo 'ERR upload changed on the device'; exit 3; }
RW=1
mntroot rw >/dev/null 2>&1
root_rw || { echo 'ERR could not remount / read-write'; exit 4; }
cp \"\$SRC\" \"\$TMP\" && chmod 644 \"\$TMP\" && sync || { echo 'ERR copy to p1 failed'; exit 5; }
[ \"\$(md5 \"\$TMP\")\" = \"\$WANT\" ] || { echo 'ERR checksum mismatch on p1 (tmp)'; exit 5; }
mv -f \"\$TMP\" \"\$DST\" && sync || { echo 'ERR rename on p1 failed'; exit 6; }
if [ \"\$(md5 \"\$DST\")\" != \"\$WANT\" ]; then rm -f \"\$DST\"; sync; echo 'ERR checksum mismatch on p1; removed'; exit 6; fi
rm -f \"\$SRC\"
echo 'OK installed'
exit 0" "OK installed")"
INSTALL_RC=$?
printf '%s\n' "$INSTALL_OUT" | sed 's/^/   device: /'

case "$INSTALL_OUT" in
    *"OK installed"*)
        [ "$INSTALL_RC" = 0 ] || warn "install reported OK but exited $INSTALL_RC"
        ROOT_STATE="$(remote_capture "$(early_root_state_script)" ro)"
        [ "$ROOT_STATE" = ro ] ||
            warn "/ is '$ROOT_STATE' on the device, not read-only! Run 'mntroot ro' there (or a clean 'reboot'); do not hold the power button until it is read-only."
        ;;
    *)
        # Failed, or the session dropped before the confirmation (M1): ask
        # the device what it has now instead of guessing.
        warn "no confirmation from the device (ssh rc $INSTALL_RC); checking what is on p1 now"
        early_requery "the install was interrupted" "scripts/install-early-boot.sh"
        remote "rm -f $(squote "$UPLOAD")" >/dev/null 2>&1
        case "$(state installed)" in
            "$WANT") say "the file is complete on p1; the confirmation was lost (session dropped?). Continuing with the upstart check." ;;
            none)    die "not installed: p1 has no $JOB_NAME.conf (see the device lines above)" ;;
            *)       early_unknown_state "p1 has a kindling-early.conf with md5 $(state installed), not $WANT" "scripts/install-early-boot.sh" ;;
        esac
        [ "$(state tmp)" = 1 ] && warn "a leftover $JOB_NAME.conf.tmp is on p1 (upstart ignores it; scripts/uninstall-early-boot.sh removes it)"
        ;;
esac

# ---- 5. upstart must have loaded it --------------------------------------------
VERIFY="$(remote_capture "$(early_upstart_script loaded "$RELOAD")" "OK $JOB_NAME stop/waiting")"
if verified "$VERIFY"; then
    say "upstart loaded it: $(printf '%s\n' "$VERIFY" | sed -n 's/^OK //p')"
else
    warn "upstart did not load the job within ${EARLY_VERIFY_TRIES}s ($(printf '%s\n' "$VERIFY" | sed -n 's/^ERR //p')); removing it again"
    REMOVE_OUT="$(remote_capture "$(early_remove_script)" "OK removed")"
    printf '%s\n' "$REMOVE_OUT" | sed 's/^/   device: /'
    case "$REMOVE_OUT" in
        *"OK removed"*|*"OK not installed"*) ;;
        *) early_requery "removing the unloaded job failed" "scripts/uninstall-early-boot.sh" ;;
    esac
    [ -z "$RELOAD" ] ||
        die "not installed: upstart did not load $JOB_NAME.conf even after reload-configuration (it rejected the file?). p1 is unchanged."
    die "not installed: upstart did not pick up $JOB_NAME.conf (inotify missed it, or upstart rejected the file). p1 is unchanged. Retry with --reload (runs 'initctl reload-configuration' once: it re-parses every stock job, so reboot afterwards), or investigate with 'status $JOB_NAME' on the device."
fi

cat <<EOF

Installed /etc/upstart/$JOB_NAME.conf (md5 $WANT).
Next boot: on "starting system_setup" it runs /mnt/base-us/emergency.sh --early
(bounded to 45 s). Look for "early:" lines in /mnt/us/kindling/boot.log.

To disable it without touching p1: delete or rename /mnt/us/emergency.sh
(the bridge path then does nothing either). To remove it:
scripts/uninstall-early-boot.sh. Recovery: docs/RECOVERY.md.
EOF
exit 0
