#!/bin/sh
# shellcheck shell=sh
#
# install-boot-splash.sh: show the Code Kindling splash from the first frame of a boot.
#
# The stock upstart `display` job draws /opt/amazon/low_level_screens/splash.png
# at ~10.5 s (f_display splash), before anything of ours can run. This puts our
# ASCII splash (8-bit grayscale 758x1024, the same format) in that file's place
# on the stock root (p1), so the boot shows it right away instead of the Amazon
# splash, and the early hook's redraw at ~13 s shows the same picture.
# Runs on the HOST, over ssh to the Kindle booted into STOCK with USBNetwork.
#
#   1. source: the device's /mnt/us/kindling/splash.png (written by Code
#      Kindling's kindling-early-splash), fetched to the host; or --png FILE.
#      It must be a complete 758x1024 8-bit grayscale PNG; md5 computed
#   2. device: it is stock, no OTA running, / is the read-only /dev/root,
#      splash.png is there and (first install) is the known Amazon splash,
#      enough free space; already installed (same md5) = done, no remount
#   3. upload to /tmp (tmpfs) and verify the md5 there
#   4. one remote shell: mntroot rw; if there is no splash.png.amazon yet,
#      copy the stock splash.png to it (tmp + md5 + rename; an existing backup
#      is NEVER overwritten); copy ours to a temp file next to splash.png,
#      check md5, mv into place (atomic, same fs), sync, check md5 again;
#      mntroot ro also on any failure or a dropped session (trap); if the
#      session drops, the device is asked again what it has now
#
# Code Kindling then draws the Amazon splash only from splash.png.amazon
# (emergency.sh, when early mode hands the boot back to stock). Re-run this
# after an image update changed kindling/splash.png (p1 keeps a copy).
# Undo: scripts/uninstall-boot-splash.sh (restores splash.png.amazon).
# Remove it before any Amazon OTA update. See docs/RECOVERY.md.
#
# Usage: scripts/install-boot-splash.sh [--check-only] [--dry-run] [--force] [--png FILE] [--ip ADDR]
#   --check-only  read-only: validate the PNG, report the device's state, change nothing
#   --png FILE    install this local PNG instead of the device's kindling/splash.png
#   --force       first install over a splash.png that is not the known Amazon
#                 one (other firmware), or with / already read-write
# Env:   KINDLE_IP (default 192.168.15.244), KINDLE_USER, SSH_OPTS, DRY_RUN=1

HERE="$(cd "$(dirname "$0")" && pwd)"
# shellcheck source=scripts/lib/remote.sh
. "$HERE/lib/remote.sh"
# shellcheck source=scripts/lib/early-boot.sh
. "$HERE/lib/early-boot.sh"
# shellcheck source=scripts/lib/boot-splash.sh
. "$HERE/lib/boot-splash.sh"

PNG=""
FORCE=0
CHECK_ONLY=0

usage() { sed -n '2,38p' "$0" | sed 's/^# \{0,1\}//'; exit "${1:-0}"; }

while [ $# -gt 0 ]; do
    case "$1" in
        --check-only) CHECK_ONLY=1 ;;
        --dry-run) DRY_RUN=1 ;;
        --force)   FORCE=1 ;;
        --png)     [ $# -ge 2 ] || usage 1; PNG="$2"; shift ;;
        --ip)      [ $# -ge 2 ] || usage 1; KINDLE_IP="$2"; shift ;;
        -h|--help) usage 0 ;;
        *)         warn "unknown argument: $1"; usage 1 ;;
    esac
    shift
done

WORK="$(mktemp -d "${TMPDIR:-/tmp}/kindling-boot-splash.XXXXXX")" || die "mktemp failed"
trap 'rm -rf "$WORK"' EXIT

# ---- 1. the source PNG, checked on the host -----------------------------------
if [ -n "$PNG" ]; then
    say "source: $PNG"
    WHY="$(png_check "$PNG")" || die "$WHY; refusing (expected an 8-bit grayscale 758x1024 PNG like kindling-splash -o writes)"
elif [ "$DRY_RUN" = 1 ]; then
    say "source: $(target):$DEVICE_SPLASH_REL"
    printf '[dry-run] ssh %s cat %s > (host temp file); then checked as an 8-bit grayscale 758x1024 PNG\n' \
        "$(target)" "$(squote "$REMOTE_ROOT$DEVICE_SPLASH_REL")"
    PNG="$WORK/splash.png"
    : >"$PNG"
else
    say "source: $(target):$DEVICE_SPLASH_REL"
    PNG="$WORK/splash.png"
    remote_exec "cat $(squote "$REMOTE_ROOT$DEVICE_SPLASH_REL")" >"$PNG" ||
        die "could not read $DEVICE_SPLASH_REL from $(target) (USBNetwork up? Has Code Kindling booted once since kindling-early-splash, i.e. does the file exist? Or pass --png FILE)"
    WHY="$(png_check "$PNG")" || die "the device's $DEVICE_SPLASH_REL is unusable: $WHY; refusing (boot Code Kindling once to re-render it, or pass --png FILE)"
