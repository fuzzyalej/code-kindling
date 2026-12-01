# shellcheck shell=sh
# Shared bits of scripts/install-boot-splash.sh and scripts/uninstall-boot-splash.sh
# (the boot splash swap: our ASCII splash as the stock display job's
# /opt/amazon/low_level_screens/splash.png). Source after scripts/lib/remote.sh
# and scripts/lib/early-boot.sh (early_prelude, early_guard: same test hooks,
# REMOTE_ROOT / REMOTE_MOUNTS).

# Everything below is resolved on the device (inside the remote shell).
SPLASH_DIR_REL=/opt/amazon/low_level_screens
REMOTE_SPLASH='$R/opt/amazon/low_level_screens/splash.png'
REMOTE_SPLASH_BAK='$R/opt/amazon/low_level_screens/splash.png.amazon'
REMOTE_SPLASH_TMP='$R/opt/amazon/low_level_screens/splash.png.kindling-tmp'
REMOTE_SPLASH_BAK_TMP='$R/opt/amazon/low_level_screens/splash.png.amazon-tmp'
REMOTE_SPLASH_UPLOAD='$R/tmp/kindling-boot-splash.upload'   # stock /tmp is tmpfs
# The localized screens the stock f_display prefers over low_level_screens.
REMOTE_LOCALIZED='$R/var/local/eink/images/splash'
# early_guard's device-side log of the last p1-changing script.
REMOTE_OUT='$R/tmp/kindling-boot-splash.remote.out'
# Our splash on the device (written by kindling-early-splash in Code Kindling).
DEVICE_SPLASH_REL=/mnt/us/kindling/splash.png

# md5 of the Amazon splash.png of FW 5.12.2.2 (p1 backup of 2026-11-29,
# 24895 bytes, 758x1024 8-bit gray). A first install backs up only this file
# (anything else needs --force); uninstall warns if the backup differs.
# Test hook: AMAZON_SPLASH_MD5 in the environment (the tests' fake splash).
AMAZON_SPLASH_MD5="${AMAZON_SPLASH_MD5:-a0208c778d6720d4c3729d54187fd59e}"

# png_check FILE: 0 if FILE is a complete 758x1024 8-bit grayscale PNG (the
# format of the stock splash.png and of kindling-splash -o). Prints the reason
# otherwise. Checks the signature, IHDR (size, depth, colour type, no
# interlace) and that it ends with an IEND chunk (not truncated).
PNG_HEAD=' 137 80 78 71 13 10 26 10 0 0 0 13 73 72 68 82 0 0 2 246 0 0 4 0 8 0 0 0 0 '
PNG_TAIL=' 0 0 0 0 73 69 78 68 174 66 96 130 '
PNG_MAX=4194304
png_check() {
    [ -f "$1" ] || { echo "not found: $1"; return 1; }
    _sz="$(wc -c <"$1" | tr -d ' ')"
    [ "$_sz" -ge 41 ] || { echo "too small to be a PNG ($_sz bytes): $1"; return 1; }
    [ "$_sz" -le "$PNG_MAX" ] || { echo "too large for a splash ($_sz bytes): $1"; return 1; }
    _h=" $(od -An -tu1 -N29 "$1" | tr -s ' \n' '  ' | sed 's/^ *//; s/ *$//') "
    case "$_h" in
        " 137 80 78 71 13 10 26 10 "*) ;;
        *) echo "not a PNG (bad signature): $1"; return 1 ;;
    esac
    case "$_h" in
        *" 73 72 68 82 0 0 2 246 0 0 4 0 "*) ;;
        *" 73 72 68 82 "*) echo "not 758x1024: $1"; return 1 ;;
        *) echo "no IHDR chunk first: $1"; return 1 ;;
    esac
    [ "$_h" = "$PNG_HEAD" ] || { echo "not an 8-bit grayscale, non-interlaced PNG: $1"; return 1; }
    _t=" $(tail -c 12 "$1" | od -An -tu1 | tr -s ' \n' '  ' | sed 's/^ *//; s/ *$//') "
    [ "$_t" = "$PNG_TAIL" ] || { echo "truncated PNG (no IEND at the end): $1"; return 1; }
    return 0
}

