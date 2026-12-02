#!/bin/sh
# shellcheck shell=sh
#
# Host tests for the low level screens swap:
#   * scripts/install-p1-screens.sh / uninstall-p1-screens.sh against a fake
#     device root (a fake p1 with /opt/amazon/low_level_screens) through the
#     stub ssh: install of all six screens, idempotency, a partly installed
#     p1, the one-time backups (never overwritten), bad or Amazon source
#     PNGs, unknown or modified stock files, rw/ro handling, corrupted
#     uploads, dropped sessions, a failure half-way (trap: / back to ro,
#     re-run completes), --check-only, --dry-run, localized overrides;
#     restore, idempotent uninstall, backups kept whenever a restore is not
#     verified;
#   * the committed assets/low-level-screens/*.png: the stock format, not
#     stale against their .txt (tools/low-level-screens/gen-screens.py).
# The Kindle is never touched.
#
# Usage: tests/scripts/p1-screens.sh     (TEST_SH=dash to pick the shell)

# shellcheck source=tests/scripts/harness.sh
. "$(cd "$(dirname "$0")" && pwd)/harness.sh"

INSTALL="$ROOT/scripts/install-p1-screens.sh"
UNINSTALL="$ROOT/scripts/uninstall-p1-screens.sh"
NAMES="critbatt reboot repair update_initial update_success update_failure"

# make_png FILE BODY [W_HI W_LO H_HI H_LO DEPTH]: a PNG-shaped file (signature,
# IHDR, BODY, IEND), enough for png_check. Default: 758x1024, 8-bit gray.
make_png() {
    # shellcheck disable=SC2059 # the size bytes are octal escapes in the format
    printf "\\211PNG\\r\\n\\032\\n\\000\\000\\000\\rIHDR\\000\\000\\${3:-002}\\${4:-366}\\000\\000\\${5:-004}\\${6:-000}\\${7:-010}\\000\\000\\000\\000" >"$1"
    printf '%s' "$2" >>"$1"
    printf '\000\000\000\000IEND\256B`\202' >>"$1"
}
md5() { md5sum <"$1" | cut -d' ' -f1; }

dev_setup() {
    setup "$1"
    D="$SB/dev"
    L="$D/opt/amazon/low_level_screens"
    S="$SB/src"
    mkdir -p "$D/etc/upstart" "$D/tmp" "$D/var/local" "$L" "$S"
    echo 'start on battery_ready and loaded_touch' >"$D/etc/upstart/system_setup.conf"
    printf 'rootfs / rootfs rw 0 0\n/dev/root / ext3 ro,noatime,nodiratime 0 0\n' >"$D/mounts"
    make_png "$L/splash.png" "amazon logo"
    make_png "$L/splash_bar.png" "amazon bar" 001 372 000 046
    for n in $NAMES; do
        make_png "$L/$n.png" "amazon $n"
        eval "AMAZON_MD5_$n=\$(md5 \"\$L/\$n.png\")"
        export "AMAZON_MD5_$n"
        # "task" in the body: STUB_SSH_CORRUPT alters uploads with s/task/tusk/.
        make_png "$S/$n.png" "kindling ascii task $n v1"
    done
    REMOTE_ROOT="$D"; REMOTE_MOUNTS="$D/mounts"; REMOTE_UPTIME=/proc/uptime
    export REMOTE_ROOT REMOTE_MOUNTS REMOTE_UPTIME
    unset DRY_RUN
}
dev_teardown() {
    for n in $NAMES; do unset "AMAZON_MD5_$n"; done
    unset REMOTE_ROOT REMOTE_MOUNTS REMOTE_UPTIME
    teardown
}
amazon() { eval "echo \"\$AMAZON_MD5_$1\""; }
run_host() {
    # shellcheck disable=SC2086
    PATH="$STUBS:$PATH" KINDLE_IP=10.9.9.9 $TEST_SH "$@" >"$SB/out" 2>&1
    RC=$?
}
assert_out()     { grep -q -- "$1" "$SB/out" && ok || bad "output lacks '$1': $(tail -n 3 "$SB/out")"; }
assert_not_out() { grep -q -- "$1" "$SB/out" && bad "output has '$1': $(grep -- "$1" "$SB/out" | head -n 1)" || ok; }
assert_rc_fail() { [ "$RC" != 0 ] && ok || bad "expected failure, got rc 0: $(tail -n 3 "$SB/out")"; }
assert_root_ro() { grep -q '^/dev/root / ext3 ro,' "$D/mounts" && ok || bad "device / not read-only: $(grep /dev/root "$D/mounts")"; }
assert_md5()     { [ "$(md5 "$1" 2>/dev/null)" = "$2" ] && ok || bad "$1 has md5 '$(md5 "$1" 2>/dev/null)', expected $2"; }
assert_files()   { [ "$(LC_ALL=C ls "$L" | tr '\n' ' ')" = "$1" ] && ok || bad "low_level_screens: '$(LC_ALL=C ls "$L" | tr '\n' ' ')', expected '$1'"; }
STOCK_FILES="critbatt.png reboot.png repair.png splash.png splash_bar.png update_failure.png update_initial.png update_success.png "
ALL_FILES="critbatt.png critbatt.png.amazon reboot.png reboot.png.amazon repair.png repair.png.amazon splash.png splash_bar.png update_failure.png update_failure.png.amazon update_initial.png update_initial.png.amazon update_success.png update_success.png.amazon "
no_uploads() {
    ls "$D/tmp" | grep -q 'kindling-p1-screens\..*\.upload' &&
        bad "uploads left in /tmp: $(ls "$D/tmp" | tr '\n' ' ')" || ok
}
# stock_p1: every screen is Amazon's, no backups, / ro.
stock_p1() {
    for n in $NAMES; do assert_md5 "$L/$n.png" "$(amazon "$n")"; done
    assert_files "$STOCK_FILES"
    assert_root_ro
}
# screen_installed NAME: ours (from $S) in place, Amazon's as the backup.
screen_installed() {
    assert_md5 "$L/$1.png" "$(md5 "$S/$1.png")"
    assert_md5 "$L/$1.png.amazon" "$(amazon "$1")"
}
installed_state() {
    for n in $NAMES; do screen_installed "$n"; done
    assert_files "$ALL_FILES"
    no_uploads
    assert_root_ro
}

