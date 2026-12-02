#!/bin/sh
# shellcheck shell=sh
#
# deploy.sh: build the Code Kindling rootfs and push it to the Kindle.
#
#   1. make kindle-build                       (skip with --no-build)
#   2. upload output/images/rootfs.ext3 to /mnt/us/kindling/rootfs.ext3.new.part
#      (gzip-streamed over ssh when the device has gunzip, else scp)
#   3. verify md5 on the device, then rename .part -> rootfs.ext3.new
#   4. refresh /mnt/us/emergency.sh if it differs from scripts/emergency.sh
#      (syntax-checked with sh -n / busybox sh -n first, md5-verified after
#      the upload, then renamed into place; skip with --no-switcher)
#   5. reboot (skip with --no-reboot)
#
# The running image is NEVER overwritten: while Code Kindling runs,
# rootfs.ext3 is loop-mounted read-write from p4, and writing over it would
# corrupt the live system. At the next boot, emergency.sh renames
# rootfs.ext3.new -> rootfs.ext3 BEFORE mounting it, and keeps the previous
# image as rootfs.ext3.old. If the new image fails to mount, it rolls back
# automatically and stock boots once. When the storage lacks room for the
# upload (image + 16 MiB), an older rootfs.ext3.old is deleted first. The same flow works whether the device
# currently runs Code Kindling or stock (USBNetwork/SSH).
#
# Usage: scripts/deploy.sh [--no-build] [--no-reboot] [--no-switcher] [--dry-run]
#                          [--rootfs PATH] [--ip ADDR] [ADDR]
# Env:   KINDLE_IP (default 192.168.15.244), KINDLE_USER, SSH_OPTS, DRY_RUN=1,
#        EMERGENCY_SH (switcher to install, default scripts/emergency.sh)

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/.." && pwd)"
# shellcheck source=scripts/lib/remote.sh
. "$HERE/lib/remote.sh"

ROOTFS="${ROOTFS:-$ROOT/output/images/rootfs.ext3}"
BUILD=1
REBOOT=1
UPDATE_SWITCHER=1
KDIR="${DEPLOY_KDIR:-/mnt/us/kindling}"   # DEPLOY_KDIR: tests only
PART="$KDIR/rootfs.ext3.new.part"
NEW="$KDIR/rootfs.ext3.new"

usage() { sed -n '2,28p' "$0" | sed 's/^# \{0,1\}//'; exit "${1:-0}"; }

while [ $# -gt 0 ]; do
    case "$1" in
        --no-build)  BUILD=0 ;;
        --no-reboot) REBOOT=0 ;;
        --no-switcher) UPDATE_SWITCHER=0 ;;
        --dry-run)   DRY_RUN=1 ;;
        --rootfs)    [ $# -ge 2 ] || usage 1; ROOTFS="$2"; shift ;;
        --ip)        [ $# -ge 2 ] || usage 1; KINDLE_IP="$2"; shift ;;
        -h|--help)   usage 0 ;;
        -*)          warn "unknown argument: $1"; usage 1 ;;
        *)           KINDLE_IP="$1" ;;
    esac
    shift
done

if [ "$BUILD" = 1 ]; then
    say "building rootfs (make kindle-build)"
    if [ "$DRY_RUN" = 1 ]; then
        echo "[dry-run] make -C $ROOT kindle-build"
    else
        make -C "$ROOT" kindle-build || die "build failed"
    fi
fi

[ -f "$ROOTFS" ] || die "rootfs image not found: $ROOTFS (run make kindle-build)"
SIZE="$(stat -L -c %s "$ROOTFS" 2>/dev/null || wc -c <"$ROOTFS")"
MD5="$(md5sum <"$ROOTFS" | cut -d' ' -f1)"
say "image: $ROOTFS ($((SIZE / 1024 / 1024)) MiB, md5 $MD5)"
say "target: $(target):$NEW"

# The device must be reachable and have room for a second image.
remote "mkdir -p $KDIR" || die "cannot reach $(target) (USB networking up? see docs/INSTALL.md)"
NEED_KB=$((SIZE / 1024 + 16384))

# free_kb: free KiB in $KDIR on the device, or "unknown". stat -f works on
# stock and inside the Code Kindling chroot; busybox df there resolves $KDIR
# through /proc/mounts, which lists stock paths (it can report "/" instead of
# p4), so it is only the fallback and "/" counts as unknown.
free_kb() {
    _f="$(remote_capture "stat -f -c '%a %S' $KDIR 2>/dev/null || df -k $KDIR | tail -n 1 | awk '{ if (\$NF == \"/\") print \"unknown\"; else print \$4, 1024 }'" "$1")"
    # shellcheck disable=SC2086
    set -- $_f
    case "${1:-}${2:-}" in
        ''|*[!0-9]*) echo unknown ;;
        *) echo $(($1 * $2 / 1024)) ;;
    esac
}