# Remote script: read-only facts, one key=value per line.
splash_facts_script() {
    early_prelude
    cat <<EOF
[ -f "\$R/etc/upstart/system_setup.conf" ] && echo stock=1 || echo stock=0
s="\$(status ota-update 2>/dev/null)"; case "\$s" in ''|*stop/waiting*) echo ota=0 ;; *) echo ota=1 ;; esac
if root_ro; then echo root=ro; elif root_rw; then echo root=rw; else echo root=unknown; fi
[ -d "\$R$SPLASH_DIR_REL" ] && echo dir=1 || echo dir=0
if [ -f "$REMOTE_SPLASH" ]; then echo "cur=\$(md5 "$REMOTE_SPLASH")"; else echo cur=none; fi
if [ -f "$REMOTE_SPLASH_BAK" ]; then echo "bak=\$(md5 "$REMOTE_SPLASH_BAK")"; else echo bak=none; fi
if [ -e "$REMOTE_SPLASH_TMP" ] || [ -e "$REMOTE_SPLASH_BAK_TMP" ]; then echo tmp=1; else echo tmp=0; fi
l=""; for x in raw raw.gz png; do [ -e "$REMOTE_LOCALIZED.\$x" ] && l="\$l splash.\$x"; done
# stock: splash.png is a symlink to $SPLASH_DIR_REL/splash.png, not an override
if [ -L "$REMOTE_LOCALIZED.png" ]; then
    t="\$(readlink "$REMOTE_LOCALIZED.png" 2>/dev/null)"
    f="\$(readlink -f "$REMOTE_LOCALIZED.png" 2>/dev/null)"
    if [ "\$t" = "$SPLASH_DIR_REL/splash.png" ] || [ "\$t" = "$REMOTE_SPLASH" ] ||
       { [ -n "\$f" ] && [ "\$f" = "\$(readlink -f "$REMOTE_SPLASH" 2>/dev/null)" ]; }; then
        l="\$(echo "\$l" | sed 's/ splash\.png\$//')"
    fi
fi
echo "localized=\${l# }"
df -k "\$R$SPLASH_DIR_REL" 2>/dev/null | tail -n 1 | awk '{ print "free=" \$4 }'
EOF
}

# Host: advice whenever the device's state could not be confirmed.
splash_unknown_state() {
    cat >&2 <<EOF
ERROR: $1
       The state of p1 is UNKNOWN. When $(target) is reachable again:
         * re-run $2 (it is idempotent), or check by hand:
           md5sum $SPLASH_DIR_REL/splash.png*
           (the Amazon splash of FW 5.12.2.2 is $AMAZON_SPLASH_MD5);
         * / may still be read-write: run 'mntroot ro' on the device (or a
           clean 'reboot'), and do NOT hold the power button (hard reset)
           while / is read-write.
       The device-side log of the last attempt: /tmp/kindling-boot-splash.remote.out
EOF
    exit 1
}

# Host: re-query the device after an interrupted p1 change. Sets FACTS (so
# fact KEY reads the new state) and reports whether / is read-only again.
splash_requery() {
    FACTS="$(remote_capture "$(splash_facts_script)
[ -f \"$REMOTE_OUT\" ] && sed 's/^/log=/' \"$REMOTE_OUT\"
exit 0" "root=ro")" || splash_unknown_state "$1, and the device does not answer any more" "$2"
    _log="$(printf '%s\n' "$FACTS" | sed -n 's/^log=//p')"
    [ -n "$_log" ] && printf '%s\n' "$_log" | sed 's/^/   device log: /'
    case "$(fact root)" in
        ro) say "/ is read-only on the device" ;;
        *)  warn "/ is NOT read-only on the device: run 'mntroot ro' there (or a clean 'reboot'); do not hold the power button until it is read-only" ;;
    esac
}

# Host: warn if / is not read-only after a change.
splash_check_ro() {
    _st="$(remote_capture "$(early_root_state_script)" ro)"
    [ "$_st" = ro ] ||
        warn "/ is '$_st' on the device, not read-only! Run 'mntroot ro' there (or a clean 'reboot'); do not hold the power button until it is read-only."
}