# ===========================================================================
# install-p1-screens.sh
# ===========================================================================
t_install() {
    dev_setup "install: all six screens -> backups made once, ours in place, / ro"
    run_host "$INSTALL" --dir "$S"
    assert_rc0
    installed_state
    assert_order '^mntroot rw' '^mntroot ro'
    [ "$(grep -c '^mntroot rw' "$SB/stub.log")" = 1 ] && ok || bad "expected one remount: $(grep -c '^mntroot rw' "$SB/stub.log")"
    for n in $NAMES; do assert_out "backed up the stock $n.png as $n.png.amazon"; done
    assert_out 'Installed our critbatt reboot repair update_initial update_success update_failure'
    assert_md5 "$L/splash.png" "$(md5 "$L/splash.png")"
    # Again: identical, so no remount at all (idempotent).
    : >"$SB/stub.log"
    run_host "$INSTALL" --dir "$S"
    assert_rc0
    assert_out 'already installed'
    assert_not_called '^mntroot'
    assert_not_called '^ssh cat >'
    installed_state
    dev_teardown

    dev_setup "install: one screen already ours -> only the others, its backup untouched"
    cp "$L/repair.png" "$L/repair.png.amazon"; cp "$S/repair.png" "$L/repair.png"
    touch -d '2021-12-03 06:37' "$L/repair.png.amazon"
    stamp="$(ls -l --time-style=+%s "$L/repair.png.amazon")"
    run_host "$INSTALL" --dir "$S"
    assert_rc0
    installed_state
    assert_out 'repair: already installed'
    assert_not_out 'backed up the stock repair.png'
    assert_not_called "^ssh cat > '$D/tmp/kindling-p1-screens.repair.upload'"
    [ "$(ls -l --time-style=+%s "$L/repair.png.amazon")" = "$stamp" ] && ok || bad "repair.png.amazon was rewritten"
    dev_teardown

    dev_setup "install: a new version of one screen later -> replaced, the backup is never overwritten"
    run_host "$INSTALL" --dir "$S"
    assert_rc0
    make_png "$S/critbatt.png" "kindling ascii critbatt v2"
    : >"$SB/stub.log"
    run_host "$INSTALL" --dir "$S"
    assert_rc0
    installed_state
    assert_not_out 'backed up'
    assert_out 'critbatt: install'
    assert_out 'reboot: already installed'
    assert_called "^ssh cat > '$D/tmp/kindling-p1-screens.critbatt.upload'"
    assert_not_called "^ssh cat > '$D/tmp/kindling-p1-screens.reboot.upload'"
    dev_teardown

    dev_setup "install: --dry-run runs nothing"
    run_host "$INSTALL" --dry-run --dir "$S"
    assert_rc0
    assert_not_called '^ssh'
    assert_not_called '^mntroot'
    stock_p1
    assert_out 'mntroot rw'
    assert_out 'critbatt: install'
    assert_out "$(md5 "$S/update_failure.png")"
    assert_out '\.kindling-tmp'
    dev_teardown

    dev_setup "install: --dry-run with the committed screens"
    run_host "$INSTALL" --dry-run
    assert_rc0
    assert_not_called '^ssh'
    assert_out "$(md5 "$ROOT/assets/low-level-screens/critbatt.png")"
    dev_teardown

    dev_setup "install: --check-only reports, changes nothing"
    run_host "$INSTALL" --check-only --dir "$S"
    assert_rc0
    assert_out 'would install critbatt reboot repair update_initial update_success update_failure'
    assert_not_called '^mntroot'
    assert_not_called '^ssh cat >'
    stock_p1
    dev_teardown

    dev_setup "install: leftover temp files from an interrupted run -> cleaned up"
    echo half >"$L/reboot.png.kindling-tmp"; echo half >"$L/update_success.png.amazon-tmp"
    run_host "$INSTALL" --dir "$S"
    assert_rc0
    assert_out 'leftover reboot.png temp file'
    installed_state
    dev_teardown
}

