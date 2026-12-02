#!/bin/sh
# shellcheck shell=sh
#
# uninstall-early-boot.sh: remove the Code Kindling early boot hook from a STOCK Kindle.
#
# Deletes /etc/upstart/kindling-early.conf (and a leftover
# kindling-early.conf.tmp) from the stock root (p1): mntroot rw, rm, sync,
# mntroot ro (also on failure or a dropped ssh session), then checks / is
# read-only again and that upstart forgot the job. Nothing else on p1 is
# touched. Afterwards the jailbreak's bridge job (framework_ready) is the only
# way Code Kindling starts, exactly as before install-early-boot.sh.
#
# Runs on the HOST, over ssh to the Kindle booted into STOCK with USBNetwork.
# Without a host: from a stock shell `mntroot rw; rm -f
# /etc/upstart/kindling-early.conf; mntroot ro`, or from Code Kindling's shell
# the same inside `chroot /proc/1/root` (see docs/RECOVERY.md).
#
# Usage: scripts/uninstall-early-boot.sh [--dry-run] [--ip ADDR]
# Env:   KINDLE_IP (default 192.168.15.244), KINDLE_USER, SSH_OPTS, DRY_RUN=1

HERE="$(cd "$(dirname "$0")" && pwd)"
# shellcheck source=scripts/lib/remote.sh
. "$HERE/lib/remote.sh"
# shellcheck source=scripts/lib/early-boot.sh
. "$HERE/lib/early-boot.sh"

usage() { sed -n '2,20p' "$0" | sed 's/^# \{0,1\}//'; exit "${1:-0}"; }

while [ $# -gt 0 ]; do
    case "$1" in
        --dry-run) DRY_RUN=1 ;;
        --ip)      [ $# -ge 2 ] || usage 1; KINDLE_IP="$2"; shift ;;
        -h|--help) usage 0 ;;
        *)         warn "unknown argument: $1"; usage 1 ;;
    esac
    shift
done

FACTS="$(remote_capture "$(early_facts_script)" "stock=1
ota=0
root=ro
installed=0123456789abcdef0123456789abcdef")" || die "cannot reach $(target) (USBNetwork up? see docs/INSTALL.md)"
[ "$(fact stock)" = 1 ] ||
    die "$(target) is not running stock (no /etc/upstart/system_setup.conf). From Code Kindling use: chroot /proc/1/root sh -c 'mntroot rw; rm -f /etc/upstart/$JOB_NAME.conf; mntroot ro'"
[ "$(fact ota)" = 0 ] || die "an OTA update is running on the device; try again later"
[ "$(fact root)" = rw ] && warn "/ is read-write right now; it will be read-only afterwards"

say "removing /etc/upstart/$JOB_NAME.conf from $(target)"
OUT="$(remote_capture "$(early_remove_script)" "OK removed")"
RC=$?
printf '%s\n' "$OUT" | sed 's/^/   device: /'

case "$OUT" in
    *"OK not installed"*) say "nothing to do: the hook was not installed"; exit 0 ;;
    *"OK removed"*)
        ROOT_STATE="$(remote_capture "$(early_root_state_script)" ro)"
        [ "$ROOT_STATE" = ro ] ||
            warn "/ is '$ROOT_STATE' on the device, not read-only! Run 'mntroot ro' there (or a clean 'reboot'); do not hold the power button until it is read-only."
        ;;
    *)
        # Failed, or the session dropped before the confirmation (M1).
        warn "no confirmation from the device (ssh rc $RC); checking what is on p1 now"
        early_requery "the removal was interrupted" "scripts/uninstall-early-boot.sh"
        case "$(state installed)" in
            none) say "the hook is gone from p1; the confirmation was lost (session dropped?)" ;;
            *)    die "removal failed: /etc/upstart/$JOB_NAME.conf is still on p1 (see the device lines above); re-run this script" ;;
        esac
        ;;
esac

VERIFY="$(remote_capture "$(early_upstart_script gone)" "OK status: Unknown job: $JOB_NAME")"
case "$VERIFY" in
    OK*) say "upstart no longer knows $JOB_NAME" ;;
    *)   warn "upstart still lists $JOB_NAME (${VERIFY#ERR }); the file is gone, so it cannot run after the next reboot" ;;
esac
say "early boot hook removed; Code Kindling starts via the bridge (framework_ready) again"
exit 0
