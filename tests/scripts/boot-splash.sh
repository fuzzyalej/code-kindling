#!/bin/sh
# shellcheck shell=sh
#
# Host tests for the boot splash swap:
#   * scripts/install-boot-splash.sh / uninstall-boot-splash.sh against a fake
#     device root (a fake p1 with /opt/amazon/low_level_screens) through the
#     stub ssh: install from the device's kindling/splash.png or --png,
#     idempotency, the one-time backup (never overwritten), bad PNGs, unknown
#     or modified stock splash, rw/ro handling, corrupted upload, dropped
#     sessions, --check-only, --dry-run; restore, idempotent uninstall, and
#     the backup kept whenever the restore is not verified;
#   * scripts/emergency.sh --early: a stock outcome redraws splash.png.amazon
#     in preference to the (swapped) splash.png; a localized splash.png that
#     is a symlink to p1's splash.png (as on stock) is no override.
# The Kindle is never touched.
#
# Usage: tests/scripts/boot-splash.sh     (TEST_SH=dash to pick the shell)

# shellcheck source=tests/scripts/harness.sh
. "$(cd "$(dirname "$0")" && pwd)/harness.sh"

INSTALL="$ROOT/scripts/install-boot-splash.sh"
UNINSTALL="$ROOT/scripts/uninstall-boot-splash.sh"

# make_png FILE BODY [W_HI W_LO H_HI H_LO DEPTH COLOR]: a PNG-shaped file
# (signature, IHDR, BODY, IEND) with the given size bytes (octal), enough for
# png_check. Default: 758x1024, 8-bit gray.
make_png() {
    # shellcheck disable=SC2059 # the size bytes are octal escapes in the format
    printf "\\211PNG\\r\\n\\032\\n\\000\\000\\000\\rIHDR\\000\\000\\${3:-002}\\${4:-366}\\000\\000\\${5:-004}\\${6:-000}\\${7:-010}\\${8:-000}\\000\\000\\000" >"$1"
    printf '%s' "$2" >>"$1"
    printf '\000\000\000\000IEND\256B`\202' >>"$1"
}
md5() { md5sum <"$1" | cut -d' ' -f1; }

dev_setup() {
    setup "$1"
    D="$SB/dev"
    L="$D/opt/amazon/low_level_screens"
    mkdir -p "$D/etc/upstart" "$D/tmp" "$D/mnt/us/kindling" "$D/var/local" "$L"
    echo 'start on battery_ready and loaded_touch' >"$D/etc/upstart/system_setup.conf"
    printf 'rootfs / rootfs rw 0 0\n/dev/root / ext3 ro,noatime,nodiratime 0 0\n' >"$D/mounts"
    make_png "$L/splash.png" "amazon logo"
    make_png "$L/reboot.png" "reboot screen"
    # "task" in the body: STUB_SSH_CORRUPT alters uploads with s/task/tusk/.
    make_png "$D/mnt/us/kindling/splash.png" "kindling ascii task v1"
    AMAZON="$(md5 "$L/splash.png")"; OURS="$(md5 "$D/mnt/us/kindling/splash.png")"
    AMAZON_SPLASH_MD5="$AMAZON"
    REMOTE_ROOT="$D"; REMOTE_MOUNTS="$D/mounts"; REMOTE_UPTIME=/proc/uptime
    export REMOTE_ROOT REMOTE_MOUNTS REMOTE_UPTIME AMAZON_SPLASH_MD5
    unset DRY_RUN
}
dev_teardown() { unset REMOTE_ROOT REMOTE_MOUNTS REMOTE_UPTIME AMAZON_SPLASH_MD5; teardown; }
run_host() {
    # shellcheck disable=SC2086
    PATH="$STUBS:$PATH" KINDLE_IP=10.9.9.9 $TEST_SH "$@" >"$SB/out" 2>&1
    RC=$?
}
assert_out()     { grep -q -- "$1" "$SB/out" && ok || bad "output lacks '$1': $(tail -n 3 "$SB/out")"; }
assert_rc_fail() { [ "$RC" != 0 ] && ok || bad "expected failure, got rc 0: $(tail -n 3 "$SB/out")"; }
assert_root_ro() { grep -q '^/dev/root / ext3 ro,' "$D/mounts" && ok || bad "device / not read-only: $(grep /dev/root "$D/mounts")"; }
assert_md5()     { [ "$(md5 "$1" 2>/dev/null)" = "$2" ] && ok || bad "$1 has md5 '$(md5 "$1" 2>/dev/null)', expected $2"; }
assert_files()   { [ "$(ls "$L" | tr '\n' ' ')" = "$1" ] && ok || bad "low_level_screens: '$(ls "$L" | tr '\n' ' ')', expected '$1'"; }
assert_stock_p1() {
    assert_md5 "$L/splash.png" "$AMAZON"
    assert_files "reboot.png splash.png "
    assert_root_ro
}
installed_state() {
    assert_md5 "$L/splash.png" "$1"
    assert_md5 "$L/splash.png.amazon" "$AMAZON"
    assert_files "reboot.png splash.png splash.png.amazon "
    assert_missing "$D/tmp/kindling-boot-splash.upload"
    assert_root_ro
}