AVAIL_KB="$(free_kb "999999999 1024")"
if [ "$AVAIL_KB" != unknown ] && [ "$AVAIL_KB" -lt "$NEED_KB" ]; then
    # A rootfs.ext3.old from an earlier update is never the rollback target of
    # this one (applying it renames the current image to .old), so it can go.
    OLD="$(remote_capture "[ -f $KDIR/rootfs.ext3.old ] && echo yes" no)"
    if [ "$OLD" = yes ]; then
        say "removing the previous image rootfs.ext3.old to make room"
        remote "rm -f $KDIR/rootfs.ext3.old && sync" || die "could not remove $KDIR/rootfs.ext3.old"
        AVAIL_KB="$(free_kb "999999999 1024")"
    fi
fi
case "$AVAIL_KB" in
    unknown) warn "could not read free space on the device; continuing" ;;
    *) [ "$AVAIL_KB" -ge "$NEED_KB" ] ||
           die "not enough space in $KDIR: ${AVAIL_KB} KiB free, need ${NEED_KB} KiB (image + 16 MiB); nothing uploaded" ;;
esac

say "uploading (to $PART)"
HAVE_GUNZIP="$(remote_capture "command -v gunzip >/dev/null 2>&1 && echo yes" yes)"
if [ "$HAVE_GUNZIP" = yes ]; then
    if [ "$DRY_RUN" = 1 ]; then
        printf '[dry-run] gzip -1 -c %s | ssh %s gunzip -c > %s\n' "$ROOTFS" "$(target)" "$PART"
    else
        # shellcheck disable=SC2086
        gzip -1 -c "$ROOTFS" | ssh $SSH_BASE_OPTS ${SSH_OPTS:-} "$(target)" "gunzip -c > $PART" ||
            die "upload failed"
    fi
else
    push "$ROOTFS" "$PART" || die "upload failed"
fi

say "verifying"
RMD5="$(remote_capture "md5sum $PART | cut -d' ' -f1" "$MD5")"
if [ "$RMD5" != "$MD5" ]; then
    remote "rm -f $PART"
    die "checksum mismatch on device (got '$RMD5', want $MD5); upload removed"
fi
remote "mv -f $PART $NEW && sync" || die "could not rename $PART -> $NEW"
say "installed $NEW (applied by emergency.sh at the next boot; previous image kept as rootfs.ext3.old)"

# The rootfs.ext3.new hand-over needs the matching boot switcher: refresh
# /mnt/us/emergency.sh when it differs (it copies itself to tmpfs before
# running, so replacing the file is always safe).
if [ "$UPDATE_SWITCHER" = 1 ]; then
    EM_LOCAL="${EMERGENCY_SH:-$ROOT/scripts/emergency.sh}"
    # A broken switcher would be run by the jailbreak at every boot: refuse
    # to push one that doesn't even parse (stock runs it with busybox ash).
    sh -n "$EM_LOCAL" || die "$EM_LOCAL has a syntax error; refusing to install it"
    if command -v busybox >/dev/null 2>&1; then
        busybox sh -n "$EM_LOCAL" || die "$EM_LOCAL fails 'busybox sh -n'; refusing to install it"
    fi
    EM_MD5="$(md5sum <"$EM_LOCAL" | cut -d' ' -f1)"
    EM_REMOTE="$(remote_capture "md5sum /mnt/us/emergency.sh 2>/dev/null | cut -d' ' -f1" "$EM_MD5")"
    if [ "$EM_REMOTE" != "$EM_MD5" ]; then
        say "updating /mnt/us/emergency.sh (boot switcher)"
        push "$EM_LOCAL" /mnt/us/emergency.sh.new ||
            die "could not upload /mnt/us/emergency.sh.new"
        EM_NEW="$(remote_capture "md5sum /mnt/us/emergency.sh.new | cut -d' ' -f1" "$EM_MD5")"
        if [ "$EM_NEW" != "$EM_MD5" ]; then
            remote "rm -f /mnt/us/emergency.sh.new"
            die "emergency.sh checksum mismatch on device (got '$EM_NEW', want $EM_MD5); not installed"
        fi
        remote "chmod 755 /mnt/us/emergency.sh.new; mv -f /mnt/us/emergency.sh.new /mnt/us/emergency.sh && sync" ||
            die "could not update /mnt/us/emergency.sh (the new image would not be applied)"
    fi
fi

FLAG="$(remote_capture "[ -f $KDIR/boot.flag ] && echo yes" yes)"
[ "$FLAG" = yes ] || warn "$KDIR/boot.flag is missing: the device will boot stock (touch it to boot Code Kindling)"

if [ "$REBOOT" = 1 ]; then
    say "rebooting the Kindle"
    # Code Kindling: /sbin/reboot stops services, stage 3 does reboot -f.
    # Stock: plain reboot. The ssh session dies with dropbear either way.
    remote "sync; (sleep 1; /sbin/reboot) >/dev/null 2>&1 </dev/null &" || true
    say "deployed. Watch /mnt/us/kindling/boot.log (or last-boot.log) if it doesn't come up."
else
    say "deployed; reboot the Kindle to switch images"
fi
exit 0
