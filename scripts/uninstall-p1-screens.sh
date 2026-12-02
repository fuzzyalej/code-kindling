#!/bin/sh
# shellcheck shell=sh
#
# uninstall-p1-screens.sh: put the Amazon low level screens back on a STOCK Kindle.
#
# Undoes scripts/install-p1-screens.sh: for every
# /opt/amazon/low_level_screens/<name>.png.amazon backup on the stock root
# (p1) (critbatt, reboot, repair, update_initial, update_success,
# update_failure), copies it back over <name>.png (temp file + md5 + rename,
# sync, md5 again) and removes the backup only once <name>.png verifiably
# has its content. mntroot rw ... ro, also on failure or a dropped ssh
# session; afterwards checks / is read-only. Nothing else on p1 is touched
# (the boot splash has its own scripts/uninstall-boot-splash.sh; this
# reminds you if its splash.png.amazon is still there). Idempotent: with no
# backups and the Amazon files in place it does nothing.
#
# Runs on the HOST, over ssh to the Kindle booted into STOCK with USBNetwork.
# Without a host, from a stock shell (per screen, e.g. critbatt):
#   cd /opt/amazon/low_level_screens && mntroot rw &&
#   cp critbatt.png.amazon critbatt.png.tmp && mv critbatt.png.tmp critbatt.png &&
#   sync && md5sum critbatt.png critbatt.png.amazon   (the same md5 twice? then)
#   rm critbatt.png.amazon; mntroot ro
# (from Code Kindling's shell: the same inside `chroot /proc/1/root`).
#
# Usage: scripts/uninstall-p1-screens.sh [--dry-run] [--ip ADDR]
# Env:   KINDLE_IP (default 192.168.15.244), KINDLE_USER, SSH_OPTS, DRY_RUN=1

HERE="$(cd "$(dirname "$0")" && pwd)"
# shellcheck source=scripts/lib/remote.sh
. "$HERE/lib/remote.sh"
# shellcheck source=scripts/lib/early-boot.sh
. "$HERE/lib/early-boot.sh"
# shellcheck source=scripts/lib/boot-splash.sh
. "$HERE/lib/boot-splash.sh"
# shellcheck source=scripts/lib/p1-screens.sh
. "$HERE/lib/p1-screens.sh"

usage() { sed -n '2,26p' "$0" | sed 's/^# \{0,1\}//'; exit "${1:-0}"; }

while [ $# -gt 0 ]; do
    case "$1" in
        --dry-run) DRY_RUN=1 ;;
        --ip)      [ $# -ge 2 ] || usage 1; KINDLE_IP="$2"; shift ;;
        -h|--help) usage 0 ;;
        *)         warn "unknown argument: $1"; usage 1 ;;
    esac
    shift
done

# A dry run pretends every screen is installed (ours in place, backups there).
dry_facts() {
    screens_dry_facts | sed -e 's/^\(cur_[a-z_]*\)=.*/\1=0123456789abcdef0123456789abcdef/'
    for _n in $SCREENS; do echo "bak_$_n=$(amazon_md5 "$_n")"; done
}
FACTS="$(remote_capture "$(screens_facts_script)" "$(dry_facts | grep -v '^bak_.*=none$')")" ||
    die "cannot reach $(target) (USBNetwork up? see docs/INSTALL.md)"
[ "$(fact stock)" = 1 ] ||
    die "$(target) is not running stock (no /etc/upstart/system_setup.conf). From Code Kindling's shell use the commands in docs/RECOVERY.md inside 'chroot /proc/1/root'"
[ "$(fact ota)" = 0 ] || die "an OTA update is running on the device; try again later"
[ "$(fact dir)" = 1 ] || die "no $SCREENS_DIR_REL on the device (unknown firmware); refusing"

splash_note() {
    [ "$(fact splash_bak)" = 1 ] || return 0
    say "note: the boot splash swap is still installed (splash.png.amazon); scripts/uninstall-boot-splash.sh restores it"
}