# ===========================================================================
# install-boot-splash.sh
# ===========================================================================
t_install() {
    dev_setup "install: device splash -> backup made once, ours in place, / ro"
    run_host "$INSTALL"
    assert_rc0
    installed_state "$OURS"
    assert_order '^mntroot rw' '^mntroot ro'
    assert_out 'backed up the stock splash.png as splash.png.amazon'
    assert_out 'Installed our splash'
    # Again: identical, so no remount at all (idempotent).
    : >"$SB/stub.log"
    run_host "$INSTALL"
    assert_rc0
    assert_out 'already installed'
    assert_not_called '^mntroot'
    installed_state "$OURS"
    dev_teardown

    dev_setup "install: --png local file"
    make_png "$SB/local.png" "a local splash"
    run_host "$INSTALL" --png "$SB/local.png"
    assert_rc0
    installed_state "$(md5 "$SB/local.png")"
    dev_teardown

    dev_setup "install: a new splash version later -> replaced, the backup is never overwritten"
    run_host "$INSTALL"
    assert_rc0
    make_png "$D/mnt/us/kindling/splash.png" "kindling ascii v2"
    V2="$(md5 "$D/mnt/us/kindling/splash.png")"
    : >"$SB/stub.log"
    run_host "$INSTALL"
    assert_rc0
    installed_state "$V2"
    grep -q 'backed up' "$SB/out" && bad "backed up a second time" || ok
    dev_teardown

    dev_setup "install: an existing splash.png.amazon is kept byte for byte"
    make_png "$L/splash.png.amazon" "amazon logo"
    touch -d '2021-12-03 06:37' "$L/splash.png.amazon"
    stamp="$(ls -l --time-style=+%s "$L/splash.png.amazon")"
    run_host "$INSTALL"
    assert_rc0
    installed_state "$OURS"
    [ "$(ls -l --time-style=+%s "$L/splash.png.amazon")" = "$stamp" ] && ok || bad "splash.png.amazon was rewritten"
    dev_teardown

    dev_setup "install: --dry-run runs nothing"
    run_host "$INSTALL" --dry-run
    assert_rc0
    assert_not_called '^ssh'
    assert_not_called '^mntroot'
    assert_stock_p1
    assert_out 'mntroot rw'
    assert_out 'splash.png.amazon'
    assert_out 'splash.png.kindling-tmp'
    dev_teardown

    dev_setup "install: --dry-run --png prints the real md5"
    run_host "$INSTALL" --dry-run --png "$D/mnt/us/kindling/splash.png"
    assert_rc0
    assert_not_called '^ssh'
    assert_out "$OURS"
    dev_teardown

    dev_setup "install: --check-only reports, changes nothing"
    run_host "$INSTALL" --check-only
    assert_rc0
    assert_out 'would install'
    assert_not_called '^mntroot'
    assert_not_called '^ssh cat >'
    assert_stock_p1
    dev_teardown
}

