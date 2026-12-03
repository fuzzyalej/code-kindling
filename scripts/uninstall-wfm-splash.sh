#!/bin/sh
# shellcheck shell=sh
#
# uninstall-wfm-splash.sh: put Amazon's first boot logo back in the waveform FAT.
#
# Undoes scripts/install-wfm-splash.sh: copies the backup of Amazon's
# images/splash.raw.gz back into the hidden FAT at raw eMMC byte 0x1C41000,
# the same way the installer wrote ours (all its checks first; a FREE loop
# at the offset, proved; mount -t vfat; tmp + md5 + mv + sync + md5; umount,
# losetup -d, also on failure or a dropped session; then read back
# read-only). The source is, in this order:
#   * --from FILE (on the host; e.g. the host copy ~/kindling-backup/wfm/
#     splash.raw.gz.amazon), uploaded md5-checked;
#   * the device's kindling/wfm-backup/splash.raw.gz.amazon;
#   * the host copy in $WFM_HOST_BACKUP, uploaded md5-checked.
# A source that is not Amazon's known file (md5 e36eb171...) needs --force.
# The backups are kept (on the device and on the host): they cost nothing
# and a later install reuses them. Idempotent: with Amazon's file in place
# it does nothing.
#
# Runs on the HOST, over ssh: from Code Kindling (the device side runs in
# the stock root through `chroot /proc/1/root`) or from stock USBNetwork.
# By hand, without this script: docs/RECOVERY.md (never with Amazon's
# wfm_mount). Even with no undo at all the Kindle boots normally; only the
# first picture differs.
#
# Usage: scripts/uninstall-wfm-splash.sh [--check-only] [--dry-run] [--force] [--from FILE] [--ip ADDR]
# Env:   KINDLE_IP (default 192.168.15.244), KINDLE_USER, SSH_OPTS, DRY_RUN=1,
#        WFM_HOST_BACKUP (default ~/kindling-backup/wfm)

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/.." && pwd)"
# shellcheck source=scripts/lib/remote.sh
. "$HERE/lib/remote.sh"
# shellcheck source=scripts/lib/early-boot.sh
. "$HERE/lib/early-boot.sh"
# shellcheck source=scripts/lib/wfm-splash.sh
. "$HERE/lib/wfm-splash.sh"

CONV="$ROOT/tools/wfm-splash/wfm-splash.py"
FROM=""
FORCE=0
CHECK_ONLY=0

usage() { sed -n '2,29p' "$0" | sed 's/^# \{0,1\}//'; exit "${1:-0}"; }

while [ $# -gt 0 ]; do
    case "$1" in
        --check-only) CHECK_ONLY=1 ;;
        --dry-run) DRY_RUN=1 ;;
        --force)   FORCE=1 ;;
        --from)    [ $# -ge 2 ] || usage 1; FROM="$2"; shift ;;
        --ip)      [ $# -ge 2 ] || usage 1; KINDLE_IP="$2"; shift ;;
        -h|--help) usage 0 ;;
        *)         warn "unknown argument: $1"; usage 1 ;;
    esac
    shift
done

md5f() { md5sum <"$1" | cut -d' ' -f1; }
# check_raw FILE: a valid splash.raw.gz (python3 when available)
check_raw() {
    command -v python3 >/dev/null 2>&1 || return 0
    python3 "$CONV" check "$1" >/dev/null 2>"$1.why" || { die "$1 is not a valid splash.raw.gz: $(cat "$1.why")"; }
    rm -f "$1.why"
}

# ---- device facts (read-only) ------------------------------------------------------
say "target $(target)"
# A dry run pretends ours is installed and the device backup is there.
DRYF="$(wfm_dry_facts | sed "s/^cur=.*/cur=0123456789abcdef0123456789abcdef/; s/^bak=none/bak=$AMAZON_WFM_SPLASH_MD5/")"
FACTS="$(wfm_capture "$(wfm_facts_script)" "$DRYF" "$WFM_LABEL_FACTS")" ||
    die "cannot reach $(target) (WiFi/USBNetwork up? see docs/INSTALL.md)"
wfm_show "$(printf '%s\n' "$FACTS" | grep -E '^(INFO|ERR) ')"
say "device: $(fact via) root, free loop $(fact freeloop) ($(fact loopnode)); loops:$(fact loops)"
wfm_check_facts missing-ok
CUR="$(fact cur)"; BAK="$(fact bak)"; KDIR="$(fact kdir)"