t_install_bad_sources() {
    for v in truncated size depth missing amazon; do
        dev_setup "install: source update_success.png $v -> refused before any ssh"
        P="$S/update_success.png"
        case "$v" in
            truncated) make_png "$P" "a long enough body, cut off before IEND"; head -c 60 "$P" >"$P.x"; mv "$P.x" "$P" ;;
            size)      make_png "$P" "x" 001 372 000 046 ;;
            depth)     make_png "$P" "x" 002 366 004 000 001 ;;
            missing)   rm -f "$P" ;;
            amazon)    cp "$L/update_success.png" "$P" ;;
        esac
        run_host "$INSTALL" --dir "$S"
        assert_rc_fail
        assert_not_called '^ssh'
        stock_p1
        case "$v" in
            truncated) assert_out 'truncated' ;;
            size)      assert_out 'not 758x1024' ;;
            depth)     assert_out 'not an 8-bit grayscale' ;;
            missing)   assert_out 'not found' ;;
            amazon)    assert_out 'is the Amazon update_success.png itself' ;;
        esac
        dev_teardown
    done
}

t_install_refusals() {
    dev_setup "install: not stock -> refused"
    rm -f "$D/etc/upstart/system_setup.conf"
    run_host "$INSTALL" --dir "$S"
    assert_rc_fail
    assert_out 'not running stock'
    assert_not_called '^mntroot'
    dev_teardown

    dev_setup "install: a screen missing on p1 -> refused"
    rm -f "$L/update_initial.png"
    run_host "$INSTALL" --dir "$S"
    assert_rc_fail
    assert_out 'no /opt/amazon/low_level_screens/update_initial.png'
    assert_not_called '^mntroot'
    dev_teardown

    dev_setup "install: unknown reboot.png, no backup -> refused; --force backs it up"
    make_png "$L/reboot.png" "some other firmware"
    OTHER="$(md5 "$L/reboot.png")"
    run_host "$INSTALL" --dir "$S"
    assert_rc_fail
    assert_out 'reboot.png (md5 .*) is not the known Amazon file'
    assert_not_called '^mntroot'
    assert_not_called '^ssh cat >'
    assert_files "$STOCK_FILES"
    run_host "$INSTALL" --dir "$S" --force
    assert_rc0
    assert_md5 "$L/reboot.png" "$(md5 "$S/reboot.png")"
    assert_md5 "$L/reboot.png.amazon" "$OTHER"
    screen_installed critbatt
    assert_root_ro
    dev_teardown

    dev_setup "install: ours already in place without a backup -> refused, even with --force"
    cp "$S/critbatt.png" "$L/critbatt.png"
    run_host "$INSTALL" --dir "$S" --force
    assert_rc_fail
    assert_out 'no critbatt.png.amazon backup'
    assert_missing "$L/critbatt.png.amazon"
    assert_not_called '^mntroot'
    dev_teardown

    dev_setup "install: the backup holds ours -> refused"
    cp "$S/repair.png" "$L/repair.png.amazon"
    run_host "$INSTALL" --dir "$S"
    assert_rc_fail
    assert_out 'repair.png.amazon on p1 holds our repair'
    assert_not_called '^mntroot'
    dev_teardown

    dev_setup "install: a backup that is not Amazon's -> warned, kept as it is"
    make_png "$L/critbatt.png.amazon" "older firmware critbatt"
    KEEP="$(md5 "$L/critbatt.png.amazon")"
    run_host "$INSTALL" --dir "$S"
    assert_rc0
    assert_out 'critbatt.png.amazon (md5 .*) is not the known Amazon file'
    assert_md5 "$L/critbatt.png.amazon" "$KEEP"
    assert_md5 "$L/critbatt.png" "$(md5 "$S/critbatt.png")"
    dev_teardown

    dev_setup "install: OTA running -> refused"
    STUB_OTA_RUNNING=1; export STUB_OTA_RUNNING
    run_host "$INSTALL" --dir "$S"
    assert_rc_fail
    assert_not_called '^mntroot'
    stock_p1
    dev_teardown

    dev_setup "install: / already read-write -> refused; --force -> installed, ro after"
    sed -i 's#ext3 ro,#ext3 rw,#' "$D/mounts"
    run_host "$INSTALL" --dir "$S"
    assert_rc_fail
    assert_out 'read-write right now'
    assert_not_called '^mntroot'
    run_host "$INSTALL" --dir "$S" --force
    assert_rc0
    installed_state
    dev_teardown

    dev_setup "install: mntroot rw fails -> nothing changed, still ro"
    STUB_MNTROOT_FAIL=rw; export STUB_MNTROOT_FAIL
    run_host "$INSTALL" --dir "$S"
    assert_rc_fail
    assert_out 'could not remount'
    assert_out 'not installed: critbatt reboot repair'
    stock_p1
    no_uploads
    dev_teardown

    dev_setup "install: upload corrupted -> refused, p1 untouched, uploads removed"
    STUB_SSH_CORRUPT=1; export STUB_SSH_CORRUPT
    run_host "$INSTALL" --dir "$S"
    assert_rc_fail
    assert_out 'checksum mismatch'
    assert_not_called '^mntroot'
    no_uploads
    stock_p1
    dev_teardown

    dev_setup "install: device unreachable -> error"
    STUB_SSH_DOWN=1; export STUB_SSH_DOWN
    run_host "$INSTALL" --dir "$S"
    assert_rc_fail
    assert_out 'cannot reach'
    stock_p1
    dev_teardown

    dev_setup "install: localized overrides -> warned (only real ones), still installed"
    I="$D/var/local/eink/images"; mkdir -p "$I"
    # As on the device (docs/DEVICE-FACTS.md): blanket's own reboot/repair/
    # update_* .raw.gz, critbatt.png a symlink to p1's file.
    for n in reboot repair update_initial update_success update_failure; do echo raw >"$I/$n.raw.gz"; done
    ln -s /opt/amazon/low_level_screens/critbatt.png "$I/critbatt.png"
    run_host "$INSTALL" --dir "$S"
    assert_rc0
    assert_out 'images has reboot.raw.gz:'
    assert_out 'images has update_failure.raw.gz:'
    assert_not_out 'images has critbatt'
    installed_state
    dev_teardown

    dev_setup "install: localized critbatt.png symlink to p1's file by full path -> no warning"
    I="$D/var/local/eink/images"; mkdir -p "$I"
    ln -s "$L/critbatt.png" "$I/critbatt.png"
    run_host "$INSTALL" --dir "$S"
    assert_rc0
    assert_not_out 'images has'
    dev_teardown

    dev_setup "install: a real localized critbatt.png -> warned"
    I="$D/var/local/eink/images"; mkdir -p "$I"; echo loc >"$I/critbatt.png"
    run_host "$INSTALL" --dir "$S"
    assert_rc0
    assert_out 'images has critbatt.png:'
    dev_teardown
}