t_install_bad_png() {
    for v in truncated size depth colour magic empty missing; do
        dev_setup "install: device splash.png $v -> refused, p1 untouched"
        P="$D/mnt/us/kindling/splash.png"
        case "$v" in
            truncated) make_png "$P" "a long enough body, cut off before IEND"; head -c 60 "$P" >"$P.x"; mv "$P.x" "$P" ;;
            size)      make_png "$P" "x" 002 366 003 377 ;;
            depth)     make_png "$P" "x" 002 366 004 000 001 000 ;;
            colour)    make_png "$P" "x" 002 366 004 000 010 002 ;;
            magic)     echo "<html>not a png</html> padding padding padding padding" >"$P" ;;
            empty)     : >"$P" ;;
            missing)   rm -f "$P" ;;
        esac
        run_host "$INSTALL"
        assert_rc_fail
        assert_not_called '^mntroot'
        assert_not_called '^ssh cat >'
        assert_stock_p1
        case "$v" in
            truncated) assert_out 'truncated' ;;
            size)      assert_out 'not 758x1024' ;;
            depth|colour) assert_out 'not an 8-bit grayscale' ;;
            magic)     assert_out 'not a PNG' ;;
        esac
        dev_teardown
    done

    dev_setup "install: --png of the wrong size -> refused before any ssh"
    make_png "$SB/big.png" "x" 004 000 006 000
    run_host "$INSTALL" --png "$SB/big.png"
    assert_rc_fail
    assert_not_called '^ssh'
    assert_out 'not 758x1024'
    dev_teardown

    dev_setup "install: --png missing -> refused"
    run_host "$INSTALL" --png "$SB/nope.png"
    assert_rc_fail
    assert_not_called '^ssh'
    dev_teardown

    dev_setup "install: --png is the Amazon splash itself -> refused"
    run_host "$INSTALL" --png "$L/splash.png"
    assert_rc_fail
    assert_out 'the Amazon splash itself'
    assert_not_called '^mntroot'
    dev_teardown
}

t_install_refusals() {
    dev_setup "install: not stock -> refused"
    rm -f "$D/etc/upstart/system_setup.conf"
    run_host "$INSTALL"
    assert_rc_fail
    assert_out 'not running stock'
    assert_not_called '^mntroot'
    dev_teardown

    dev_setup "install: unknown splash.png, no backup -> refused; --force backs it up"
    make_png "$L/splash.png" "some other firmware"
    OTHER="$(md5 "$L/splash.png")"
    run_host "$INSTALL"
    assert_rc_fail
    assert_out 'not the known Amazon splash'
    assert_not_called '^mntroot'
    assert_missing "$L/splash.png.amazon"
    run_host "$INSTALL" --force
    assert_rc0
    assert_md5 "$L/splash.png" "$OURS"
    assert_md5 "$L/splash.png.amazon" "$OTHER"
    dev_teardown

    dev_setup "install: ours already in place without a backup -> refused, even with --force"
    cp "$D/mnt/us/kindling/splash.png" "$L/splash.png"
    run_host "$INSTALL" --force
    assert_rc_fail
    assert_out 'no splash.png.amazon backup'
    assert_missing "$L/splash.png.amazon"
    assert_not_called '^mntroot'
    dev_teardown

    dev_setup "install: the backup holds our splash -> refused"
    cp "$D/mnt/us/kindling/splash.png" "$L/splash.png.amazon"
    run_host "$INSTALL"
    assert_rc_fail
    assert_md5 "$L/splash.png" "$AMAZON"
    assert_not_called '^mntroot'
    dev_teardown

    dev_setup "install: OTA running -> refused"
    STUB_OTA_RUNNING=1; export STUB_OTA_RUNNING
    run_host "$INSTALL"
    assert_rc_fail
    assert_not_called '^mntroot'
    assert_stock_p1
    dev_teardown

    dev_setup "install: / already read-write -> refused"
    sed -i 's#ext3 ro,#ext3 rw,#' "$D/mounts"
    run_host "$INSTALL"
    assert_rc_fail
    assert_not_called '^mntroot'
    dev_teardown

    dev_setup "install: mntroot rw fails -> nothing changed, still ro"
    STUB_MNTROOT_FAIL=rw; export STUB_MNTROOT_FAIL
    run_host "$INSTALL"
    assert_rc_fail
    assert_out 'could not remount'
    assert_stock_p1
    dev_teardown

    dev_setup "install: upload corrupted -> refused, p1 untouched"
    STUB_SSH_CORRUPT=1; export STUB_SSH_CORRUPT
    run_host "$INSTALL"
    assert_rc_fail
    assert_out 'checksum mismatch'
    assert_not_called '^mntroot'
    assert_missing "$D/tmp/kindling-boot-splash.upload"
    assert_stock_p1
    dev_teardown

    dev_setup "install: device unreachable -> error"
    STUB_SSH_DOWN=1; export STUB_SSH_DOWN
    run_host "$INSTALL"
    assert_rc_fail
    assert_stock_p1
    dev_teardown

    dev_setup "install: a localized /var/local splash -> warned, still installed"
    mkdir -p "$D/var/local/eink/images"; echo raw >"$D/var/local/eink/images/splash.raw.gz"
    run_host "$INSTALL"
    assert_rc0
    assert_out 'splash.raw.gz'
    installed_state "$OURS"
    dev_teardown

    dev_setup "install: a real localized splash.png -> warned, still installed"
    mkdir -p "$D/var/local/eink/images"; echo loc >"$D/var/local/eink/images/splash.png"
    run_host "$INSTALL"
    assert_rc0
    assert_out 'images has splash.png:'
    installed_state "$OURS"
    dev_teardown

    # The device's /var/local/eink/images/splash.png is a symlink to p1's
    # splash.png (docs/DEVICE-FACTS.md): not an override, no warning.
    for tgt in "$L/splash.png" ../../../../opt/amazon/low_level_screens/splash.png; do
        dev_setup "install: localized splash.png -> $tgt (stock symlink) -> no warning"
        mkdir -p "$D/var/local/eink/images"; ln -s "$tgt" "$D/var/local/eink/images/splash.png"
        run_host "$INSTALL"
        assert_rc0
        grep -q 'eink/images has' "$SB/out" && bad "false localized-splash warning: $(grep 'eink/images' "$SB/out")" || ok
        installed_state "$OURS"
        dev_teardown
    done

    dev_setup "install: stock splash.png symlink plus a real splash.raw -> warned about splash.raw only"
    mkdir -p "$D/var/local/eink/images"; echo raw >"$D/var/local/eink/images/splash.raw"
    ln -s "$L/splash.png" "$D/var/local/eink/images/splash.png"
    run_host "$INSTALL"
    assert_rc0
    assert_out 'images has splash.raw:'
    installed_state "$OURS"
    dev_teardown

    dev_setup "install: leftover temp files from an interrupted run -> cleaned up"
    echo half >"$L/splash.png.kindling-tmp"; echo half >"$L/splash.png.amazon-tmp"
    run_host "$INSTALL"
    assert_rc0
    assert_out 'leftover'
    installed_state "$OURS"
    dev_teardown
}