LIST=""; PROBLEMS=""
for n in $SCREENS; do
    C="$(fact "cur_$n")"; B="$(fact "bak_$n")"; A="$(amazon_md5 "$n")"
    if [ "$B" = none ] || [ -z "$B" ]; then
        [ "$(fact "tmp_$n")" = 1 ] && warn "a leftover $n.png temp file is on p1 (harmless; upstart and eips never read it)"
        [ "$C" = "$A" ] && continue
        PROBLEMS="$PROBLEMS $n"
        warn "no $n.png.amazon on p1 to restore from, and $n.png (md5 $C) is not the known Amazon file ($A). If it is the stock one of another firmware, there is nothing to undo. Otherwise restore it from the p1 backup (docs/RECOVERY.md)."
        continue
    fi
    [ "$B" = "$A" ] ||
        warn "$n.png.amazon (md5 $B) is not the known Amazon file of FW 5.12.2.2 (other firmware, or installed with --force); restoring it as it is"
    LIST="$LIST $n:$B"
done
LIST="${LIST# }"

if [ -z "$LIST" ]; then
    [ -z "$PROBLEMS" ] || die "nothing restored; see the warnings above"
    say "nothing to do: p1 has the Amazon low level screens and no backups (not installed)"
    splash_note
    exit 0
fi
[ "$(fact root)" = rw ] && warn "/ is read-write right now; it will be read-only afterwards"

say "restoring from the .amazon backups on $(target):$(for e in $LIST; do printf ' %s' "${e%%:*}"; done)"
OUT="$(remote_capture "$(early_prelude)
$(early_guard)
D=$REMOTE_SCREENS_DIR
TMP=''
trap 'rm -f \"\$TMP\"; early_finish' EXIT
for e in $LIST; do
    n=\${e%%:*}; w=\${e#*:}
    [ \"\$(md5 \"\$D/\$n.png.amazon\")\" = \"\$w\" ] || { echo \"ERR \$n.png.amazon changed since the check; re-run\"; exit 3; }
done
RW=1
mntroot rw >/dev/null 2>&1
root_rw || { echo 'ERR could not remount / read-write'; exit 4; }
for e in $LIST; do
    n=\${e%%:*}; w=\${e#*:}
    DST=\"\$D/\$n.png\"; BAK=\"\$DST.amazon\"; TMP=\"\$DST.kindling-tmp\"
    rm -f \"\$TMP\" \"\$DST.amazon-tmp\"
    if [ \"\$(md5 \"\$DST\")\" != \"\$w\" ]; then
        cp -p \"\$BAK\" \"\$TMP\" && sync || { echo \"ERR copy of \$n on p1 failed\"; exit 5; }
        [ \"\$(md5 \"\$TMP\")\" = \"\$w\" ] || { echo \"ERR checksum mismatch on p1 (\$n tmp)\"; exit 5; }
        mv -f \"\$TMP\" \"\$DST\" && sync || { echo \"ERR rename of \$n on p1 failed\"; exit 6; }
    fi
    [ \"\$(md5 \"\$DST\")\" = \"\$w\" ] || { echo \"ERR checksum mismatch on \$n.png after the restore; backup kept\"; exit 6; }
    rm -f \"\$BAK\" && sync
    [ ! -e \"\$BAK\" ] || { echo \"ERR could not remove \$n.png.amazon (\$n.png is restored)\"; exit 7; }
    echo \"INFO restored \$n.png\"
done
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
        screens_requery "the restore was interrupted" "scripts/uninstall-p1-screens.sh"
        LEFT=""
        for e in $LIST; do
            n=${e%%:*}; w=${e#*:}
            case "$(fact "cur_$n"):$(fact "bak_$n")" in
                "$w:none") ;;
                "$w:$w")   LEFT="$LEFT $n(restored,backup-left)" ;;
                *":$w")    LEFT="$LEFT $n" ;;
                *)         screens_unknown_state "p1 has $n.png md5 $(fact "cur_$n"), backup $(fact "bak_$n")" "scripts/uninstall-p1-screens.sh" ;;
            esac
        done
        [ -z "$LEFT" ] ||
            die "not restored:$LEFT; their .amazon backups are still on p1 and intact (see the device lines above); re-run this script"
        say "every screen is back and its backup gone; the confirmation was lost (session dropped?)"
        ;;
esac
say "Amazon low level screens restored; .amazon backups removed"
splash_note
[ -z "$PROBLEMS" ] || die "not restored (no backup, unknown file):$PROBLEMS"
exit 0