fi
if [ "$DRY_RUN" = 1 ] && [ ! -s "$PNG" ]; then
    WANT="0123456789abcdef0123456789abcdef"
    KIB=800
else
    WANT="$(md5sum <"$PNG" | cut -d' ' -f1)"
    KIB=$(( ($(wc -c <"$PNG" | tr -d ' ') + 1023) / 1024 ))
fi
say "splash md5 $WANT (${KIB} KiB); target $(target)"
[ "$WANT" != "$AMAZON_SPLASH_MD5" ] || die "that PNG is the Amazon splash itself; nothing to install (to undo the swap: scripts/uninstall-boot-splash.sh)"

# ---- 2. device checks (read-only) ----------------------------------------------
FACTS="$(remote_capture "$(splash_facts_script)" "stock=1
ota=0
root=ro
dir=1
cur=$AMAZON_SPLASH_MD5
bak=none
tmp=0
localized=
free=999999")" || die "cannot reach $(target) (USBNetwork up? see docs/INSTALL.md)"

[ "$(fact stock)" = 1 ] ||
    die "$(target) is not running stock (no /etc/upstart/system_setup.conf). From Code Kindling: plug the USB cable in, reboot (stock boots), enable USBNetwork, retry."
[ "$(fact ota)" = 0 ] || die "an OTA update is running on the device; try again later"
[ "$(fact dir)" = 1 ] || die "no $SPLASH_DIR_REL on the device (unknown firmware); refusing"
CUR="$(fact cur)"; BAK="$(fact bak)"
[ "$CUR" != none ] || die "no $SPLASH_DIR_REL/splash.png on the device (unknown firmware, or an interrupted earlier run: see docs/RECOVERY.md); refusing"
[ "$(fact tmp)" = 1 ] && warn "a leftover splash.png temp file is on p1 (from an interrupted run); it is removed on the way"
LOCALIZED="$(fact localized)"
[ -z "$LOCALIZED" ] ||
    warn "/var/local/eink/images has $LOCALIZED: the stock display job draws that instead of $SPLASH_DIR_REL/splash.png, so this swap will not show at boot until it is gone"

if [ "$BAK" = none ]; then
    [ "$CUR" != "$WANT" ] ||
        die "p1's splash.png already is this splash, but there is no splash.png.amazon backup (someone copied it by hand?). Refusing: a backup made now would not be the Amazon splash. Restore the Amazon splash.png first (docs/RECOVERY.md)."
    if [ "$CUR" != "$AMAZON_SPLASH_MD5" ]; then
        [ "$FORCE" = 1 ] ||
            die "p1's splash.png (md5 $CUR) is not the known Amazon splash of FW 5.12.2.2 ($AMAZON_SPLASH_MD5): other firmware, or already modified. With --force it is backed up as splash.png.amazon as it is."
        warn "--force: backing up splash.png with md5 $CUR as the 'Amazon' splash"
    fi
    BACKUP_STATE="none yet: the current splash.png (md5 $CUR) becomes splash.png.amazon"
else
    [ "$BAK" != "$WANT" ] ||
        die "splash.png.amazon on p1 holds this very splash, not Amazon's (md5 $BAK); refusing. Restore the Amazon splash.png by hand (docs/RECOVERY.md)."
    [ "$BAK" = "$AMAZON_SPLASH_MD5" ] ||
        warn "splash.png.amazon (md5 $BAK) is not the known Amazon splash of FW 5.12.2.2; it is kept as it is"
    BACKUP_STATE="present (md5 $BAK), kept"
fi

case "$(fact root)" in
    ro) ;;
    rw) [ "$FORCE" = 1 ] || die "/ is mounted read-write right now (something else is changing p1?); refusing (--force to override)"
        warn "--force: / is already read-write; it will be read-only afterwards" ;;
    *)  die "cannot tell whether / is read-only (no '/dev/root / ext3' in $REMOTE_MOUNTS)" ;;
esac

if [ "$CUR" = "$WANT" ]; then
    say "already installed: p1's splash.png is this splash (md5 $WANT); backup $BACKUP_STATE"
    exit 0
fi

FREE="$(fact free)"
NEED=$((KIB + 64))
[ "$BAK" = none ] && NEED=$((NEED + KIB))
case "$FREE" in
    ''|*[!0-9]*) warn "could not read free space on p1; continuing" ;;
    *) [ "$FREE" -ge "$NEED" ] || die "only ${FREE} KiB free on p1, need ${NEED}; refusing" ;;
esac

if [ "$CHECK_ONLY" = 1 ]; then
    say "check only: would install (p1 splash.png md5 $CUR -> $WANT; backup $BACKUP_STATE; ${FREE:-?} KiB free). Nothing changed."
    exit 0
fi

# ---- 3. upload to tmpfs, verify -----------------------------------------------
UPLOAD="$REMOTE_ROOT/tmp/kindling-boot-splash.upload"
say "uploading to $UPLOAD"
push "$PNG" "$UPLOAD" || die "upload failed"
GOT="$(remote_capture "md5sum <$(squote "$UPLOAD") | cut -d' ' -f1" "$WANT")"
if [ "$GOT" != "$WANT" ]; then
    remote "rm -f $(squote "$UPLOAD")"
    die "checksum mismatch after upload (device '$GOT', local $WANT); nothing installed, p1 untouched"
