#!/bin/sh
# shellcheck shell=sh
#
# extract-modules.sh: copy the stock kernel modules (and WiFi firmware) off
# the Kindle into the Buildroot board dir.
#
# Output layout (post-build.sh copies stock-modules/* into $TARGET_DIR/lib/modules/):
#   board/kindle/pw2/stock-modules/<kver>/...         (= device /lib/modules/<kver>)
#   board/kindle/pw2/stock-firmware/lib/firmware/...  (= device /lib/firmware)
#   board/kindle/pw2/stock-firmware/opt/ar6k/...      (Atheros blobs, if the device has them)
# The firmware tree is laid out to be overlaid onto the rootfs as-is.
#
# Modes:
#   (default)          stream over ssh; no temp files on the Kindle:
#                        ssh kindle 'tar -C /lib/modules -cf - <kver>' | tar -xf - -C stock-modules
#   --from-image IMG   extract from a p1 image (e.g. stock-backup.img) with debugfs rdump
#   --verify-only      only check an existing tree and print the report
#
# Options: --dest DIR (stock-modules dir), --fw-dest DIR, --no-firmware,
#          --kver VER (default: device `uname -r`, or 3.0.35-lab126),
#          --dry-run, --ip ADDR
# Env:     KINDLE_IP (default 192.168.15.244), KINDLE_USER, SSH_OPTS, DRY_RUN=1
#
# Exit status: 0 if all required modules are present, 1 otherwise.

HERE="$(cd "$(dirname "$0")" && pwd)"
# shellcheck source=scripts/lib/remote.sh
. "$HERE/lib/remote.sh"

BOARD="$HERE/../board/kindle/pw2"
DEST="$BOARD/stock-modules"
FW_DEST=""
FIRMWARE=1
MODE=ssh
IMAGE=""
KVER="${KVER:-}"
DEFAULT_KVER=3.0.35-lab126
FW_DIRS="lib/firmware opt/ar6k"

usage() { sed -n '2,27p' "$0" | sed 's/^# \{0,1\}//'; exit "${1:-0}"; }

while [ $# -gt 0 ]; do
    case "$1" in
        --dry-run)     DRY_RUN=1 ;;
        --verify-only) MODE=verify ;;
        --from-image)  [ $# -ge 2 ] || usage 1; MODE=image; IMAGE="$2"; shift ;;
        --dest)        [ $# -ge 2 ] || usage 1; DEST="$2"; shift ;;
        --fw-dest)     [ $# -ge 2 ] || usage 1; FW_DEST="$2"; shift ;;
        --no-firmware) FIRMWARE=0 ;;
        --kver)        [ $# -ge 2 ] || usage 1; KVER="$2"; shift ;;
        --ip)          [ $# -ge 2 ] || usage 1; KINDLE_IP="$2"; shift ;;
        -h|--help)     usage 0 ;;
        *)             warn "unknown argument: $1"; usage 1 ;;
    esac
    shift
done
[ -n "$FW_DEST" ] || FW_DEST="$(dirname "$DEST")/stock-firmware"

run() {
    if [ "$DRY_RUN" = 1 ]; then printf '[dry-run] %s\n' "$*"; return 0; fi
    "$@"
}

# Unpack a tar stream from stdin into $1, via a staging dir, so a broken
# transfer never leaves a half-written tree.
untar_into() {
    _dst="$1"
    _stage="$_dst.partial.$$"
    rm -rf "$_stage" && mkdir -p "$_stage" || return 1
    if ! tar -xf - -C "$_stage"; then rm -rf "$_stage"; return 1; fi
    if [ -z "$(ls -A "$_stage" 2>/dev/null)" ]; then rm -rf "$_stage"; return 1; fi
    rm -rf "$_dst" && mv "$_stage" "$_dst"
}

# ---- extraction: ssh --------------------------------------------------------
extract_ssh() {
    if [ -z "$KVER" ]; then
        KVER="$(remote_capture 'uname -r' "$DEFAULT_KVER")"
        [ -n "$KVER" ] || die "cannot reach $(target) (uname -r failed)"
    fi
    say "Kernel version: $KVER"
    _cmd="tar -C /lib/modules -cf - $(squote "$KVER")"
    if [ "$DRY_RUN" = 1 ]; then
        printf '[dry-run] ssh %s %s | tar -xf - -C %s\n' "$(target)" "$_cmd" "$DEST"
    else
        say "Streaming /lib/modules/$KVER -> $DEST/$KVER"
        mkdir -p "$DEST" || die "cannot create $DEST"
        # shellcheck disable=SC2086
        ssh $SSH_BASE_OPTS ${SSH_OPTS:-} "$(target)" "$_cmd" | untar_into "$DEST/.incoming" \
            || die "module transfer failed"
        rm -rf "${DEST:?}/$KVER" && mv "$DEST/.incoming/$KVER" "$DEST/$KVER" && rm -rf "$DEST/.incoming" \
            || die "could not move modules into place"
    fi

    [ "$FIRMWARE" = 1 ] || return 0
    _fwcmd="cd / && L=''; for d in $FW_DIRS; do [ -d \$d ] && L=\"\$L \$d\"; done; [ -n \"\$L\" ] && tar -cf - \$L"
    if [ "$DRY_RUN" = 1 ]; then
        printf '[dry-run] ssh %s %s | tar -xf - -C %s\n' "$(target)" "$_fwcmd" "$FW_DEST"
        return 0
    fi
    say "Streaming firmware ($FW_DIRS) -> $FW_DEST"
    # shellcheck disable=SC2086
    if ! ssh $SSH_BASE_OPTS ${SSH_OPTS:-} "$(target)" "$_fwcmd" | untar_into "$FW_DEST"; then
        warn "no firmware pulled (WiFi will need it; check /lib/firmware on the device)"
    fi
}

