# shellcheck shell=sh
# Shared bits of scripts/install-p1-screens.sh and scripts/uninstall-p1-screens.sh
# (the low level screens swap: our versions of the stock p1's
# /opt/amazon/low_level_screens/{critbatt,reboot,repair,update_*}.png, the
# sibling of the boot splash swap). Source after scripts/lib/remote.sh,
# scripts/lib/early-boot.sh (early_prelude, early_guard, fact; test hooks
# REMOTE_ROOT / REMOTE_MOUNTS) and scripts/lib/boot-splash.sh (png_check,
# splash_check_ro).

# The screens swapped, in this order. splash.png is the boot splash swap's
# (scripts/install-boot-splash.sh); splash_bar.png is left alone on purpose:
# nothing in FW 5.12.2.2 draws it (docs/EARLY-BOOT.md, "Branding").
SCREENS="critbatt reboot repair update_initial update_success update_failure"

# Everything below is resolved on the device (inside the remote shell).
SCREENS_DIR_REL=/opt/amazon/low_level_screens
REMOTE_SCREENS_DIR='$R/opt/amazon/low_level_screens'
REMOTE_SCREENS_LOC='$R/var/local/eink/images'          # f_display's "localized" screens
REMOTE_SCREENS_UPLOAD='$R/tmp/kindling-p1-screens'      # + .NAME.upload; stock /tmp is tmpfs
# early_guard's device-side log of the last p1-changing script.
REMOTE_OUT='$R/tmp/kindling-p1-screens.remote.out'

# amazon_md5 NAME: md5 of the Amazon NAME.png of FW 5.12.2.2 (the p1 backup
# of 2026-11-29; the same values are in p1's /opt/factory/rootfs_md5_list).
# A first install backs up only these (anything else needs --force).
# Test hook: AMAZON_MD5_<NAME> in the environment.
amazon_md5() {
    eval "_m=\${AMAZON_MD5_$1:-}"
    [ -n "$_m" ] && { echo "$_m"; return; }
    case "$1" in
        critbatt)       echo f1ca46f45c10f54dc17296b12d3ad9c4 ;;
        reboot)         echo f84f204ae12a74203801c27166e9d7e2 ;;
        repair)         echo 8f43dda6f841c28917bd4ae81b5d5406 ;;
        update_initial) echo d6b3582335c6b27f14649da260454ba2 ;;
        update_success) echo 1bbfb83dce5bdb446afab2e14e4cf916 ;;
        update_failure) echo 1d49571d4c37e3152ef641363e70dd97 ;;
        *)              echo unknown ;;
    esac
}

# Remote script: read-only facts, one key=value per line; per screen NAME:
# cur_NAME / bak_NAME (md5 or none), tmp_NAME (a leftover temp file),
# loc_NAME (real localized overrides in /var/local/eink/images).
screens_facts_script() {
    early_prelude
    cat <<EOF
D="$REMOTE_SCREENS_DIR"
LOC="$REMOTE_SCREENS_LOC"
[ -f "\$R/etc/upstart/system_setup.conf" ] && echo stock=1 || echo stock=0
s="\$(status ota-update 2>/dev/null)"; case "\$s" in ''|*stop/waiting*) echo ota=0 ;; *) echo ota=1 ;; esac
if root_ro; then echo root=ro; elif root_rw; then echo root=rw; else echo root=unknown; fi
[ -d "\$D" ] && echo dir=1 || echo dir=0
[ -f "\$D/splash.png.amazon" ] && echo splash_bak=1 || echo splash_bak=0
for n in $SCREENS; do
    f="\$D/\$n.png"
    if [ -f "\$f" ]; then echo "cur_\$n=\$(md5 "\$f")"; else echo "cur_\$n=none"; fi
    if [ -f "\$f.amazon" ]; then echo "bak_\$n=\$(md5 "\$f.amazon")"; else echo "bak_\$n=none"; fi
    if [ -e "\$f.kindling-tmp" ] || [ -e "\$f.amazon-tmp" ]; then echo "tmp_\$n=1"; else echo "tmp_\$n=0"; fi
    l=""; for x in raw raw.gz png; do [ -e "\$LOC/\$n.\$x" ] && l="\$l \$n.\$x"; done
    # stock: critbatt.png there is a symlink to p1's file, not an override
    if [ -L "\$LOC/\$n.png" ]; then
        t="\$(readlink "\$LOC/\$n.png" 2>/dev/null)"
        r="\$(readlink -f "\$LOC/\$n.png" 2>/dev/null)"
        if [ "\$t" = "$SCREENS_DIR_REL/\$n.png" ] || [ "\$t" = "\$f" ] ||
           { [ -n "\$r" ] && [ "\$r" = "\$(readlink -f "\$f" 2>/dev/null)" ]; }; then
            l="\$(echo "\$l" | sed "s/ \$n\\.png\\\$//")"
        fi
    fi
    echo "loc_\$n=\${l# }"
done
df -k "\$D" 2>/dev/null | tail -n 1 | awk '{ print "free=" \$4 }'
EOF
}

# The facts a dry run pretends to see: the stock files, no backups.
screens_dry_facts() {
    printf 'stock=1\nota=0\nroot=ro\ndir=1\nsplash_bak=0\nfree=999999\n'
    for _n in $SCREENS; do
        printf 'cur_%s=%s\nbak_%s=none\ntmp_%s=0\nloc_%s=\n' "$_n" "$(amazon_md5 "$_n")" "$_n" "$_n" "$_n"
    done
}

# Host: advice whenever the device's state could not be confirmed.
screens_unknown_state() {
    cat >&2 <<EOF
ERROR: $1
       The state of p1 is UNKNOWN. When $(target) is reachable again:
         * re-run $2 (it is idempotent), or check by hand:
           md5sum $SCREENS_DIR_REL/*.png*
           (the Amazon files of FW 5.12.2.2: docs/RECOVERY.md);
         * / may still be read-write: run 'mntroot ro' on the device (or a
           clean 'reboot'), and do NOT hold the power button (hard reset)
           while / is read-write.
       The device-side log of the last attempt: /tmp/kindling-p1-screens.remote.out
EOF
    exit 1
}

# Host: re-query the device after an interrupted p1 change. Sets FACTS (so
# fact KEY reads the new state) and reports whether / is read-only again.
screens_requery() {
    FACTS="$(remote_capture "$(screens_facts_script)
[ -f \"$REMOTE_OUT\" ] && sed 's/^/log=/' \"$REMOTE_OUT\"
exit 0" "root=ro")" || screens_unknown_state "$1, and the device does not answer any more" "$2"
    _log="$(printf '%s\n' "$FACTS" | sed -n 's/^log=//p')"
    [ -n "$_log" ] && printf '%s\n' "$_log" | sed 's/^/   device log: /'
    case "$(fact root)" in
        ro) say "/ is read-only on the device" ;;
        *)  warn "/ is NOT read-only on the device: run 'mntroot ro' there (or a clean 'reboot'); do not hold the power button until it is read-only" ;;
    esac
}
