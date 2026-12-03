#!/bin/sh
# shellcheck shell=sh
#
# install-wfm-splash.sh: our splash as the FIRST logo of a boot (~4.4 s).
#
# The first picture of every boot is not drawn from p1: recovery-util, the
# /init of the kernel's initramfs, draws images/splash.raw.gz from a hidden
# FAT (Amazon's "waveform partition") at raw eMMC byte 0x1C41000, just before
# p1. This puts our splash there (the same picture as the boot splash swap's
# p1 splash.png, scripts/install-boot-splash.sh), so a boot shows ours from
# ~4.4 s instead of the Amazon logo. Runs on the HOST, over ssh to the
# Kindle: from Code Kindling (WiFi or USB; the device side runs in the stock
# root through `chroot /proc/1/root`) or from stock with USBNetwork.
#
#   1. device facts, read-only: the stock root is there, no OTA, the stock
#      display job is not running (it mounts this FAT at boot), p1 starts at
#      0x2000000, the region's boot sector is the FAT we know (checked before
#      anything is attached), nothing is mounted or attached there; then a
#      FREE loop is attached READ-ONLY at byte 29626368: /dev/loop/N, the
#      first N >= 9 that sysfs shows unbound (never busybox's losetup -f,
#      which on the device names a /dev/loop0 that doesn't exist), the node
#      made on the tmpfs /dev only if missing; proved before (unbound) and
#      after (sysfs offset, backing /dev/mmcblk0, size, the boot sector
#      through the loop); the FAT mounted -o ro, splash.raw.gz md5 read,
#      released (only our loop detached, only our node removed)
#   2. source: the device's kindling/splash.png (what kindling-early-splash
#      renders), --png FILE, or --render (built here from src/kindling-splash,
#      the identical picture); converted on the host by
#      tools/wfm-splash/wfm-splash.py (758x1024 PNG -> 768x1024 raw, gzip)
#      and checked (exactly 786432 bytes decompressed)
#   3. upload to the stock tmpfs (/var/tmp), md5 verified there
#   4. one-time backups on the device's user storage, never overwritten:
#      kindling/wfm-backup/splash.raw.gz.amazon (Amazon's file) and the
#      region image wfm-region-0x1c41000.img (read-only dd, bs=1024
#      skip=28932 count=3836; --no-region-backup skips it); both fetched to
#      the host ($WFM_HOST_BACKUP, md5 checked) BEFORE the FAT is changed
#   5. one remote script: re-check all of 1., attach a free loop read-write
#      at the offset (proved again), mount -t vfat, copy to
#      images/splash.raw.gz.kindling-tmp, md5, mv over splash.raw.gz, sync,
#      md5, umount, losetup -d; then attach + mount read-only again and
#      compare the md5. umount + losetup -d also on any failure or a
#      dropped session (trap); if the session drops, the device is asked
#      again what it has now
#
# Never: a raw write anywhere, Amazon's wfm_mount/wfm_umount/wfm_erase, or a
# fixed loop device. A missing or bad splash.raw.gz is not fatal: recovery-
# util draws its built-in Amazon logo and the boot goes on.
# Amazon rewrites this FAT on a language change and probably on a factory
# reset (and wfm_erase in factory/ship shutdowns): re-run this afterwards.
# Undo: scripts/uninstall-wfm-splash.sh. See docs/RECOVERY.md.
#
# Usage: scripts/install-wfm-splash.sh [--check-only] [--dry-run] [--force]
#            [--png FILE | --render] [--no-region-backup] [--ip ADDR]
#   --check-only  read-only: validate the source, report the device's state, change
#                 nothing (on the flash; a missing /dev/loop/N node is made on
#                 the tmpfs /dev and removed again)
#   --png FILE    convert this 758x1024 8-bit grayscale PNG
#   --render      render our splash on the host (gcc + src/kindling-splash)
#   --force       first install over a splash.raw.gz that is not Amazon's known one
# Env:   KINDLE_IP (default 192.168.15.244), KINDLE_USER, SSH_OPTS, DRY_RUN=1,
#        WFM_HOST_BACKUP (default ~/kindling-backup/wfm)

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/.." && pwd)"
# shellcheck source=scripts/lib/remote.sh
. "$HERE/lib/remote.sh"
# shellcheck source=scripts/lib/early-boot.sh
. "$HERE/lib/early-boot.sh"
# shellcheck source=scripts/lib/boot-splash.sh
. "$HERE/lib/boot-splash.sh"
# shellcheck source=scripts/lib/wfm-splash.sh
. "$HERE/lib/wfm-splash.sh"

