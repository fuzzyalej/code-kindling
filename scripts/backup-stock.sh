#!/bin/sh
# shellcheck shell=sh
#
# backup-stock.sh: back up the stock rootfs partition (p1) to the user partition.
# Runs on the HOST and talks to the stock Kindle over ssh as root.
#
#   dd if=/dev/mmcblk0p1 of=/mnt/us/kindling/stock-backup.img bs=1M
#
# p1 is only ever READ. Before copying, checks free space on /mnt/us against
# the size of p1. Afterwards compares md5 of the partition and the image.
# An existing backup that already verifies is kept, unless --force is given.
#
# Usage: scripts/backup-stock.sh [--dry-run] [--force] [--ip ADDR]
# Env:   KINDLE_IP (default 192.168.15.244), KINDLE_USER, SSH_OPTS, DRY_RUN=1

HERE="$(cd "$(dirname "$0")" && pwd)"
# shellcheck source=scripts/lib/remote.sh
. "$HERE/lib/remote.sh"

SRC=/dev/mmcblk0p1
KDIR=/mnt/us/kindling
IMG="$KDIR/stock-backup.img"
FORCE=0

usage() { sed -n '2,15p' "$0" | sed 's/^# \{0,1\}//'; exit "${1:-0}"; }

while [ $# -gt 0 ]; do
    case "$1" in
        --dry-run) DRY_RUN=1 ;;
        --force)   FORCE=1 ;;
        --ip)      [ $# -ge 2 ] || usage 1; KINDLE_IP="$2"; shift ;;
        -h|--help) usage 0 ;;
        *)         warn "unknown argument: $1"; usage 1 ;;
    esac
    shift
done

say "Target: $(target)"
remote "test -b $SRC && test -d /mnt/us" || die "cannot reach $(target), or $SRC / /mnt/us missing"
remote "mkdir -p $KDIR" || die "mkdir $KDIR failed"

# Size of p1 in KiB, from /proc/partitions (blocks are 1K). 'mmcblk0p1' is the 4th field.
p1_kb="$(remote_capture "awk '\$4==\"mmcblk0p1\"{print \$3}' /proc/partitions" 358400)"
case "$p1_kb" in ''|*[!0-9]*) die "could not read size of $SRC (got '$p1_kb')" ;; esac
say "p1 size: ${p1_kb}K"

src_md5() { remote_capture "md5sum $SRC | cut -d' ' -f1" "d41d8cd98f00b204e9800998ecf8427e"; }
img_md5() { remote_capture "md5sum $IMG | cut -d' ' -f1" "d41d8cd98f00b204e9800998ecf8427e"; }

if [ "$FORCE" = 0 ] && [ "$DRY_RUN" = 0 ] && remote "test -s $IMG"; then
    say "Existing backup found; verifying it"
    a="$(src_md5)"; b="$(img_md5)"
    if [ -n "$a" ] && [ "$a" = "$b" ]; then
        say "Existing $IMG matches $SRC (md5 $a). Nothing to do."
        exit 0
    fi
    warn "existing backup does not match p1 (p1 $a, img $b); re-creating it"
fi

# Free space, counting the space an old backup would free up.
free_kb="$(remote_capture "df -k /mnt/us | tail -n 1 | awk '{print \$4}'" 999999999)"
old_kb="$(remote_capture "if [ -f $IMG ]; then du -k $IMG | cut -f1; else echo 0; fi" 0)"
case "$free_kb$old_kb" in ''|*[!0-9]*) die "could not read free space (free='$free_kb' old='$old_kb')" ;; esac
avail=$((free_kb + old_kb))
need=$((p1_kb + 1024))
[ "$avail" -gt "$need" ] || die "not enough space on /mnt/us: need ${need}K, have ${avail}K"

say "Copying $SRC -> $IMG (read-only on p1; takes a few minutes)"
remote "sync; dd if=$SRC of=$IMG.tmp bs=1M && sync" || { remote "rm -f $IMG.tmp"; die "dd failed"; }

say "Verifying (md5sum of partition vs image)"
a="$(src_md5)"
b="$(remote_capture "md5sum $IMG.tmp | cut -d' ' -f1" "$a")"
if [ -z "$a" ] || [ "$a" != "$b" ]; then
    remote "rm -f $IMG.tmp"
    die "verification FAILED (p1 $a, image $b); backup removed"
fi
remote "mv -f $IMG.tmp $IMG && sync" || die "could not move backup into place"
say "Backup OK: $IMG (md5 $a)"
say "Also copy it to your host:  scp $(target):$IMG ."
exit 0