t_install_interrupted() {
    dev_setup "install: ssh drops under the install script -> / back to ro, state re-checked"
    STUB_SSH_DROP='*OK installed*'; export STUB_SSH_DROP
    run_host "$INSTALL" --dir "$S"
    assert_called '^ssh-dropped'
    assert_rc0
    assert_out 'confirmation was lost'
    installed_state
    dev_teardown

    dev_setup "install: session hangs up right after mntroot rw -> / back to ro, nothing changed"
    STUB_MNTROOT_HUP=rw; export STUB_MNTROOT_HUP
    run_host "$INSTALL" --dir "$S"
    assert_called '^mntroot-hup'
    assert_rc_fail
    assert_out 'unchanged'
    stock_p1
    no_uploads
    dev_teardown

    dev_setup "install: fails half-way (repair) -> earlier ones done, / ro (trap); a re-run completes"
    # rm -f cannot remove a directory: the repair backup copy then fails its
    # md5 check after critbatt and reboot are in place.
    mkdir "$L/repair.png.amazon-tmp"
    run_host "$INSTALL" --dir "$S"
    assert_rc_fail
    assert_out 'ERR checksum mismatch on the repair backup'
    assert_out 'not installed: repair update_initial update_success update_failure unchanged (installed: critbatt reboot)'
    screen_installed critbatt
    screen_installed reboot
    for n in repair update_initial update_success update_failure; do
        assert_md5 "$L/$n.png" "$(amazon "$n")"
        assert_missing "$L/$n.png.amazon"
    done
    assert_root_ro
    no_uploads
    rm -rf "$L/repair.png.amazon-tmp"
    : >"$SB/stub.log"
    run_host "$INSTALL" --dir "$S"
    assert_rc0
    assert_out 'critbatt: already installed'
    installed_state
    dev_teardown
}