CONV="$ROOT/tools/wfm-splash/wfm-splash.py"
PNG=""
RENDER=0
FORCE=0
CHECK_ONLY=0
REGION=1

usage() { sed -n '2,61p' "$0" | sed 's/^# \{0,1\}//'; exit "${1:-0}"; }

while [ $# -gt 0 ]; do
    case "$1" in
        --check-only) CHECK_ONLY=1 ;;
        --dry-run) DRY_RUN=1 ;;
        --force)   FORCE=1 ;;
        --png)     [ $# -ge 2 ] || usage 1; PNG="$2"; shift ;;
        --render)  RENDER=1 ;;
        --no-region-backup) REGION=0 ;;
        --ip)      [ $# -ge 2 ] || usage 1; KINDLE_IP="$2"; shift ;;
        -h|--help) usage 0 ;;
        *)         warn "unknown argument: $1"; usage 1 ;;
    esac
    shift
done
[ -z "$PNG" ] || [ "$RENDER" = 0 ] || die "--png and --render exclude each other"
command -v python3 >/dev/null 2>&1 || die "python3 is needed on the host (tools/wfm-splash/wfm-splash.py)"

WORK="$(mktemp -d "${TMPDIR:-/tmp}/kindling-wfm-splash.XXXXXX")" || die "mktemp failed"
trap 'rm -rf "$WORK"' EXIT

# ---- 1. device facts (read-only) -------------------------------------------------
say "target $(target)"
FACTS="$(wfm_capture "$(wfm_facts_script)" "$(wfm_dry_facts)" "$WFM_LABEL_FACTS")" ||
    die "cannot reach $(target) (WiFi/USBNetwork up? see docs/INSTALL.md)"
wfm_show "$(printf '%s\n' "$FACTS" | grep -E '^(INFO|ERR) ')"
say "device: $(fact via) root$([ "$(fact via)" = chroot ] && echo ' (Code Kindling, chroot /proc/1/root)'), kernel $(fact kernel), free loop $(fact freeloop) ($(fact loopnode)); loops:$(fact loops)"
wfm_check_facts
CUR="$(fact cur)"; BAK="$(fact bak)"; KDIR="$(fact kdir)"

# ---- 2. the source PNG -> splash.raw.gz, on the host -------------------------------
SRC_PNG="$WORK/splash.png"
if [ -n "$PNG" ]; then
    say "source: $PNG"
    cp "$PNG" "$SRC_PNG" 2>/dev/null || die "cannot read $PNG"
elif [ "$RENDER" = 1 ]; then
    command -v gcc >/dev/null 2>&1 && command -v make >/dev/null 2>&1 || die "--render needs gcc and make on the host"
    KREL="$(fact kernel)"; [ -n "$KREL" ] || KREL=3.0.35-lab126
    say "source: rendered on the host (src/kindling-splash, kernel label $KREL)"
    mkdir -p "$WORK/src" && cp -r "$ROOT/src/kindling-splash" "$ROOT/src/libkindle-eink" "$WORK/src/" &&
        make -s -C "$WORK/src/kindling-splash" CC=gcc >"$WORK/build.log" 2>&1 ||
        die "building kindling-splash failed: $(tail -n 5 "$WORK/build.log")"
    env -u KINDLING_SPLASH_STEPS KINDLING_SPLASH_KERNEL="$KREL" KINDLING_RELEASE_FILE=/nonexistent \
        KINDLING_SPLASH_STATE="$WORK/none.state" "$WORK/src/kindling-splash/kindling-splash" -o "$SRC_PNG" ||
        die "kindling-splash -o failed"