fi

# ---- 4. install with / rw for as short as possible ------------------------------
say "installing $SPLASH_DIR_REL/splash.png (mntroot rw ... mntroot ro)"
INSTALL_OUT="$(remote_capture "$(early_prelude)
$(early_guard)
SRC=$REMOTE_SPLASH_UPLOAD
DST=$REMOTE_SPLASH
BAK=$REMOTE_SPLASH_BAK
TMP=$REMOTE_SPLASH_TMP
BTMP=$REMOTE_SPLASH_BAK_TMP
WANT=$WANT
CUR=$CUR
trap 'rm -f \"\$TMP\" \"\$BTMP\"; early_finish' EXIT
[ \"\$(md5 \"\$SRC\")\" = \"\$WANT\" ] || { echo 'ERR upload changed on the device'; exit 3; }
[ \"\$(md5 \"\$DST\")\" = \"\$CUR\" ] || { echo 'ERR splash.png changed since the check; re-run'; exit 3; }
RW=1
mntroot rw >/dev/null 2>&1
root_rw || { echo 'ERR could not remount / read-write'; exit 4; }
rm -f \"\$TMP\" \"\$BTMP\"
if [ ! -e \"\$BAK\" ]; then
    cp -p \"\$DST\" \"\$BTMP\" && sync || { echo 'ERR backup copy failed'; exit 5; }
    [ \"\$(md5 \"\$BTMP\")\" = \"\$CUR\" ] || { echo 'ERR checksum mismatch on the backup (tmp)'; exit 5; }
    [ ! -e \"\$BAK\" ] || { echo 'ERR splash.png.amazon appeared meanwhile; not touching it'; exit 5; }
    mv \"\$BTMP\" \"\$BAK\" && sync || { echo 'ERR rename of the backup failed'; exit 5; }
    [ \"\$(md5 \"\$BAK\")\" = \"\$CUR\" ] || { echo 'ERR checksum mismatch on splash.png.amazon'; exit 5; }
    echo \"INFO backed up the stock splash.png as splash.png.amazon (md5 \$CUR)\"
fi
cp \"\$SRC\" \"\$TMP\" && chmod 755 \"\$TMP\" && sync || { echo 'ERR copy to p1 failed'; exit 6; }
[ \"\$(md5 \"\$TMP\")\" = \"\$WANT\" ] || { echo 'ERR checksum mismatch on p1 (tmp)'; exit 6; }
mv -f \"\$TMP\" \"\$DST\" && sync || { echo 'ERR rename on p1 failed'; exit 7; }
if [ \"\$(md5 \"\$DST\")\" != \"\$WANT\" ]; then
    cp -p \"\$BAK\" \"\$TMP\" && sync && mv -f \"\$TMP\" \"\$DST\" && sync
    echo \"ERR checksum mismatch on p1; put splash.png.amazon back (splash.png md5 now \$(md5 \"\$DST\"))\"
    exit 7
fi
rm -f \"\$SRC\"
echo 'OK installed'
exit 0" "OK installed")"
INSTALL_RC=$?
printf '%s\n' "$INSTALL_OUT" | sed 's/^/   device: /'

case "$INSTALL_OUT" in
    *"OK installed"*)
        [ "$INSTALL_RC" = 0 ] || warn "install reported OK but exited $INSTALL_RC"
        splash_check_ro
        ;;
    *)
        # Failed, or the session dropped before the confirmation (M1): ask
        # the device what it has now instead of guessing.
        warn "no confirmation from the device (ssh rc $INSTALL_RC); checking what is on p1 now"
        splash_requery "the install was interrupted" "scripts/install-boot-splash.sh"
        remote "rm -f $(squote "$UPLOAD")" >/dev/null 2>&1
        [ "$(fact tmp)" = 1 ] && warn "a leftover splash.png temp file is on p1 (harmless; the next install or uninstall removes it)"
        case "$(fact cur)" in
            "$WANT")
                [ "$(fact bak)" != none ] ||
                    splash_unknown_state "p1 has our splash.png but no splash.png.amazon" "scripts/install-boot-splash.sh"
                say "the splash is complete on p1; the confirmation was lost (session dropped?)" ;;
            "$CUR")
                die "not installed: p1's splash.png is unchanged (backup: $(fact bak); see the device lines above)" ;;
            *)  splash_unknown_state "p1's splash.png has md5 $(fact cur), neither the old ($CUR) nor ours ($WANT)" "scripts/install-boot-splash.sh" ;;
        esac
        ;;
esac

cat <<EOF

Installed our splash as $SPLASH_DIR_REL/splash.png (md5 $WANT);
the Amazon one is kept as splash.png.amazon.
Next boot: the stock display job draws it at ~10.5 s.

Undo: scripts/uninstall-boot-splash.sh. Remove it before any Amazon OTA
update. Recovery: docs/RECOVERY.md.
EOF
exit 0