# ===========================================================================
# uninstall-p1-screens.sh
# ===========================================================================
t_uninstall() {
    dev_setup "uninstall: restores every Amazon screen, removes the backups, / ro"
    run_host "$INSTALL" --dir "$S"
    assert_rc0
    : >"$SB/stub.log"
    run_host "$UNINSTALL"
    assert_rc0
    assert_out 'Amazon low level screens restored'
    assert_order '^mntroot rw' '^mntroot ro'
    stock_p1
    assert_not_out 'boot splash swap is still installed'
    # Again: nothing to do, no remount.
    : >"$SB/stub.log"
    run_host "$UNINSTALL"
    assert_rc0
    assert_out 'nothing to do'
    assert_not_called '^mntroot'
    stock_p1
    dev_teardown

    dev_setup "uninstall: the boot splash swap is still installed -> left alone, reminded"
    run_host "$INSTALL" --dir "$S"
    cp "$L/splash.png" "$L/splash.png.amazon"
    run_host "$UNINSTALL"
    assert_rc0
    assert_out 'uninstall-boot-splash.sh restores it'
    assert_exists "$L/splash.png.amazon"
    dev_teardown

    dev_setup "uninstall: --dry-run runs nothing"
    run_host "$INSTALL" --dir "$S"
    : >"$SB/stub.log"
    run_host "$UNINSTALL" --dry-run
    assert_rc0
    assert_not_called '^ssh'
    installed_state
    assert_out 'mntroot rw'
    dev_teardown

    dev_setup "uninstall: only some installed -> those restored"
    run_host "$INSTALL" --dir "$S"
    for n in reboot repair update_initial; do mv "$L/$n.png.amazon" "$L/$n.png"; done
    run_host "$UNINSTALL"
    assert_rc0
    assert_out 'restoring from the .amazon backups on .*: critbatt update_success update_failure$'
    stock_p1
    dev_teardown

    dev_setup "uninstall: restored earlier but a backup left (interrupted) -> backup removed"
    cp "$L/update_failure.png" "$L/update_failure.png.amazon"
    run_host "$UNINSTALL"
    assert_rc0
    stock_p1
    dev_teardown

    dev_setup "uninstall: one screen with no backup and not Amazon's -> the others restored, rc 1"
    run_host "$INSTALL" --dir "$S"
    rm -f "$L/repair.png.amazon"
    run_host "$UNINSTALL"
    assert_rc_fail
    assert_out 'no repair.png.amazon'
    assert_out 'not restored (no backup, unknown file): repair'
    assert_md5 "$L/repair.png" "$(md5 "$S/repair.png")"
    for n in critbatt reboot update_initial update_success update_failure; do assert_md5 "$L/$n.png" "$(amazon "$n")"; done
    assert_root_ro
    dev_teardown

    dev_setup "uninstall: mntroot rw fails -> backups kept, screens unchanged, ro"
    run_host "$INSTALL" --dir "$S"
    STUB_MNTROOT_FAIL=rw; export STUB_MNTROOT_FAIL
    run_host "$UNINSTALL"
    assert_rc_fail
    assert_out 'still on p1 and intact'
    installed_state
    dev_teardown

    dev_setup "uninstall: session hangs up right after mntroot rw -> ro, backups kept"
    run_host "$INSTALL" --dir "$S"
    STUB_MNTROOT_HUP=rw; export STUB_MNTROOT_HUP
    run_host "$UNINSTALL"
    assert_called '^mntroot-hup'
    assert_rc_fail
    installed_state
    dev_teardown

    dev_setup "uninstall: ssh drops under the restore -> state re-checked, restored"
    run_host "$INSTALL" --dir "$S"
    STUB_SSH_DROP='*OK restored*'; export STUB_SSH_DROP
    run_host "$UNINSTALL"
    assert_called '^ssh-dropped'
    assert_rc0
    assert_out 'confirmation was lost'
    stock_p1
    dev_teardown

    dev_setup "uninstall: fails half-way -> earlier ones restored, rest kept with backups, ro"
    run_host "$INSTALL" --dir "$S"
    # A directory as repair's temp file: cp -p puts the backup inside it,
    # the md5 check fails.
    mkdir "$L/repair.png.kindling-tmp"
    run_host "$UNINSTALL"
    assert_rc_fail
    assert_out 'not restored: repair update_initial'
    for n in critbatt reboot; do assert_md5 "$L/$n.png" "$(amazon "$n")"; assert_missing "$L/$n.png.amazon"; done
    for n in repair update_initial update_success update_failure; do screen_installed "$n"; done
    assert_root_ro
    rm -rf "$L/repair.png.kindling-tmp"
    run_host "$UNINSTALL"
    assert_rc0
    stock_p1
    dev_teardown

    dev_setup "uninstall: not stock -> refused"
    run_host "$INSTALL" --dir "$S"
    rm -f "$D/etc/upstart/system_setup.conf"
    : >"$SB/stub.log"
    run_host "$UNINSTALL"
    assert_rc_fail
    assert_out 'chroot /proc/1/root'
    assert_not_called '^mntroot'
    dev_teardown
}