elif [ "$DRY_RUN" = 1 ]; then
    say "source: $(target):$KDIR/splash.png"
    printf '[dry-run] ssh %s cat %s > (host temp file); then converted with %s\n' \
        "$(target)" "$(squote "$REMOTE_ROOT$(wfm_pfx)$KDIR/splash.png")" "$CONV"
    : >"$SRC_PNG"
else
    say "source: $(target):$KDIR/splash.png"
    [ "$(fact devsplash)" != none ] ||
        die "no $KDIR/splash.png on the device (has Code Kindling booted since kindling-early-splash?). Pass --png FILE or --render"
    remote_exec "cat $(squote "$REMOTE_ROOT$(wfm_pfx)$KDIR/splash.png")" >"$SRC_PNG" ||
        die "could not read $KDIR/splash.png from $(target); pass --png FILE or --render"
fi
RAW="$WORK/splash.raw.gz"
if [ -s "$SRC_PNG" ]; then
    WHY="$(png_check "$SRC_PNG")" || die "$WHY; refusing (expected an 8-bit grayscale 758x1024 PNG like kindling-splash -o writes)"
    PMD5="$(md5sum <"$SRC_PNG" | cut -d' ' -f1)"
    [ "$PMD5" != "$AMAZON_SPLASH_MD5" ] || die "that PNG is the Amazon splash itself; refusing (to undo: scripts/uninstall-wfm-splash.sh)"
    python3 "$CONV" to-raw "$SRC_PNG" "$RAW" >"$WORK/conv.log" 2>&1 || die "conversion failed: $(cat "$WORK/conv.log")"
    CHK="$(python3 "$CONV" check "$RAW" 2>&1)" || die "the converted file does not check: $CHK"
    WANT="$(md5sum <"$RAW" | cut -d' ' -f1)"
    case "$CHK" in "ok $WANT "*) ;; *) die "converter check disagrees: $CHK" ;; esac
    BYTES="$(wc -c <"$RAW" | tr -d ' ')"
    P1="$(fact p1splash)"
    if [ "$P1" != "$PMD5" ] && [ "$DRY_RUN" != 1 ]; then
        if [ "$P1" = "$AMAZON_SPLASH_MD5" ]; then
            warn "p1's splash.png is still Amazon's: the second logo (~10.5 s) stays Amazon's until scripts/install-boot-splash.sh"
        else
            warn "p1's splash.png (md5 $P1) is not this PNG ($PMD5): the ~10.5 s splash will differ from this one (re-run scripts/install-boot-splash.sh with the same source)"
        fi
    fi
else
    WANT=0123456789abcdef0123456789abcdef
    BYTES=8000
fi
say "splash.raw.gz md5 $WANT ($BYTES bytes, $WFM_RAW_SIZE decompressed)"
[ "$WANT" != "$AMAZON_WFM_SPLASH_MD5" ] || die "that is Amazon's splash.raw.gz itself; nothing to install"

# ---- the plan --------------------------------------------------------------------
if [ "$BAK" = none ]; then
    [ "$CUR" != "$WANT" ] ||
        die "the FAT's $WFM_REL already is ours, but there is no $WFM_BACKUP_SUB/$WFM_BACKUP_FILE on the device. Refusing: a backup made now would not be Amazon's. Restore Amazon's file first (scripts/uninstall-wfm-splash.sh --from FILE, docs/RECOVERY.md)."
    if [ "$CUR" != "$AMAZON_WFM_SPLASH_MD5" ]; then
        [ "$FORCE" = 1 ] ||
            die "the FAT's $WFM_REL (md5 $CUR) is not Amazon's known file of FW 5.12.2.2 ($AMAZON_WFM_SPLASH_MD5): other firmware, a language set up since, or already modified. With --force it is backed up as it is."
        warn "--force: backing up $WFM_REL with md5 $CUR as the 'Amazon' one"
    fi
    BACKUP_STATE="none yet: the current file (md5 $CUR) becomes $KDIR/$WFM_BACKUP_SUB/$WFM_BACKUP_FILE"