# ---- the source --------------------------------------------------------------------
SRC_DEV=""; SRC_HOST=""
if [ -n "$FROM" ]; then
    [ -f "$FROM" ] || die "not found: $FROM"
    SRC_HOST="$FROM"
elif [ "$BAK" != none ]; then
    SRC_DEV="\$K/$WFM_BACKUP_SUB/$WFM_BACKUP_FILE"
    WANT="$BAK"
elif [ -f "$WFM_HOST_BACKUP/$WFM_BACKUP_FILE" ]; then
    SRC_HOST="$WFM_HOST_BACKUP/$WFM_BACKUP_FILE"
fi
if [ -n "$SRC_HOST" ]; then
    check_raw "$SRC_HOST"
    WANT="$(md5f "$SRC_HOST")"
    say "source: $SRC_HOST (host, md5 $WANT)"
elif [ -n "$SRC_DEV" ]; then
    say "source: $KDIR/$WFM_BACKUP_SUB/$WFM_BACKUP_FILE (device, md5 $WANT)"
fi

if [ "$CUR" = "$AMAZON_WFM_SPLASH_MD5" ] || { [ -n "${WANT:-}" ] && [ "$CUR" = "$WANT" ]; }; then
    say "nothing to do: the FAT's $WFM_REL is the original (md5 $CUR); backups kept"
    exit 0
fi
[ -n "${WANT:-}" ] ||
    die "the FAT's $WFM_REL (md5 $CUR) is not Amazon's, and there is no backup: none on the device ($KDIR/$WFM_BACKUP_SUB/$WFM_BACKUP_FILE), none on this host ($WFM_HOST_BACKUP). Pass --from FILE (docs/RECOVERY.md)"
if [ "$WANT" != "$AMAZON_WFM_SPLASH_MD5" ]; then
    [ "$FORCE" = 1 ] ||
        die "the source (md5 $WANT) is not Amazon's known splash.raw.gz of FW 5.12.2.2 ($AMAZON_WFM_SPLASH_MD5); refusing without --force"
    warn "--force: restoring a splash.raw.gz with md5 $WANT"
fi
say "plan: $WFM_REL in the FAT: md5 $CUR -> $WANT; backups kept"
if [ "$CHECK_ONLY" = 1 ]; then
    say "check only: would restore. Nothing changed."
    exit 0
fi

# ---- upload (host source only) ------------------------------------------------------------
UP="$REMOTE_ROOT$(wfm_pfx)$WFM_UPLOAD_REL"
rm_upload() { [ -z "$SRC_HOST" ] || remote "rm -f $(squote "$UP")" >/dev/null 2>&1; }
if [ -n "$SRC_HOST" ]; then
    say "uploading to $WFM_UPLOAD_REL"
    push "$SRC_HOST" "$UP" || { rm_upload; die "upload failed"; }
    GOT="$(remote_capture "md5sum <$(squote "$UP") | cut -d' ' -f1" "$WANT")"
    [ "$GOT" = "$WANT" ] || { rm_upload; die "checksum mismatch after upload (device '$GOT', local $WANT); nothing changed"; }
    SRC_DEV="\$R$WFM_UPLOAD_REL"
fi

# ---- write --------------------------------------------------------------------------------
say "restoring $WFM_REL in the waveform FAT"
OUT="$(wfm_capture "$(wfm_write_script "$SRC_DEV" "$WANT" "$CUR")" "OK written $WANT" "$WFM_LABEL_WRITE")"
RC=$?
wfm_show "$OUT"
case "$OUT" in
    *"OK written $WANT"*) rm_upload ;;
    *)
        warn "no confirmation from the device (ssh rc $RC); checking what is in the FAT now"
        wfm_requery "the restore was interrupted" "scripts/uninstall-wfm-splash.sh"
        rm_upload
        case "$(fact cur)" in
            "$WANT") say "the FAT has the original back; the confirmation was lost (session dropped?)" ;;
            "$CUR")  die "not restored: the FAT's $WFM_REL is unchanged (see the device lines above); backups intact, re-run" ;;
            *)       wfm_unknown_state "the FAT's $WFM_REL has md5 $(fact cur), neither ours ($CUR) nor the original ($WANT)" "scripts/uninstall-wfm-splash.sh" ;;
        esac
        ;;
esac
say "Amazon's first boot logo is back (md5 $WANT); backups kept"
exit 0