# ===========================================================================
# The committed screens
# ===========================================================================
t_committed_screens() {
    setup "assets/low-level-screens: the stock format, not Amazon's, not stale"
    # shellcheck source=scripts/lib/remote.sh
    . "$ROOT/scripts/lib/remote.sh"
    # shellcheck source=scripts/lib/early-boot.sh
    . "$ROOT/scripts/lib/early-boot.sh"
    # shellcheck source=scripts/lib/boot-splash.sh
    . "$ROOT/scripts/lib/boot-splash.sh"
    # shellcheck source=scripts/lib/p1-screens.sh
    . "$ROOT/scripts/lib/p1-screens.sh"
    [ "$SCREENS" = "$NAMES" ] && ok || bad "lib SCREENS '$SCREENS' != '$NAMES'"
    for n in $NAMES; do
        f="$ROOT/assets/low-level-screens/$n.png"
        w="$(png_check "$f")" && ok || bad "$w"
        [ "$(md5 "$f")" != "$(amazon_md5 "$n")" ] && ok || bad "$f is Amazon's"
        assert_exists "$ROOT/assets/low-level-screens/$n.txt"
    done
    if command -v python3 >/dev/null 2>&1; then
        python3 "$ROOT/tools/low-level-screens/gen-screens.py" --check >"$SB/gen.out" 2>&1 &&
            ok || bad "gen-screens.py --check: $(cat "$SB/gen.out")"
    fi
    teardown
}

t_host_scripts_p1_screens() {
    CURRENT="low level screens scripts parse"
    for f in scripts/install-p1-screens.sh scripts/uninstall-p1-screens.sh scripts/lib/p1-screens.sh \
             tests/scripts/p1-screens.sh; do
        if sh -n "$ROOT/$f" 2>/dev/null; then ok; else bad "syntax error in $f"; fi
        if command -v busybox >/dev/null 2>&1; then
            if busybox sh -n "$ROOT/$f" 2>/dev/null; then ok; else bad "busybox sh -n fails on $f"; fi
        fi
    done
}

echo "low level screens tests (shell: $TEST_SH)"
ALL="t_install t_install_bad_sources t_install_refusals t_install_interrupted t_uninstall \
     t_committed_screens t_host_scripts_p1_screens"
# SCREENS_TESTS="t_a t_b": run only those.
for t in ${SCREENS_TESTS:-$ALL}; do
    before=$FAIL
    $t
    if [ "$FAIL" = "$before" ]; then echo "  ok   $t"; else echo "  FAIL $t"; fi
done

echo "low level screens: passed assertions: $PASS, failed: $FAIL"
[ "$FAIL" = 0 ]