else
    [ "$BAK" != "$WANT" ] ||
        die "$KDIR/$WFM_BACKUP_SUB/$WFM_BACKUP_FILE holds our splash, not Amazon's (md5 $BAK); refusing. See docs/RECOVERY.md."
    [ "$BAK" = "$AMAZON_WFM_SPLASH_MD5" ] ||
        warn "$WFM_BACKUP_FILE on the device (md5 $BAK) is not Amazon's known file; it is kept as it is"
    BACKUP_STATE="present (md5 $BAK), kept"
fi
REGION_TODO=0
if [ "$REGION" = 1 ]; then
    case "$(fact region)" in
        none) REGION_TODO=1; REGION_STATE="none yet: read-only dd of the region ($WFM_SIZE bytes)" ;;
        "$WFM_SIZE") REGION_STATE="present, kept" ;;
        *) warn "$WFM_REGION_FILE on the device has $(fact region) bytes, not $WFM_SIZE; kept, not fetched"; REGION_STATE="present but odd, kept" ;;
    esac
else
    REGION_STATE="skipped (--no-region-backup)"
fi

HOST_BAK="$WFM_HOST_BACKUP/$WFM_BACKUP_FILE"
HOST_REG="$WFM_HOST_BACKUP/$WFM_REGION_FILE"
host_fetch_backups() {
    [ "$(fact bak)" = none ] || wfm_fetch "$KDIR/$WFM_BACKUP_SUB/$WFM_BACKUP_FILE" "$(fact bak)" "$HOST_BAK" ||
        die "could not fetch the backup $WFM_BACKUP_FILE to $HOST_BAK; nothing changed in the FAT"
    if [ "$REGION" = 1 ] && [ "$(fact region)" = "$WFM_SIZE" ]; then
        _rm="$(remote_capture "md5sum <$(squote "$REMOTE_ROOT$(wfm_pfx)$KDIR/$WFM_BACKUP_SUB/$WFM_REGION_FILE") | cut -d' ' -f1" 0123456789abcdef0123456789abcdef)"
        case "$_rm" in *[!0-9a-f]*|'') die "could not read the md5 of the region backup" ;; esac
        wfm_fetch "$KDIR/$WFM_BACKUP_SUB/$WFM_REGION_FILE" "$_rm" "$HOST_REG" ||
            die "could not fetch the region backup to $HOST_REG; nothing changed in the FAT"
    fi
}

if [ "$CUR" = "$WANT" ]; then
    say "already installed: the FAT's $WFM_REL is this splash (md5 $WANT); backup $BACKUP_STATE"
    [ "$CHECK_ONLY" = 1 ] || host_fetch_backups
    exit 0
fi

NEED=$(( (BYTES + 1023) / 1024 + 64 ))
[ "$BAK" = none ] && NEED=$((NEED + 64))
[ "$REGION_TODO" = 1 ] && NEED=$((NEED + WFM_SIZE / 1024))
UFREE="$(fact ufree)"
case "$UFREE" in
    ''|*[!0-9]*) warn "could not read free space on the user storage; continuing" ;;
    *) [ "$UFREE" -ge "$NEED" ] || die "only ${UFREE} KiB free on the user storage, need ${NEED}; refusing" ;;
esac
FFREE="$(fact ffree)"
case "$FFREE" in
    ''|*[!0-9]*) warn "could not read free space in the FAT; continuing" ;;
    *) [ "$FFREE" -ge $(( (BYTES + 1023) / 1024 + 16 )) ] || die "only ${FFREE} KiB free in the FAT; refusing" ;;
esac

say "plan:
   $WFM_REL in the FAT: md5 $CUR -> $WANT
   backup of Amazon's file: $BACKUP_STATE
   region backup: $REGION_STATE
   host copies: $WFM_HOST_BACKUP"
