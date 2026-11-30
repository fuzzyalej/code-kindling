#!/bin/sh
# shellcheck shell=sh
#
# setup-first-time.sh: prepare a jailbroken stock Kindle PW2 for Code Kindling.
# Runs on the HOST and talks to the Kindle (stock OS, USBNetwork/SSH) as root.
#
#   1. creates /mnt/us/kindling/
#   2. copies rootfs.ext3 -> /mnt/us/kindling/rootfs.ext3 (checked with md5)
#   3. installs scripts/emergency.sh -> /mnt/us/emergency.sh (an existing one is
#      kept as /mnt/us/kindling/emergency.sh.orig)
#   4. creates /mnt/us/kindling/boot.flag ONLY if stock-backup.img exists
#      (run scripts/backup-stock.sh first) or --skip-backup is given
#   5. prints recovery instructions
#
# Usage: scripts/setup-first-time.sh [--dry-run] [--skip-backup] [--no-flag]
#                                    [--rootfs PATH] [--ip ADDR]
# Env:   KINDLE_IP (default 192.168.15.244), KINDLE_USER, SSH_OPTS, DRY_RUN=1

HERE="$(cd "$(dirname "$0")" && pwd)"
# shellcheck source=scripts/lib/remote.sh
. "$HERE/lib/remote.sh"

ROOTFS="${ROOTFS:-$HERE/../output/images/rootfs.ext3}"
EMERGENCY="$HERE/emergency.sh"
SKIP_BACKUP=0
MAKE_FLAG=1
KDIR=/mnt/us/kindling

usage() { sed -n '2,20p' "$0" | sed 's/^# \{0,1\}//'; exit "${1:-0}"; }

while [ $# -gt 0 ]; do
    case "$1" in
        --dry-run)     DRY_RUN=1 ;;
        --skip-backup) SKIP_BACKUP=1 ;;
        --no-flag)     MAKE_FLAG=0 ;;
        --rootfs)      [ $# -ge 2 ] || usage 1; ROOTFS="$2"; shift ;;
        --ip)          [ $# -ge 2 ] || usage 1; KINDLE_IP="$2"; shift ;;
        -h|--help)     usage 0 ;;
        *)             warn "unknown argument: $1"; usage 1 ;;
    esac
    shift
done

[ -f "$ROOTFS" ]    || die "rootfs image not found: $ROOTFS (build it, or pass --rootfs)"
[ -f "$EMERGENCY" ] || die "missing $EMERGENCY"
sh -n "$EMERGENCY"  || die "$EMERGENCY has a syntax error; refusing to install it"

local_md5() { md5sum "$1" | cut -d' ' -f1; }

say "Target: $(target)  rootfs: $ROOTFS"

say "Checking connectivity"
remote 'test -d /mnt/us' || die "cannot reach Kindle at $(target), or /mnt/us is not mounted (unplug USB mass storage?)"

say "Creating $KDIR"
remote "mkdir -p $KDIR" || die "mkdir $KDIR failed"

say "Checking free space on /mnt/us"
need_kb=$(( ( $(wc -c <"$ROOTFS") + 1023 ) / 1024 ))
free_kb="$(remote_capture "df -k /mnt/us | tail -n 1 | awk '{print \$4}'" 999999999)"
case "$free_kb" in ''|*[!0-9]*) die "could not read free space on /mnt/us (got '$free_kb')" ;; esac
[ "$free_kb" -gt "$need_kb" ] || die "not enough space on /mnt/us: need ${need_kb}K, have ${free_kb}K"

say "Copying rootfs (${need_kb}K)"
push "$ROOTFS" "$KDIR/rootfs.ext3.tmp" || die "scp rootfs failed"
want="$(local_md5 "$ROOTFS")"
got="$(remote_capture "md5sum $KDIR/rootfs.ext3.tmp | cut -d' ' -f1" "$want")"
if [ "$want" != "$got" ]; then
    remote "rm -f $KDIR/rootfs.ext3.tmp"
    die "rootfs checksum mismatch (local $want, kindle $got)"
fi
remote "mv -f $KDIR/rootfs.ext3.tmp $KDIR/rootfs.ext3 && sync" || die "could not move rootfs into place"

say "Installing boot-switcher at /mnt/us/emergency.sh"
# Keep a foreign emergency.sh (for example a jailbreak repair script) instead of clobbering it.
remote "if [ -f /mnt/us/emergency.sh ] && ! grep -q 'Code Kindling boot-switcher' /mnt/us/emergency.sh; then cp -f /mnt/us/emergency.sh $KDIR/emergency.sh.orig && echo '   kept existing emergency.sh as $KDIR/emergency.sh.orig'; fi" \
    || die "could not back up existing emergency.sh"
push "$EMERGENCY" /mnt/us/emergency.sh.tmp || die "scp emergency.sh failed"
remote "mv -f /mnt/us/emergency.sh.tmp /mnt/us/emergency.sh && chmod +x /mnt/us/emergency.sh 2>/dev/null; rm -f $KDIR/boot.attempts; sync" \
    || die "could not install emergency.sh"

if [ "$MAKE_FLAG" = 1 ]; then
    if [ "$SKIP_BACKUP" = 1 ]; then
        warn "--skip-backup: enabling Code Kindling WITHOUT a stock p1 backup"
        have_backup=1
    else
        say "Checking for $KDIR/stock-backup.img"
        if remote "test -s $KDIR/stock-backup.img"; then have_backup=1; else have_backup=0; fi
    fi
    if [ "$have_backup" = 1 ]; then
        say "Enabling Code Kindling boot (boot.flag)"
        remote "rm -f $KDIR/boot.flag.disabled; touch $KDIR/boot.flag && sync" || die "could not create boot.flag"
    else
        warn "no $KDIR/stock-backup.img: refusing to create boot.flag."
        warn "Run scripts/backup-stock.sh first, then re-run this script (or pass --skip-backup)."
        MAKE_FLAG=0
        FLAG_REFUSED=1
    fi
fi

cat <<EOF

Done. Files on the Kindle:
  /mnt/us/emergency.sh             boot-switcher (run by the jailbreak bridge on every boot)
  $KDIR/rootfs.ext3     Code Kindling root filesystem
  $KDIR/boot.flag       $( [ "$MAKE_FLAG" = 1 ] && echo "present: next reboot starts Code Kindling" || echo "NOT created: stock keeps booting" )
  $KDIR/boot.log        boot-switcher log (read this first when something goes wrong)

To boot Code Kindling now:  ssh $(target) reboot   (UNPLUG USB during boot)

RECOVERY (no soldering needed; see docs/RECOVERY.md):
  * Code Kindling hangs or crashes: after 3 failed boots in a row the
    switcher renames boot.flag -> boot.flag.disabled by itself and stock boots.
    Hold power ~20s to force a reboot each time.
  * Faster: hold power 20s, boot with USB PLUGGED IN (stock should skip the switch while
    /mnt/us is exported), delete kindling/boot.flag from the USB drive, eject, reboot.
  * From Code Kindling SSH:  rm /mnt/storage/kindling/boot.flag && reboot -f
  * Stock rootfs broken: 'idme --postmode diags' + reboot -> diags (p2), then
    dd if=/mnt/us/kindling/stock-backup.img of=/dev/mmcblk0p1 bs=1M
EOF

[ "${FLAG_REFUSED:-0}" = 1 ] && exit 2
exit 0