t_install_dropped() {
    dev_setup "install: ssh drops under the install script -> / back to ro, state re-checked"
    STUB_SSH_DROP='*OK installed*'; export STUB_SSH_DROP
    run_host "$INSTALL"
    assert_called '^ssh-dropped'
    assert_rc0
    assert_out 'confirmation was lost'
    installed_state "$OURS"
    dev_teardown

    dev_setup "install: session hangs up right after mntroot rw -> / back to ro, nothing changed"
    STUB_MNTROOT_HUP=rw; export STUB_MNTROOT_HUP
    run_host "$INSTALL"
    assert_called '^mntroot-hup'
    assert_rc_fail
    assert_out 'unchanged'
    assert_stock_p1
    dev_teardown
}

# ===========================================================================
# uninstall-boot-splash.sh
# ===========================================================================
t_uninstall() {
    dev_setup "uninstall: restores the Amazon splash, removes the backup, / ro"
    run_host "$INSTALL"
    assert_rc0
    : >"$SB/stub.log"
    run_host "$UNINSTALL"
    assert_rc0
    assert_out 'Amazon boot splash restored'
    assert_order '^mntroot rw' '^mntroot ro'
    assert_stock_p1
    # Again: nothing to do, no remount.
    : >"$SB/stub.log"
    run_host "$UNINSTALL"
    assert_rc0
    assert_out 'nothing to do'
    assert_not_called '^mntroot'
    assert_stock_p1
    dev_teardown

    dev_setup "uninstall: --dry-run runs nothing"
    run_host "$INSTALL"
    : >"$SB/stub.log"
    run_host "$UNINSTALL" --dry-run
    assert_rc0
    assert_not_called '^ssh'
    installed_state "$OURS"
    assert_out 'mntroot rw'
    dev_teardown

    dev_setup "uninstall: restored earlier but backup left (interrupted) -> backup removed"
    cp "$L/splash.png" "$L/splash.png.amazon"
    run_host "$UNINSTALL"
    assert_rc0
    assert_stock_p1
    dev_teardown

    dev_setup "uninstall: no backup and not the Amazon splash -> refused, nothing touched"
    cp "$D/mnt/us/kindling/splash.png" "$L/splash.png"
    run_host "$UNINSTALL"
    assert_rc_fail
    assert_out 'no splash.png.amazon'
    assert_not_called '^mntroot'
    assert_md5 "$L/splash.png" "$OURS"
    dev_teardown

    dev_setup "uninstall: mntroot rw fails -> backup kept, splash unchanged, ro"
    run_host "$INSTALL"
    STUB_MNTROOT_FAIL=rw; export STUB_MNTROOT_FAIL
    run_host "$UNINSTALL"
    assert_rc_fail
    assert_out 'still on p1 and intact'
    installed_state "$OURS"
    dev_teardown

    dev_setup "uninstall: session hangs up right after mntroot rw -> ro, backup kept"
    run_host "$INSTALL"
    STUB_MNTROOT_HUP=rw; export STUB_MNTROOT_HUP
    run_host "$UNINSTALL"
    assert_called '^mntroot-hup'
    assert_rc_fail
    installed_state "$OURS"
    dev_teardown

    dev_setup "uninstall: ssh drops under the restore -> state re-checked, restored"
    run_host "$INSTALL"
    STUB_SSH_DROP='*OK restored*'; export STUB_SSH_DROP
    run_host "$UNINSTALL"
    assert_called '^ssh-dropped'
    assert_rc0
    assert_out 'confirmation was lost'
    assert_stock_p1
    dev_teardown

    dev_setup "uninstall: not stock -> refused"
    run_host "$INSTALL"
    rm -f "$D/etc/upstart/system_setup.conf"
    : >"$SB/stub.log"
    run_host "$UNINSTALL"
    assert_rc_fail
    assert_out 'chroot /proc/1/root'
    assert_not_called '^mntroot'
    dev_teardown
}

