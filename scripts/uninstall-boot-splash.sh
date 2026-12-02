#!/bin/sh
# shellcheck shell=sh
#
# uninstall-boot-splash.sh: put the Amazon boot splash back on a STOCK Kindle.
#
# Undoes scripts/install-boot-splash.sh: copies
# /opt/amazon/low_level_screens/splash.png.amazon back over splash.png on the
# stock root (p1) (temp file + md5 + rename, sync, md5 again) and removes the
# backup only once splash.png verifiably has its content. mntroot rw ... ro,
# also on failure or a dropped ssh session; afterwards checks / is read-only.
# Nothing else on p1 is touched. Idempotent: with no backup and the Amazon
# splash in place it does nothing.
#
# Runs on the HOST, over ssh to the Kindle booted into STOCK with USBNetwork.
# Without a host, from a stock shell:
#   cd /opt/amazon/low_level_screens && mntroot rw &&
#   cp splash.png.amazon splash.png.tmp && mv splash.png.tmp splash.png &&
#   sync && md5sum splash.png splash.png.amazon    (the same md5 twice? then)
#   rm splash.png.amazon; mntroot ro
# (from Code Kindling's shell: the same inside `chroot /proc/1/root`).
#
# Usage: scripts/uninstall-boot-splash.sh [--dry-run] [--ip ADDR]
# Env:   KINDLE_IP (default 192.168.15.244), KINDLE_USER, SSH_OPTS, DRY_RUN=1

HERE="$(cd "$(dirname "$0")" && pwd)"
# shellcheck source=scripts/lib/remote.sh
. "$HERE/lib/remote.sh"
# shellcheck source=scripts/lib/early-boot.sh
. "$HERE/lib/early-boot.sh"
# shellcheck source=scripts/lib/boot-splash.sh
. "$HERE/lib/boot-splash.sh"

usage() { sed -n '2,23p' "$0" | sed 's/^# \{0,1\}//'; exit "${1:-0}"; }

while [ $# -gt 0 ]; do
    case "$1" in
        --dry-run) DRY_RUN=1 ;;
        --ip)      [ $# -ge 2 ] || usage 1; KINDLE_IP="$2"; shift ;;
        -h|--help) usage 0 ;;
        *)         warn "unknown argument: $1"; usage 1 ;;
    esac
    shift
done

FACTS="$(remote_capture "$(splash_facts_script)" "stock=1
ota=0
root=ro
dir=1
cur=0123456789abcdef0123456789abcdef
bak=$AMAZON_SPLASH_MD5
tmp=0")" || die "cannot reach $(target) (USBNetwork up? see docs/INSTALL.md)"
[ "$(fact stock)" = 1 ] ||
    die "$(target) is not running stock (no /etc/upstart/system_setup.conf). From Code Kindling's shell use the commands in docs/RECOVERY.md inside 'chroot /proc/1/root'"
[ "$(fact ota)" = 0 ] || die "an OTA update is running on the device; try again later"
[ "$(fact dir)" = 1 ] || die "no $SPLASH_DIR_REL on the device (unknown firmware); refusing"
CUR="$(fact cur)"; BAK="$(fact bak)"

if [ "$BAK" = none ]; then
    if [ "$CUR" = "$AMAZON_SPLASH_MD5" ]; then
        [ "$(fact tmp)" = 1 ] && warn "a leftover splash.png temp file is on p1 (harmless; upstart and eips never read it)"
        say "nothing to do: p1 has the Amazon splash.png and no backup (not installed)"
        exit 0
    fi
    die "no splash.png.amazon on p1 to restore from, and splash.png (md5 $CUR) is not the known Amazon splash ($AMAZON_SPLASH_MD5). If it is the stock one of another firmware, there is nothing to undo. Otherwise restore it from the p1 backup (docs/RECOVERY.md)."
fi
[ "$BAK" = "$AMAZON_SPLASH_MD5" ] ||
    warn "splash.png.amazon (md5 $BAK) is not the known Amazon splash of FW 5.12.2.2 (other firmware, or installed with --force); restoring it as it is"
[ "$(fact root)" = rw ] && warn "/ is read-write right now; it will be read-only afterwards"

say "restoring $SPLASH_DIR_REL/splash.png from splash.png.amazon on $(target)"
OUT="$(remote_capture "$(early_prelude)
$(early_guard)
DST=$REMOTE_SPLASH
BAK=$REMOTE_SPLASH_BAK
TMP=$REMOTE_SPLASH_TMP
BTMP=$REMOTE_SPLASH_BAK_TMP
WANT=$BAK
trap 'rm -f \"\$TMP\"; early_finish' EXIT
[ \"\$(md5 \"\$BAK\")\" = \"\$WANT\" ] || { echo 'ERR splash.png.amazon changed since the check; re-run'; exit 3; }
RW=1
mntroot rw >/dev/null 2>&1
root_rw || { echo 'ERR could not remount / read-write'; exit 4; }
rm -f \"\$TMP\" \"\$BTMP\"
if [ \"\$(md5 \"\$DST\")\" != \"\$WANT\" ]; then
    cp -p \"\$BAK\" \"\$TMP\" && sync || { echo 'ERR copy on p1 failed'; exit 5; }
    [ \"\$(md5 \"\$TMP\")\" = \"\$WANT\" ] || { echo 'ERR checksum mismatch on p1 (tmp)'; exit 5; }
    mv -f \"\$TMP\" \"\$DST\" && sync || { echo 'ERR rename on p1 failed'; exit 6; }
fi
[ \"\$(md5 \"\$DST\")\" = \"\$WANT\" ] || { echo 'ERR checksum mismatch on splash.png after the restore; backup kept'; exit 6; }
rm -f \"\$BAK\" && sync
[ ! -e \"\$BAK\" ] || { echo 'ERR could not remove splash.png.amazon (splash.png is restored)'; exit 7; }
echo 'OK restored'
exit 0" "OK restored")"
RC=$?
printf '%s\n' "$OUT" | sed 's/^/   device: /'

case "$OUT" in
    *"OK restored"*)
        splash_check_ro ;;
    *)
        # Failed, or the session dropped before the confirmation (M1).
        warn "no confirmation from the device (ssh rc $RC); checking what is on p1 now"
        splash_requery "the restore was interrupted" "scripts/uninstall-boot-splash.sh"
        case "$(fact cur):$(fact bak)" in
            "$BAK:none") say "the Amazon splash is back and the backup gone; the confirmation was lost (session dropped?)" ;;
            "$BAK:$BAK") die "splash.png is restored, but splash.png.amazon is still there (see the device lines above); re-run this script" ;;
            *":$BAK")    die "not restored: splash.png.amazon is still on p1 and intact (see the device lines above); re-run this script" ;;
            *)           splash_unknown_state "p1 has splash.png md5 $(fact cur), backup $(fact bak)" "scripts/uninstall-boot-splash.sh" ;;
        esac
        ;;
esac
say "Amazon boot splash restored (md5 $BAK); splash.png.amazon removed"
exit 0