# ---- extraction: p1 image via debugfs ---------------------------------------
extract_image() {
    [ -f "$IMAGE" ] || die "image not found: $IMAGE"
    command -v debugfs >/dev/null 2>&1 || die "debugfs not found (install e2fsprogs)"
    if [ -z "$KVER" ]; then
        KVER="$(debugfs -R 'ls -p /lib/modules' "$IMAGE" 2>/dev/null \
            | awk -F/ '$6 != "." && $6 != ".." && $6 != "" {print $6; exit}')"
        [ -n "$KVER" ] || KVER="$DEFAULT_KVER"
    fi
    say "Kernel version: $KVER (from $IMAGE)"
    run mkdir -p "$DEST" || die "cannot create $DEST"
    if [ "$DRY_RUN" = 0 ]; then rm -rf "${DEST:?}/$KVER"; fi
    run debugfs -R "rdump /lib/modules/$KVER $DEST" "$IMAGE" || die "debugfs rdump of modules failed"

    [ "$FIRMWARE" = 1 ] || return 0
    for _d in $FW_DIRS; do
        _parent="$FW_DEST/$(dirname "$_d")"
        run mkdir -p "$_parent" || continue
        if [ "$DRY_RUN" = 0 ] && ! debugfs -R "stat /$_d" "$IMAGE" >/dev/null 2>&1; then
            continue
        fi
        run debugfs -R "rdump /$_d $_parent" "$IMAGE" || warn "rdump /$_d failed"
    done
}

# ---- verification -----------------------------------------------------------
MISSING=0
check() {
    # check LABEL PATTERN... : any file matching any pattern under $DEST
    _label="$1"; shift
    _found=""
    for _p in "$@"; do
        _found="$(find "$DEST" -name "$_p" -type f 2>/dev/null | head -n 3)"
        [ -n "$_found" ] && break
    done
    if [ -n "$_found" ]; then
        printf '  [ok]      %-28s %s\n' "$_label" "$(echo "$_found" | sed "s|^$DEST/||" | tr '\n' ' ')"
    else
        printf '  [MISSING] %-28s (looked for: %s)\n' "$_label" "$*"
        MISSING=$((MISSING + 1))
    fi
}

verify() {
    echo
    echo "Stock module report for $DEST"
    if [ ! -d "$DEST" ]; then
        echo "  [MISSING] $DEST does not exist"
        return 1
    fi
    check "EPDC panel (mxc_epdc_eink)" mxc_epdc_eink.ko
    check "EPDC fb (mxc_epdc_fb)"      mxc_epdc_fb.ko
    check "touch (cyttsp4)"            'cyttsp4*.ko'
    check "USB net (g_ether)"          g_ether.ko
    check "WiFi driver"                'ath6kl*.ko' 'ar6000*.ko' 'ar6k*.ko' 'ath*.ko'
    check "modules.dep"                modules.dep
    _n="$(find "$DEST" -name '*.ko' -type f 2>/dev/null | wc -l)"
    echo "  total .ko files: $(echo "$_n" | tr -d ' ')"
    if [ -d "$FW_DEST" ]; then
        _f="$(find "$FW_DEST" -type f 2>/dev/null | wc -l | tr -d ' ')"
        echo "  firmware files in $FW_DEST: $_f"
    else
        echo "  firmware: none extracted ($FW_DEST); WiFi will probably need it"
    fi
    if [ "$MISSING" -gt 0 ]; then
        echo "RESULT: $MISSING required item(s) missing"
        return 1
    fi
    echo "RESULT: all required modules present"
    return 0
}

case "$MODE" in
    ssh)    extract_ssh ;;
    image)  extract_image ;;
    verify) ;;
esac

if [ "$DRY_RUN" = 1 ] && [ "$MODE" != verify ]; then
    say "dry-run: skipping verification"
    exit 0
fi
verify
exit $?