# ===========================================================================
# emergency.sh: a stock outcome redraws the Amazon splash, not the swapped one
# ===========================================================================
wait_called() {
    _w=0
    while [ "$_w" -lt 40 ] && ! grep -q -- "$1" "$SB/stub.log"; do
        sleep 0.05 2>/dev/null || sleep 1
        _w=$((_w + 1))
    done
    assert_called "$1"
}

t_restore_prefers_amazon() {
    setup "early: stock outcome -> splash.png.amazon redrawn, not the swapped splash.png"
    with_flag; with_rootfs; echo png >"$SB/us/kindling/splash.png"
    echo amazon >"$SB/stock-splash.png.amazon"
    STUB_MOUNT_FAIL_LOOP=1; export STUB_MOUNT_FAIL_LOOP
    run_script --early
    wait_called "^eips -f -g $SB/stock-splash.png.amazon\$"
    assert_not_called "^eips -f -g $SB/stock-splash.png\$"
    assert_log "restoring the stock splash ($SB/stock-splash.png.amazon)"
    teardown

    setup "early: no splash.png.amazon -> splash.png redrawn as before"
    with_flag; with_rootfs; echo png >"$SB/us/kindling/splash.png"
    STUB_MOUNT_FAIL_LOOP=1; export STUB_MOUNT_FAIL_LOOP
    run_script --early
    wait_called "^eips -f -g $SB/stock-splash.png\$"
    teardown

    setup "early: empty splash.png.amazon -> splash.png redrawn"
    with_flag; with_rootfs; echo png >"$SB/us/kindling/splash.png"
    : >"$SB/stock-splash.png.amazon"
    STUB_MOUNT_FAIL_LOOP=1; export STUB_MOUNT_FAIL_LOOP
    run_script --early
    wait_called "^eips -f -g $SB/stock-splash.png\$"
    assert_not_called "^eips -f -g $SB/stock-splash.png.amazon"
    teardown

    setup "early: a localized /var/local splash still comes first"
    with_flag; with_rootfs; echo png >"$SB/us/kindling/splash.png"
    echo amazon >"$SB/stock-splash.png.amazon"
    mkdir -p "$SB/varlocal/eink/images"; echo loc >"$SB/varlocal/eink/images/splash.png"
    STUB_MOUNT_FAIL_LOOP=1; export STUB_MOUNT_FAIL_LOOP
    run_script --early
    wait_called "^eips -f -g $SB/varlocal/eink/images/splash.png"
    assert_not_called "^eips -f -g $SB/stock-splash"
    teardown

    # On the device the localized splash.png is a symlink to p1's splash.png
    # (docs/DEVICE-FACTS.md): it resolves to our swapped splash, so it must
    # not win over splash.png.amazon.
    for tgt in "$SB/stock-splash.png" ../../../stock-splash.png; do
        setup "early: localized splash.png -> $tgt (stock symlink) -> splash.png.amazon redrawn"
        with_flag; with_rootfs; echo png >"$SB/us/kindling/splash.png"
        echo amazon >"$SB/stock-splash.png.amazon"
        mkdir -p "$SB/varlocal/eink/images"; ln -s "$tgt" "$SB/varlocal/eink/images/splash.png"
        STUB_MOUNT_FAIL_LOOP=1; export STUB_MOUNT_FAIL_LOOP
        run_script --early
        wait_called "^eips -f -g $SB/stock-splash.png.amazon\$"
        assert_not_called "^eips -f -g $SB/varlocal"
        assert_not_called "^eips -f -g $SB/stock-splash.png\$"
        teardown
    done

    setup "early: localized splash.png symlink to p1's, no splash.png.amazon -> splash.png redrawn"
    with_flag; with_rootfs; echo png >"$SB/us/kindling/splash.png"
    mkdir -p "$SB/varlocal/eink/images"; ln -s "$SB/stock-splash.png" "$SB/varlocal/eink/images/splash.png"
    STUB_MOUNT_FAIL_LOOP=1; export STUB_MOUNT_FAIL_LOOP
    run_script --early
    wait_called "^eips -f -g $SB/stock-splash.png\$"
    assert_not_called "^eips -f -g $SB/varlocal"
    teardown

    setup "every low_level_screens reference knows about splash.png.amazon"
    # Anything that draws the Amazon splash on purpose must prefer the backup.
    grep -rn 'low_level_screens' "$ROOT/scripts" "$ROOT/board" "$ROOT/src" 2>/dev/null |
        grep -v -e 'scripts/lib/boot-splash.sh' -e 'scripts/install-boot-splash.sh' \
                -e 'scripts/uninstall-boot-splash.sh' >"$SB/refs" 2>/dev/null
    while IFS= read -r line; do
        f="${line%%:*}"
        grep -q 'splash.png.amazon\|STOCK_SPLASH.amazon\|\.amazon' "$f" && ok ||
            bad "$line: draws low_level_screens without preferring splash.png.amazon"
    done <"$SB/refs"
    [ -s "$SB/refs" ] && ok || bad "found no low_level_screens reference at all (emergency.sh has one)"
    teardown
}