if [ "$CHECK_ONLY" = 1 ]; then
    say "check only: would install (FAT ${FFREE:-?} KiB free, user storage ${UFREE:-?} KiB free). Nothing changed."
    exit 0
fi

# ---- 3. upload to the stock tmpfs (/var/tmp), verify ------------------------------
UP="$REMOTE_ROOT$(wfm_pfx)$WFM_UPLOAD_REL"
rm_upload() { remote "rm -f $(squote "$UP")" >/dev/null 2>&1; }
say "uploading to $WFM_UPLOAD_REL"
push "$RAW" "$UP" || { rm_upload; die "upload failed"; }
GOT="$(remote_capture "md5sum <$(squote "$UP") | cut -d' ' -f1" "$WANT")"
if [ "$GOT" != "$WANT" ]; then
    rm_upload
    die "checksum mismatch after upload (device '$GOT', local $WANT); nothing changed"
fi

# ---- 4. backups: device user storage, then the host ------------------------------------
if [ "$BAK" = none ] || [ "$REGION_TODO" = 1 ]; then
    say "backing up on the device ($KDIR/$WFM_BACKUP_SUB)"
    OUT="$(wfm_capture "$(wfm_backup_script "$CUR" "$REGION_TODO")" "OK backups" "$WFM_LABEL_BACKUP")"
    RC=$?
    wfm_show "$OUT"
    case "$OUT" in
        *"OK backups"*) ;;
        *) rm_upload; die "the backup step failed (ssh rc $RC; see the device lines above); the FAT is unchanged" ;;
    esac
    FACTS="$(wfm_capture "$(wfm_facts_script)" "$(wfm_dry_facts | sed "s/^bak=none/bak=$CUR/; s/^region=none/region=$WFM_SIZE/")" "$WFM_LABEL_FACTS")" ||
        { rm_upload; die "cannot reach $(target) after the backup"; }
    [ "$(fact bak)" = "$CUR" ] || { rm_upload; die "the device backup is not there or differs (md5 $(fact bak)); the FAT is unchanged"; }
fi
host_fetch_backups

# ---- 5. write ---------------------------------------------------------------------------
say "writing $WFM_REL in the waveform FAT (free loop at byte $WFM_OFFSET, mount -t vfat)"
OUT="$(wfm_capture "$(wfm_write_script "\$R$WFM_UPLOAD_REL" "$WANT" "$CUR")" "OK written $WANT" "$WFM_LABEL_WRITE")"
RC=$?
wfm_show "$OUT"
case "$OUT" in
    *"OK written $WANT"*)
        [ "$RC" = 0 ] || warn "the device reported OK but exited $RC"
        rm_upload ;;
    *)
        warn "no confirmation from the device (ssh rc $RC); checking what is in the FAT now"
        wfm_requery "the write was interrupted" "scripts/install-wfm-splash.sh"
        rm_upload
        case "$(fact cur)" in
            "$WANT") say "the FAT has our splash.raw.gz; the confirmation was lost (session dropped?)" ;;
            "$CUR")  die "not installed: the FAT's $WFM_REL is unchanged (see the device lines above); loop released" ;;
            *)       wfm_unknown_state "the FAT's $WFM_REL has md5 $(fact cur), neither the old ($CUR) nor ours ($WANT)" "scripts/install-wfm-splash.sh" ;;
        esac
        ;;
esac

cat <<EOF

Installed our splash as $WFM_REL in the waveform FAT (md5 $WANT).
Amazon's is kept on the device as $KDIR/$WFM_BACKUP_SUB/$WFM_BACKUP_FILE
and on this host in $WFM_HOST_BACKUP.
Next boot: recovery-util draws it at ~4.4 s.

Amazon rewrites this file on a language change or factory reset: re-run
this script afterwards. Undo: scripts/uninstall-wfm-splash.sh.
Recovery: docs/RECOVERY.md.
EOF
exit 0