# ===========================================================================
# emergency.sh --early: no second draw when the display job drew our splash
# ===========================================================================
# swapped: p1's splash.png (KINDLING_STOCK_SPLASH) holds our splash, the
# Amazon one is kept as splash.png.amazon.
swapped() {
    printf 'kindling ascii splash\n' >"$SB/us/kindling/splash.png"
    cp "$SB/stock-splash.png" "$SB/stock-splash.png.amazon"
    cp "$SB/us/kindling/splash.png" "$SB/stock-splash.png"
}

t_skip_identical_redraw() {
    setup "early: p1 splash identical to ours -> no eips redraw, stage 1 told it is up"
    with_flag; with_rootfs; swapped
    run_script --early
    assert_not_called '^eips'
    assert_log 'already on screen'
    assert_called "^chroot $SB/run/root /etc/runit/1 .*EARLY_SPLASH=1"
    teardown

    setup "early: identical, no cmp on the device -> md5sum fallback, still no redraw"
    with_flag; with_rootfs; swapped
    KINDLING_CMP="$SB/no-such-cmp"; export KINDLING_CMP
    run_script --early
    assert_not_called '^eips'
    assert_called "^chroot $SB/run/root /etc/runit/1 .*EARLY_SPLASH=1"
    unset KINDLING_CMP
    teardown

    setup "early: same size, different bytes (no cmp) -> drawn"
    with_flag; with_rootfs; swapped
    printf 'kindling ascii splasH\n' >"$SB/stock-splash.png"
    KINDLING_CMP="$SB/no-such-cmp"; export KINDLING_CMP
    run_script --early
    wait_called "^eips -f -g $SB/us/kindling/splash.png\$"
    unset KINDLING_CMP
    teardown

    setup "early: p1 splash differs (old version on p1) -> drawn as before"
    with_flag; with_rootfs; swapped
    echo "kindling ascii splash, older image" >"$SB/stock-splash.png"
    run_script --early
    wait_called "^eips -f -g $SB/us/kindling/splash.png\$"
    assert_not_log 'already on screen'
    teardown

    for x in raw raw.gz png; do
        setup "early: identical, but a localized splash.$x was drawn instead -> drawn"
        with_flag; with_rootfs; swapped
        mkdir -p "$SB/varlocal/eink/images"; echo loc >"$SB/varlocal/eink/images/splash.$x"
        run_script --early
        wait_called "^eips -f -g $SB/us/kindling/splash.png\$"
        teardown
    done

    for tgt in "$SB/stock-splash.png" ../../../stock-splash.png; do
        setup "early: identical, localized splash.png -> $tgt (stock symlink) -> no redraw"
        with_flag; with_rootfs; swapped
        mkdir -p "$SB/varlocal/eink/images"; ln -s "$tgt" "$SB/varlocal/eink/images/splash.png"
        run_script --early
        assert_not_called '^eips'
        assert_log 'already on screen'
        assert_called "^chroot $SB/run/root /etc/runit/1 .*EARLY_SPLASH=1"
        teardown
    done

    setup "early: identical, localized splash.png symlink to another file -> drawn"
    with_flag; with_rootfs; swapped
    mkdir -p "$SB/varlocal/eink/images"; echo loc >"$SB/varlocal/eink/images/other.png"
    ln -s "$SB/varlocal/eink/images/other.png" "$SB/varlocal/eink/images/splash.png"
    run_script --early
    wait_called "^eips -f -g $SB/us/kindling/splash.png\$"
    teardown

    setup "early: identical, charger connected (escape off; critbatt may be up) -> drawn"
    with_flag; with_rootfs; swapped
    : >"$SB/us/kindling/usb-escape.disabled"
    usb_online max77696-charger 1
    run_script --early
    wait_called "^eips -f -g $SB/us/kindling/splash.png\$"
    assert_not_log 'already on screen'
    teardown

    setup "early: identical, then a stock outcome -> Amazon splash restored"
    with_flag; with_rootfs; swapped
    STUB_MOUNT_FAIL_LOOP=1; export STUB_MOUNT_FAIL_LOOP
    run_script --early
    assert_request_stock
    wait_called "^eips -f -g $SB/stock-splash.png.amazon\$"
    assert_not_called "^eips -f -g $SB/us/kindling/splash.png"
    assert_not_called "^eips -f -g $SB/stock-splash.png\$"
    teardown

    setup "early: identical, no kindling/splash.png -> nothing drawn, stage 1 draws"
    with_flag; with_rootfs; swapped
    rm -f "$SB/us/kindling/splash.png"
    run_script --early
    assert_not_called '^eips'
    assert_called "^chroot $SB/run/root /etc/runit/1 .*EARLY_SPLASH=0"
    teardown
}
assert_request_stock() {
    [ "$(cat "$SB/run/early.request" 2>/dev/null)" = stock ] && ok || bad "early.request = '$(cat "$SB/run/early.request" 2>/dev/null)', expected stock"
}

t_host_scripts_boot_splash() {
    CURRENT="boot splash scripts parse"
    for f in scripts/install-boot-splash.sh scripts/uninstall-boot-splash.sh scripts/lib/boot-splash.sh \
             tests/scripts/boot-splash.sh; do
        if sh -n "$ROOT/$f" 2>/dev/null; then ok; else bad "syntax error in $f"; fi
        if command -v busybox >/dev/null 2>&1; then
            if busybox sh -n "$ROOT/$f" 2>/dev/null; then ok; else bad "busybox sh -n fails on $f"; fi
        fi
    done
}

echo "boot splash tests (shell: $TEST_SH)"
ALL="t_install t_install_bad_png t_install_refusals t_install_dropped t_uninstall \
     t_restore_prefers_amazon t_skip_identical_redraw t_host_scripts_boot_splash"
# SPLASH_TESTS="t_a t_b": run only those.
for t in ${SPLASH_TESTS:-$ALL}; do
    before=$FAIL
    $t
    if [ "$FAIL" = "$before" ]; then echo "  ok   $t"; else echo "  FAIL $t"; fi
done

echo "boot splash: passed assertions: $PASS, failed: $FAIL"
[ "$FAIL" = 0 ]
