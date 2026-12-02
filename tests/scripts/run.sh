#!/bin/sh
# shellcheck shell=sh
#
# Host-side tests for scripts/emergency.sh (the boot-switcher), plus
# syntax/dry-run checks for the host-side helper scripts.
#
# The Kindle is never touched: emergency.sh runs in a temp sandbox, with
# stubs for mount/umount/stop/start/status/chroot/setsid/reboot/sync on PATH.
# Each stub appends "<cmd> <args>" to $STUB_LOG, and the assertions grep it.
#
# Usage: tests/scripts/run.sh            (uses busybox sh if available)
#        TEST_SH=dash tests/scripts/run.sh

# shellcheck source=tests/scripts/harness.sh
. "$(cd "$(dirname "$0")" && pwd)/harness.sh"

# ---- cases -----------------------------------------------------------------
t_flag_missing() {
    setup "flag missing"
    with_rootfs
    run_script
    assert_rc0
    assert_not_called '^stop '
    assert_not_called '^mount '
    assert_log 'no boot.flag'
    teardown
}

t_no_kindling_dir() {
    setup "no /mnt/us/kindling (USB mass storage / not mounted)"
    rm -rf "$SB/us/kindling"
    run_script
    assert_rc0
    assert_not_called '^stop '
    assert_not_called '^mount '
    assert_missing "$SB/us/kindling"
    teardown
}

t_rootfs_missing() {
    setup "rootfs missing"
    with_flag
    run_script
    assert_rc0
    assert_not_called '^stop '
    assert_not_called '^mount '
    assert_log 'rootfs.ext3 missing'
    assert_missing "$SB/us/kindling/boot.attempts"
    teardown
}

t_mount_fails() {
    setup "loop mount fails (corrupt image)"
    with_flag; with_rootfs
    STUB_MOUNT_FAIL_LOOP=1; export STUB_MOUNT_FAIL_LOOP
    run_script
    assert_rc0
    assert_called '^mount .*loop'
    assert_not_called '^stop '
    assert_not_called '^chroot '
    assert_not_called '^reboot'
    assert_missing "$SB/us/kindling/boot.attempts"
    assert_log 'loop mount .* failed'
    teardown
}

t_init_missing() {
    setup "init missing inside image"
    with_flag; with_rootfs
    rm -f "$SB/tmpl/etc/runit/1"
    run_script
    assert_rc0
    assert_called "^umount -d $SB/run/root"
    assert_not_called '^stop '
    assert_not_called '^chroot '
    assert_missing "$SB/us/kindling/boot.attempts"
    assert_log '/etc/runit/1 missing'
    teardown
}

t_stage2_not_exec() {
    setup "stage 2 not executable"
    with_flag; with_rootfs
    chmod -x "$SB/tmpl/etc/runit/2"
    run_script
    assert_rc0
    assert_not_called '^stop '
    assert_called "^umount -d $SB/run/root"
    teardown
}

t_fail_after_stop_bind() {
    setup "bind fails after services stopped -> services restarted"
    with_flag; with_rootfs
    STUB_MOUNT_FAIL_BIND=/sys; export STUB_MOUNT_FAIL_BIND
    run_script
    assert_rc0
    assert_called '^stop framework'
    assert_called '^start framework'
    assert_called '^start mesquite'
    assert_order '^stop framework' '^start framework'
    assert_order '^start lab126_gui' '^start framework'
    assert_order '^start x$' '^start lab126_gui'
    assert_order '^start wifid' '^start x$'
    assert_called "^umount $SB/run/root/proc"
    assert_called "^umount -d $SB/run/root"
    assert_not_called '^chroot .*/etc/runit'
    assert_not_called '^reboot'
    assert_log 'restarting stock services'
    teardown
}

t_fail_after_stop_stage1() {
    setup "stage 1 fails -> unmount + services restarted"
    with_flag; with_rootfs
    STUB_STAGE1_FAIL=1; export STUB_STAGE1_FAIL
    run_script
    assert_rc0
    assert_called '^chroot .* /etc/runit/1'
    assert_not_called '^chroot .* /etc/runit/2'
    assert_called '^start framework'
    assert_called "^umount $SB/run/root/mnt/storage"
    assert_not_called '^reboot'
    teardown
}

t_restart_fails_reboots() {
    setup "services stopped, framework does not come back -> reboot -f"
    with_flag; with_rootfs
    STUB_MOUNT_FAIL_BIND=/dev; STUB_FRAMEWORK_BACK=0
    export STUB_MOUNT_FAIL_BIND STUB_FRAMEWORK_BACK
    run_script
    assert_rc0
    assert_called '^start framework'
    assert_called '^reboot -f'
    teardown
}

t_attempts_exhausted() {
    setup "boot.attempts >= 3 -> flag disabled"
    with_flag; with_rootfs
    echo 3 >"$SB/us/kindling/boot.attempts"
    run_script
    assert_rc0
    assert_missing "$SB/us/kindling/boot.flag"
    assert_exists "$SB/us/kindling/boot.flag.disabled"
    assert_missing "$SB/us/kindling/boot.attempts"
    assert_not_called '^mount '
    assert_not_called '^stop '
    assert_log 'disabling Code Kindling'
    teardown
}

t_attempts_garbage() {
    setup "garbage boot.attempts treated as 0"
    with_flag; with_rootfs
    echo "zzz" >"$SB/us/kindling/boot.attempts"
    run_script
    assert_rc0
    assert_content "$SB/us/kindling/boot.attempts" 1
    teardown
}

t_happy_path() {
    setup "happy path"
    with_flag; with_rootfs
    echo 1 >"$SB/us/kindling/boot.attempts"
    run_script
    assert_rc0
    assert_called "^mount -t ext3 -o loop,rw,noatime $SB/us/kindling/rootfs.ext3 $SB/run/root"
    assert_content "$SB/us/kindling/boot.attempts" 2
    for s in framework lab126_gui x wifid powerd cmd todo archive rcm otav3 dpmd appmgrd otaupd tmd volumd pillow webreader mesquite; do
        assert_called "^stop $s\$"
    done
    assert_order '^stop lab126_gui' '^stop x$'
    assert_called '^killall -q wpa_supplicant Xorg awesome blanket'
    assert_order '^stop mesquite' '^killall '
    assert_order '^e2fsck -p' '^mount .*loop'
    assert_called "^chroot $SB/run/root /etc/runit/3 .*SUPERVISED=1"
    assert_order '^mount .*loop' '^stop framework'
    assert_order '^stop mesquite' '^mount -o bind /proc'
    assert_called "^mount -o bind /proc $SB/run/root/proc"
    assert_called "^mount -o bind /sys $SB/run/root/sys"
    assert_called "^mount -o bind /dev $SB/run/root/dev"
    assert_called "^mount -o bind $SB/us $SB/run/root/mnt/storage"
    assert_order '^mount -o bind .*mnt/storage' '^chroot .*/etc/runit/1'
    assert_called "^chroot $SB/run/root /etc/runit/1 PATH=/usr/sbin:/usr/bin:/sbin:/bin"
    assert_called "^chroot $SB/run/root /etc/runit/2"
    assert_called "^chroot $SB/run/root /etc/runit/3"
    assert_order '/etc/runit/1' '/etc/runit/2'
    assert_order '/etc/runit/2' '/etc/runit/3'
    # Supervisor shutdown: unmount everything, p4 read-only, then reboot -f.
    assert_order '/etc/runit/3' "^umount $SB/run/root/mnt/storage\$"
    assert_order "^umount $SB/run/root/mnt/storage\$" "^umount $SB/run/root/proc\$"
    assert_order "^umount $SB/run/root/proc\$" "^umount -d $SB/run/root\$"
    assert_order "^umount -d $SB/run/root\$" "^mount -o remount,ro $SB/us\$"
    assert_order "^mount -o remount,ro $SB/us\$" '^reboot -f'
    assert_not_called '^poweroff'
    assert_not_called '^start '
    assert_exists "$SB/run/attempted"
    teardown
}

t_happy_path_stage2_clears() {
    setup "stage 2 deletes attempts and lives long -> counter stays cleared"
    with_flag; with_rootfs
    STUB_STAGE2_DELETES="$SB/us/kindling/boot.attempts"; export STUB_STAGE2_DELETES
    KINDLING_MIN_UPTIME=-1; export KINDLING_MIN_UPTIME
    run_script
    assert_rc0
    assert_missing "$SB/us/kindling/boot.attempts"
    teardown
}

t_stage2_dies_fast() {
    setup "stage 2 dies immediately -> attempts restored"
    with_flag; with_rootfs
    STUB_STAGE2_DELETES="$SB/us/kindling/boot.attempts"; export STUB_STAGE2_DELETES
    KINDLING_MIN_UPTIME=3600; export KINDLING_MIN_UPTIME
    run_script
    assert_rc0
    assert_content "$SB/us/kindling/boot.attempts" 1
    assert_called '^reboot -f'
    teardown
}

t_base_us_preferred() {
    setup "raw /mnt/base-us preferred when mounted"
    with_flag; with_rootfs
    mkdir -p "$SB/base-us/kindling"
    : >"$SB/base-us/kindling/rootfs.ext3"
    : >"$SB/base-us/kindling/boot.flag"
    echo "/dev/loop/0 $SB/base-us vfat rw 0 0" >"$SB/mounts"
    run_script
    assert_rc0
    assert_called "^mount -t ext3 -o loop,rw,noatime $SB/base-us/kindling/rootfs.ext3"
    assert_called "^mount -o bind $SB/base-us $SB/run/root/mnt/storage"
    assert_content "$SB/base-us/kindling/boot.attempts" 1
    teardown
}

t_lock_prevents_retry() {
    setup "second run in same boot (lock) -> no-op"
    with_flag; with_rootfs
    : >"$SB/run/attempted"
    run_script
    assert_rc0
    assert_not_called '^mount '
    assert_not_called '^stop '
    teardown
}

t_detached_spawn() {
    setup "default mode spawns detached handoff and returns"
    with_flag; with_rootfs
    KINDLING_DETACH=1; export KINDLING_DETACH
    run_script
    # Give the background job a moment to call the setsid stub.
    i=0; while [ $i -lt 20 ] && ! grep -q '^setsid' "$SB/stub.log"; do sleep 0.1 2>/dev/null || sleep 1; i=$((i + 1)); done
    assert_rc0
    assert_called "^setsid .*$SB/run/emergency.sh --handoff"
    assert_exists "$SB/run/emergency.sh"
    assert_not_called '^stop '
    teardown
}

t_log_rotation() {
    setup "log over cap is rotated"
    with_rootfs
    KINDLING_LOG_MAX=100; export KINDLING_LOG_MAX
    head -c 500 /dev/zero | tr '\0' x >"$SB/us/kindling/boot.log"
    run_script
    assert_rc0
    assert_exists "$SB/us/kindling/boot.log.old"
    sz="$(wc -c <"$SB/us/kindling/boot.log")"
    [ "$sz" -lt 200 ] && ok || bad "boot.log not rotated ($sz bytes)"
    unset KINDLING_LOG_MAX
    teardown
}

t_check_mode() {
    setup "--check: mount+verify+unmount, no services, no flag needed"
    with_rootfs
    run_script --check
    assert_rc0
    assert_called "^mount -t ext3 -o loop,rw,noatime $SB/us/kindling/rootfs.ext3 $SB/run/check-root"
    assert_called "^umount -d $SB/run/check-root"
    assert_not_called '^stop '
    assert_not_called '^chroot .*/etc/runit'
    assert_called "^chroot $SB/run/check-root /bin/sh -c exit 0"
    assert_called "^chroot $SB/run/check-root /usr/bin/kindling-launcher --version"
    assert_called "^e2fsck -p $SB/us/kindling/rootfs.ext3"
    assert_missing "$SB/us/kindling/boot.attempts"
    grep -q 'CHECK OK' "$SB/out" && ok || bad "no CHECK OK on stdout"
    teardown
    setup "--check reports failure"
    with_rootfs
    rm -f "$SB/tmpl/etc/runit/2"
    run_script --check
    assert_rc0
    assert_not_called '^stop '
    grep -q 'CHECK FAILED' "$SB/out" && ok || bad "no CHECK FAILED on stdout"
    teardown
}

t_host_scripts() {
    CURRENT="host scripts"
    for f in emergency.sh setup-first-time.sh backup-stock.sh extract-modules.sh; do
        if [ -f "$ROOT/scripts/$f" ]; then
            if sh -n "$ROOT/scripts/$f" 2>/dev/null; then ok; else bad "syntax error in $f"; fi
        else
            bad "missing scripts/$f"
        fi
    done
    if command -v shellcheck >/dev/null 2>&1; then
        if shellcheck -s sh "$ROOT"/scripts/*.sh "$HERE/run.sh"; then ok; else bad "shellcheck"; fi
    fi
}

t_setup_dry_run() {
    CURRENT="setup-first-time.sh --dry-run"
    out="$(KINDLE_IP=10.9.9.9 sh "$ROOT/scripts/setup-first-time.sh" --dry-run --rootfs "$SCRIPT" 2>&1)"; rc=$?
    [ $rc = 0 ] && ok || bad "rc=$rc: $out"
    echo "$out" | grep -q 'root@10.9.9.9' && ok || bad "KINDLE_IP not used"
    echo "$out" | grep -q '/mnt/us/emergency.sh' && ok || bad "does not install emergency.sh"
    echo "$out" | grep -q 'stock-backup.img' && ok || bad "no backup check"
    echo "$out" | grep -qi 'recovery' && ok || bad "no recovery instructions"
    out="$(sh "$ROOT/scripts/setup-first-time.sh" --dry-run --rootfs /nonexistent/rootfs.ext3 2>&1)"; rc=$?
    [ $rc != 0 ] && ok || bad "missing rootfs should fail"
}

t_backup_dry_run() {
    CURRENT="backup-stock.sh --dry-run"
    out="$(KINDLE_IP=10.9.9.9 sh "$ROOT/scripts/backup-stock.sh" --dry-run 2>&1)"; rc=$?
    [ $rc = 0 ] && ok || bad "rc=$rc: $out"
    echo "$out" | grep -q 'dd if=/dev/mmcblk0p1 of=/mnt/us/kindling/stock-backup.img' && ok || bad "no dd"
    echo "$out" | grep -q 'md5sum' && ok || bad "no md5 verify"
    echo "$out" | grep -q 'of=/dev/mmcblk0p1' && bad "WRITES p1!" || ok
}

t_extract_verify() {
    CURRENT="extract-modules.sh --verify-only"
    d="$(mktemp -d "${TMPDIR:-/tmp}/kindling-mods.XXXXXX")"
    m="$d/3.0.35-lab126"
    mkdir -p "$m/kernel/drivers"
    for k in mxc_epdc_eink mxc_epdc_fb cyttsp4_core g_ether ath6kl_sdio; do : >"$m/kernel/drivers/$k.ko"; done
    : >"$m/modules.dep"
    out="$(sh "$ROOT/scripts/extract-modules.sh" --verify-only --dest "$d" 2>&1)"; rc=$?
    [ $rc = 0 ] && ok || bad "complete tree should verify: $out"
    rm -f "$m/kernel/drivers/mxc_epdc_fb.ko"
    out="$(sh "$ROOT/scripts/extract-modules.sh" --verify-only --dest "$d" 2>&1)"; rc=$?
    [ $rc != 0 ] && ok || bad "missing mxc_epdc_fb.ko should fail"
    echo "$out" | grep -q 'mxc_epdc_fb' && ok || bad "report should name the missing module"
    out="$(sh "$ROOT/scripts/extract-modules.sh" --dry-run --dest "$d" 2>&1)"; rc=$?
    [ $rc = 0 ] && ok || bad "dry-run rc=$rc: $out"
    echo "$out" | grep -q 'tar -C /lib/modules -cf - ' && ok || bad "dry-run should show streamed tar"
    rm -rf "$d"
}

t_extract_from_image() {
    CURRENT="extract-modules.sh --from-image"
    MKE2FS="$(command -v mke2fs || echo /sbin/mke2fs)"
    if [ ! -x "$MKE2FS" ] || ! command -v debugfs >/dev/null 2>&1 && [ ! -x /sbin/debugfs ]; then
        echo "  (skipped: mke2fs/debugfs not available)"; return 0
    fi
    d="$(mktemp -d "${TMPDIR:-/tmp}/kindling-img.XXXXXX")"
    m="$d/src/lib/modules/3.0.35-lab126"
    mkdir -p "$m/kernel" "$d/src/lib/firmware/ath6k"
    for k in mxc_epdc_eink mxc_epdc_fb cyttsp4_core g_ether ath6kl_sdio; do echo x >"$m/kernel/$k.ko"; done
    echo x >"$m/modules.dep"; echo fw >"$d/src/lib/firmware/ath6k/fw.bin"
    if ! "$MKE2FS" -q -t ext3 -d "$d/src" "$d/p1.img" 8M >/dev/null 2>&1; then
        echo "  (skipped: mke2fs -d unsupported)"; rm -rf "$d"; return 0
    fi
    out="$(PATH="$PATH:/sbin:/usr/sbin" sh "$ROOT/scripts/extract-modules.sh" --from-image "$d/p1.img" --dest "$d/out/stock-modules" 2>&1)"; rc=$?
    [ $rc = 0 ] && ok || bad "rc=$rc: $out"
    [ -f "$d/out/stock-modules/3.0.35-lab126/kernel/mxc_epdc_fb.ko" ] && ok || bad "modules not at stock-modules/<kver>/"
    [ -f "$d/out/stock-firmware/lib/firmware/ath6k/fw.bin" ] && ok || bad "firmware not extracted"
    rm -rf "$d"
}

# ---- pending update (rootfs.ext3.new from scripts/deploy.sh) ----------------
with_update() {
    echo old >"$SB/us/kindling/rootfs.ext3"
    echo new >"$SB/us/kindling/rootfs.ext3.new"
}

t_update_applied() {
    setup "update: rootfs.ext3.new replaces rootfs.ext3 before mounting"
    with_flag; with_update
    run_script
    assert_rc0
    assert_content "$SB/us/kindling/rootfs.ext3" new
    assert_content "$SB/us/kindling/rootfs.ext3.old" old
    assert_missing "$SB/us/kindling/rootfs.ext3.new"
    assert_called "^mount -t ext3 -o loop,rw,noatime $SB/us/kindling/rootfs.ext3 $SB/run/root"
    assert_called "^chroot $SB/run/root /etc/runit/2"
    assert_log 'update applied'
    teardown
}

t_update_only_new() {
    setup "update: first deploy, only rootfs.ext3.new present"
    with_flag
    echo new >"$SB/us/kindling/rootfs.ext3.new"
    run_script
    assert_rc0
    assert_content "$SB/us/kindling/rootfs.ext3" new
    assert_missing "$SB/us/kindling/rootfs.ext3.new"
    assert_called '^mount .*loop'
    assert_called "^chroot $SB/run/root /etc/runit/1"
    teardown
}

t_update_bad_rolls_back() {
    setup "update: new image fails to mount -> rolled back, stock untouched"
    with_flag; with_update
    STUB_MOUNT_FAIL_LOOP=1; export STUB_MOUNT_FAIL_LOOP
    run_script
    assert_rc0
    assert_content "$SB/us/kindling/rootfs.ext3" old
    assert_content "$SB/us/kindling/rootfs.ext3.bad" new
    assert_missing "$SB/us/kindling/rootfs.ext3.new"
    assert_missing "$SB/us/kindling/rootfs.ext3.old"
    assert_not_called '^stop '
    assert_not_called '^chroot '
    assert_not_called '^reboot'
    assert_missing "$SB/us/kindling/boot.attempts"
    assert_log 'rolling back'
    teardown
    setup "update: new image lacks runit stages -> rolled back"
    with_flag; with_update
    rm -f "$SB/tmpl/etc/runit/1"
    run_script
    assert_rc0
    assert_content "$SB/us/kindling/rootfs.ext3" old
    assert_content "$SB/us/kindling/rootfs.ext3.bad" new
    assert_not_called '^stop '
    assert_not_called '^chroot '
    teardown
}

t_update_no_flag_untouched() {
    setup "update: no boot.flag -> nothing renamed"
    with_update
    run_script
    assert_rc0
    assert_content "$SB/us/kindling/rootfs.ext3" old
    assert_content "$SB/us/kindling/rootfs.ext3.new" new
    assert_not_called '^mount '
    teardown
}

t_update_check_mode() {
    setup "update: --check never renames"
    with_update
    run_script --check
    assert_rc0
    assert_content "$SB/us/kindling/rootfs.ext3" old
    assert_content "$SB/us/kindling/rootfs.ext3.new" new
    assert_missing "$SB/us/kindling/rootfs.ext3.old"
    grep -q 'pending update' "$SB/out" && ok || bad "no pending-update note on stdout"
    teardown
}

t_update_failure_after_stop_keeps_image() {
    setup "update: failure after services stopped does not roll back"
    with_flag; with_update
    STUB_STAGE1_FAIL=1; export STUB_STAGE1_FAIL
    run_script
    assert_rc0
    assert_content "$SB/us/kindling/rootfs.ext3" new
    assert_content "$SB/us/kindling/rootfs.ext3.old" old
    assert_called '^start '
    teardown
}

t_deploy_dry_run() {
    setup "deploy.sh --dry-run"
    : >"$SB/us/kindling/boot.flag"
    out="$(KINDLE_IP=10.9.8.7 sh "$ROOT/scripts/deploy.sh" --no-build --dry-run \
           --rootfs "$SB/us/kindling/boot.flag" 2>&1)"
    rc=$?
    [ "$rc" = 0 ] && ok || bad "deploy.sh --dry-run rc=$rc: $out"
    echo "$out" | grep -q 'root@10.9.8.7' && ok || bad "deploy.sh does not target KINDLE_IP"
    echo "$out" | grep -q 'rootfs.ext3.new.part' && ok || bad "deploy.sh does not upload to .part"
    echo "$out" | grep -q 'mv -f .*rootfs.ext3.new.part.* .*rootfs.ext3.new' && ok || bad "deploy.sh does not rename .part -> .new"
    echo "$out" | grep -q '/sbin/reboot\|reboot' && ok || bad "deploy.sh does not reboot"
    echo "$out" | grep -q "mnt/us/kindling/rootfs.ext3'* *$" && bad "deploy.sh writes the live image" || ok
    printf 'if then fi\n' >"$SB/broken.sh"
    out="$(EMERGENCY_SH="$SB/broken.sh" KINDLE_IP=10.9.8.7 sh "$ROOT/scripts/deploy.sh" --no-build --dry-run \
           --rootfs "$SB/us/kindling/boot.flag" 2>&1)"
    rc=$?
    [ "$rc" != 0 ] && ok || bad "deploy.sh pushed a switcher with a syntax error"
    echo "$out" | grep -q 'syntax error' && ok || bad "deploy.sh does not report the syntax error: $out"
    grep -q 'md5sum /mnt/us/emergency.sh.new' "$ROOT/scripts/deploy.sh" && ok || bad "deploy.sh does not verify the pushed switcher"
    teardown
}

# deploy.sh free space: stub ssh runs the "device" commands locally on a
# sandbox kindling dir; a stub stat -f reports STUB_FREE_KB, plus STUB_OLD_KB
# once rootfs.ext3.old is gone. Image 20 MiB -> needs 36864 KiB.
deploy_space() {  # FREE_KB OLD_KB [with_old]
    K="$SB/dkindling"; mkdir -p "$K" "$SB/dbin"
    [ "${3:-1}" = 1 ] && echo old >"$K/rootfs.ext3.old"
    head -c $((20 * 1024 * 1024)) /dev/zero >"$SB/img"
    cat >"$SB/dbin/stat" <<'STUB'
#!/bin/sh
if [ "$1" = -f ]; then
    kb=$STUB_FREE_KB
    [ -f "$DEPLOY_KDIR/rootfs.ext3.old" ] || kb=$((kb + STUB_OLD_KB))
    echo "$((kb / 4)) 4096"; exit 0
fi
for s in /usr/bin/stat /bin/stat; do [ -x "$s" ] && exec "$s" "$@"; done
exit 1
STUB
    chmod 755 "$SB/dbin/stat"
    PATH="$SB/dbin:$STUBS:$PATH" DEPLOY_KDIR="$K" STUB_FREE_KB="$1" STUB_OLD_KB="$2" KINDLE_IP=10.9.9.9 \
        sh "$ROOT/scripts/deploy.sh" --no-build --no-switcher --no-reboot --rootfs "$SB/img" >"$SB/out" 2>&1
    RC=$?
}

t_deploy_space() {
    setup "deploy.sh: short on space -> rootfs.ext3.old removed, upload goes ahead"
    deploy_space 30000 10000
    [ "$RC" = 0 ] && ok || bad "rc=$RC: $(tail -n 3 "$SB/out")"
    grep -q 'removing the previous image rootfs.ext3.old to make room' "$SB/out" && ok || bad "no removal message: $(cat "$SB/out")"
    assert_missing "$K/rootfs.ext3.old"
    assert_exists "$K/rootfs.ext3.new"
    grep -q 'could not read free space' "$SB/out" && bad "free space reported unknown" || ok
    teardown

    setup "deploy.sh: still short after removing .old -> abort, nothing uploaded"
    deploy_space 20000 10000
    [ "$RC" != 0 ] && ok || bad "expected failure: $(tail -n 3 "$SB/out")"
    grep -q 'not enough space' "$SB/out" && ok || bad "no space error: $(cat "$SB/out")"
    assert_missing "$K/rootfs.ext3.new"
    assert_missing "$K/rootfs.ext3.new.part"
    teardown

    setup "deploy.sh: room enough -> rootfs.ext3.old kept"
    deploy_space 100000 10000
    [ "$RC" = 0 ] && ok || bad "rc=$RC: $(tail -n 3 "$SB/out")"
    assert_exists "$K/rootfs.ext3.old"
    assert_exists "$K/rootfs.ext3.new"
    grep -q 'removing the previous image' "$SB/out" && bad "removed .old with room to spare" || ok
    teardown

    setup "deploy.sh: short, no .old -> abort"
    deploy_space 20000 0 0
    [ "$RC" != 0 ] && ok || bad "expected failure: $(tail -n 3 "$SB/out")"
    assert_missing "$K/rootfs.ext3.new"
    teardown
}

# ---- safety review fixes ---------------------------------------------------------


t_usb_escape_precheck() {
    for node in max77696-uic max77696-charger; do
        setup "USB escape: $node online=1 -> stock (precheck)"
        with_flag; with_rootfs
        usb_online max77696-uic 0; usb_online max77696-charger 0
        usb_online "$node" 1
        run_script
        assert_stayed_stock
        assert_not_called '^mount '
        assert_missing "$SB/run/attempted"
        assert_log 'USB/charger connected at boot'
        assert_not_called '^lipc-get-prop'
        teardown
    done
    setup "USB escape: both nodes 0 -> boots, powerd not asked"
    with_flag; with_rootfs
    usb_online max77696-uic 0; usb_online max77696-charger 0
    STUB_LIPC_CHARGING=1; export STUB_LIPC_CHARGING
    run_script
    assert_called '^chroot .*/etc/runit/2'
    assert_not_called '^lipc-get-prop'
    teardown
    setup "USB escape: opt-out file -> boots anyway"
    with_flag; with_rootfs
    usb_online max77696-uic 1
    : >"$SB/us/kindling/usb-escape.disabled"
    run_script
    assert_called '^chroot .*/etc/runit/2'
    teardown
}

t_usb_escape_lipc_fallback() {
    setup "USB escape: no sysfs nodes, powerd isCharging=1 -> stock"
    with_flag; with_rootfs
    STUB_LIPC_CHARGING=1; export STUB_LIPC_CHARGING
    run_script
    assert_stayed_stock
    assert_called '^lipc-get-prop com.lab126.powerd isCharging'
    teardown
    setup "USB escape: no sysfs nodes, powerd isCharging=0 -> boots"
    with_flag; with_rootfs
    run_script
    assert_called '^lipc-get-prop com.lab126.powerd isCharging'
    assert_called '^chroot .*/etc/runit/2'
    teardown
}

t_usb_escape_handoff() {
    setup "USB escape: plugged before handoff -> stock, nothing mounted"
    with_flag; with_rootfs
    usb_online max77696-uic 1
    run_script --handoff
    assert_stayed_stock
    assert_not_called '^mount '
    teardown
    setup "USB escape: plugged during the checks -> unmount, stock, no counter"
    with_flag; with_rootfs
    usb_online max77696-uic 0
    STUB_E2FSCK_TOUCH="$SB/sys/class/power_supply/max77696-uic/online"; export STUB_E2FSCK_TOUCH
    run_script
    assert_stayed_stock
    assert_called '^mount .*loop'
    assert_called "^umount -d $SB/run/root"
    assert_log 'staying on stock: USB'
    teardown
}

t_ota_stays_stock() {
    setup "OTA: /var/local/UPDATE_PWBIN -> stock"
    with_flag; with_rootfs
    : >"$SB/varlocal/UPDATE_PWBIN"
    run_script
    assert_stayed_stock
    assert_not_called '^mount '
    assert_log 'OTA pending'
    teardown
    setup "OTA: /mnt/us/update*.bin -> stock"
    with_flag; with_rootfs
    : >"$SB/us/update_kindle_5.12.3.bin"
    run_script
    assert_stayed_stock
    assert_not_called '^mount '
    teardown
    setup "OTA: ota-update job running -> stock"
    with_flag; with_rootfs
    STUB_OTA_RUNNING=1; export STUB_OTA_RUNNING
    run_script
    assert_stayed_stock
    assert_called '^status ota-update'
    teardown
    setup "OTA: running in handoff -> stock"
    with_flag; with_rootfs
    STUB_OTA_RUNNING=1; export STUB_OTA_RUNNING
    run_script --handoff
    assert_stayed_stock
    assert_not_called '^mount '
    teardown
    setup "OTA: UPDATE_PWBIN appears during the checks -> unmount, stock"
    with_flag; with_rootfs
    STUB_E2FSCK_TOUCH="$SB/varlocal/UPDATE_PWBIN"; export STUB_E2FSCK_TOUCH
    run_script
    assert_stayed_stock
    assert_called "^umount -d $SB/run/root"
    teardown
}

t_ota_bail_never_reboots() {
    setup "OTA started after stop + failure + framework dead -> no reboot -f"
    with_flag; with_rootfs
    STUB_OTA_AFTER_STOP="$SB/ota-running"; STUB_MOUNT_FAIL_BIND=/dev; STUB_FRAMEWORK_BACK=0
    export STUB_OTA_AFTER_STOP STUB_MOUNT_FAIL_BIND STUB_FRAMEWORK_BACK
    run_script
    assert_rc0
    assert_called '^start framework'
    assert_not_called '^reboot'
    assert_log 'NOT rebooting'
    teardown
}

t_e2fsck() {
    setup "e2fsck rc=4 -> stock, image not mounted"
    with_flag; with_rootfs
    STUB_E2FSCK_RC=4; export STUB_E2FSCK_RC
    run_script
    assert_stayed_stock
    assert_called "^e2fsck -p $SB/us/kindling/rootfs.ext3"
    assert_not_called '^mount '
    assert_log 'e2fsck reported uncorrectable errors'
    assert_called "^e2fsck -p .* E2FSCK_CONFIG=$SB/run/e2fsck.conf"
    grep -q 'broken_system_clock = 1' "$SB/e2fsck.conf.seen" 2>/dev/null && ok ||
        bad "e2fsck not run with broken_system_clock (RTC behind image timestamps -> rc 4)"
    teardown
    setup "e2fsck rc=8 on a fresh update -> rolled back"
    with_flag; with_update
    STUB_E2FSCK_RC=8; export STUB_E2FSCK_RC
    run_script
    assert_stayed_stock
    assert_content "$SB/us/kindling/rootfs.ext3" old
    assert_content "$SB/us/kindling/rootfs.ext3.bad" new
    assert_missing "$SB/us/kindling/update.trial"
    teardown
    setup "e2fsck rc=1 (fixed) -> boots"
    with_flag; with_rootfs
    STUB_E2FSCK_RC=1; export STUB_E2FSCK_RC
    run_script
    assert_called '^chroot .*/etc/runit/2'
    teardown
}

t_loop_devices() {
    setup "no free loop device -> stock, mount not attempted"
    with_flag; with_rootfs
    for n in 0 1 2; do mkdir -p "$SB/sys/block/loop$n/loop"; : >"$SB/sys/block/loop$n/loop/backing_file"; done
    run_script
    assert_stayed_stock
    assert_not_called '^mount '
    assert_log 'no free loop device'
    teardown
    setup "one loop device free -> boots"
    with_flag; with_rootfs
    for n in 0 2; do mkdir -p "$SB/sys/block/loop$n/loop"; : >"$SB/sys/block/loop$n/loop/backing_file"; done
    mkdir -p "$SB/sys/block/loop1"
    run_script
    assert_called '^mount .*loop'
    assert_called '^chroot .*/etc/runit/2'
    teardown
}

t_preflight() {
    for what in sh launcher; do
        setup "pre-flight exec fails ($what) -> stock, services untouched"
        with_flag; with_rootfs
        STUB_PREFLIGHT_FAIL=$what; export STUB_PREFLIGHT_FAIL
        run_script
        assert_stayed_stock
        assert_called "^umount -d $SB/run/root"
        assert_log 'pre-flight'
        teardown
    done
    setup "pre-flight runs before the counter and stop"
    with_flag; with_rootfs
    run_script
    assert_order '^chroot .* /bin/sh -c exit 0' '^stop framework'
    assert_order '^chroot .* /usr/bin/kindling-launcher --version' '^stop framework'
    assert_log 'pre-flight ok: kindling-launcher stub'
    teardown
    setup "--check reports pre-flight failure"
    with_rootfs
    STUB_PREFLIGHT_FAIL=sh; export STUB_PREFLIGHT_FAIL
    run_script --check
    assert_rc0
    grep -q 'CHECK FAILED: pre-flight' "$SB/out" && ok || bad "no CHECK FAILED on stdout"
    teardown
}

t_shutdown_poweroff() {
    setup "stage 3 recorded poweroff -> supervisor does poweroff -f after remount ro"
    with_flag; with_rootfs
    STUB_STAGE3_POWEROFF=1; export STUB_STAGE3_POWEROFF
    run_script
    assert_rc0
    assert_order "^umount -d $SB/run/root\$" "^mount -o remount,ro $SB/us\$"
    assert_order "^mount -o remount,ro $SB/us\$" '^poweroff -f'
    assert_not_called '^reboot'
    teardown
    setup "remount ro fails -> still reboots"
    with_flag; with_rootfs
    STUB_MOUNT_FAIL_REMOUNT=1; export STUB_MOUNT_FAIL_REMOUNT
    run_script
    assert_called '^reboot -f'
    assert_log 'remount,ro .* failed'
    teardown
    setup "base-us storage: remounted ro"
    with_flag; with_rootfs
    mkdir -p "$SB/base-us/kindling"
    : >"$SB/base-us/kindling/rootfs.ext3"; : >"$SB/base-us/kindling/boot.flag"
    echo "/dev/loop/0 $SB/base-us vfat rw 0 0" >"$SB/mounts"
    run_script
    assert_called "^mount -o remount,ro $SB/base-us\$"
    teardown
}

t_cleanup_leaks() {
    setup "bail after stage 1: chroot procs killed, all submounts unmounted in reverse"
    with_flag; with_rootfs
    STUB_STAGE1_MOUNTS="/run /tmp /dev/shm /mnt/us"; STUB_STAGE1_FAIL=1; STUB_TERM_IGNORED=1
    export STUB_STAGE1_MOUNTS STUB_STAGE1_FAIL STUB_TERM_IGNORED
    mkdir -p "$SB/proc/4242" "$SB/proc/4243"
    ln -s "$SB/run/root" "$SB/proc/4242/root"
    ln -s / "$SB/proc/4243/root"
    run_script
    assert_rc0
    assert_called '^kill -TERM 4242$'
    assert_called '^kill -KILL 4242$'
    assert_not_called '^kill .*4243'
    assert_order '^kill -TERM' "^umount $SB/run/root/mnt/us\$"
    assert_order "^umount $SB/run/root/mnt/us\$" "^umount $SB/run/root/dev/shm\$"
    assert_order "^umount $SB/run/root/dev/shm\$" "^umount $SB/run/root/tmp\$"
    assert_order "^umount $SB/run/root/tmp\$" "^umount $SB/run/root/run\$"
    assert_order "^umount $SB/run/root/run\$" "^umount $SB/run/root/mnt/storage\$"
    assert_order "^umount $SB/run/root/proc\$" "^umount -d $SB/run/root\$"
    assert_order "^umount -d $SB/run/root\$" '^start '
    assert_called '^hostname kindle$'
    assert_called '^start framework'
    teardown
    setup "loop submount (books image): umount -d frees the loop device"
    with_flag; with_rootfs
    STUB_STAGE1_FAIL=1; export STUB_STAGE1_FAIL
    # inside the root, storage and /mnt/us are stock's p4 loop (/dev/loop/0)
    printf '%s\n' "/dev/loop/0 $SB/run/root/mnt/storage vfat rw,noatime 0 0" \
        "/dev/loop/0 $SB/run/root/mnt/us vfat rw,noatime 0 0" \
        "/dev/loop/8 $SB/run/root/mnt/storage/documents vfat rw,noatime 0 0" >"$SB/mounts"
    run_script
    assert_rc0
    assert_called "^umount -d $SB/run/root/mnt/storage/documents\$"
    assert_not_called "^umount -l $SB/run/root/mnt/storage/documents"
    assert_called "^umount $SB/run/root/mnt/storage\$"
    assert_called "^umount $SB/run/root/mnt/us\$"
    assert_not_called "^umount -d $SB/run/root/mnt/storage\$"
    assert_not_called "^umount -d $SB/run/root/mnt/us\$"
    # (order not asserted: the seeded table is older than emergency.sh's own
    # storage bind, so it cannot show the real newest-first order)
    assert_order "^umount -d $SB/run/root/mnt/storage/documents\$" "^umount -d $SB/run/root\$"
    teardown
    setup "busy mounts fall back to lazy unmount"
    with_flag; with_rootfs
    STUB_STAGE1_MOUNTS="/run"; STUB_STAGE1_FAIL=1
    STUB_UMOUNT_FAIL="$SB/run/root*"
    export STUB_STAGE1_MOUNTS STUB_STAGE1_FAIL STUB_UMOUNT_FAIL
    run_script
    assert_rc0
    assert_called "^umount -l $SB/run/root/run\$"
    assert_called "^umount -l $SB/run/root/proc\$"
    assert_called "^umount -l $SB/run/root\$"
    assert_called '^start framework'
    assert_log "umount $SB/run/root/run failed, trying lazy"
    teardown
    setup "lazy unmount fails too -> warned, shutdown still completes"
    with_flag; with_rootfs
    STUB_UMOUNT_FAIL="$SB/run/root/proc"; STUB_UMOUNT_FAIL_LAZY="$SB/run/root/proc"
    export STUB_UMOUNT_FAIL STUB_UMOUNT_FAIL_LAZY
    run_script
    assert_rc0
    assert_log "WARN: could not unmount $SB/run/root/proc"
    assert_called "^umount -d $SB/run/root\$"
    assert_called '^reboot -f'
    teardown
}

t_uptime_guard() {
    setup "uptime guard: old-style stage 2 clears counter, dies after 10 s -> restored"
    with_flag; with_rootfs
    STUB_STAGE2_DELETES="$SB/us/kindling/boot.attempts"; STUB_STAGE2_UPTIME=110
    export STUB_STAGE2_DELETES STUB_STAGE2_UPTIME
    run_script
    assert_rc0
    assert_content "$SB/us/kindling/boot.attempts" 1
    assert_log 'stage 2 lived 10s'
    teardown
    setup "uptime guard: stage 2 lived 900 s -> counter left alone"
    with_flag; with_rootfs
    STUB_STAGE2_DELETES="$SB/us/kindling/boot.attempts"; STUB_STAGE2_UPTIME=1000
    export STUB_STAGE2_DELETES STUB_STAGE2_UPTIME
    run_script
    assert_rc0
    assert_missing "$SB/us/kindling/boot.attempts"
    teardown
    setup "uptime guard: stage 2 alive long, counter not cleared (no boot good) -> stays"
    with_flag; with_rootfs
    STUB_STAGE2_UPTIME=5000; export STUB_STAGE2_UPTIME
    run_script
    assert_content "$SB/us/kindling/boot.attempts" 1
    teardown
}

t_rollback_power_loss() {
    setup "power loss mid-rollback (.bad + .old only) -> .old restored and booted"
    with_flag
    echo bad >"$SB/us/kindling/rootfs.ext3.bad"
    echo old >"$SB/us/kindling/rootfs.ext3.old"
    run_script
    assert_rc0
    assert_content "$SB/us/kindling/rootfs.ext3" old
    assert_missing "$SB/us/kindling/rootfs.ext3.old"
    assert_called "^mount -t ext3 -o loop,rw,noatime $SB/us/kindling/rootfs.ext3 "
    assert_log 'restoring it'
    teardown
    setup "power loss mid-update (.old + .new only) -> .new applied"
    with_flag
    echo old >"$SB/us/kindling/rootfs.ext3.old"
    echo new >"$SB/us/kindling/rootfs.ext3.new"
    run_script
    assert_content "$SB/us/kindling/rootfs.ext3" new
    assert_content "$SB/us/kindling/rootfs.ext3.old" old
    teardown
}

t_update_trial() {
    setup "update trial: applied -> update.trial written, counter restarted"
    with_flag; with_update
    echo 2 >"$SB/us/kindling/boot.attempts"
    run_script
    assert_exists "$SB/us/kindling/update.trial"
    assert_content "$SB/us/kindling/boot.attempts" 1
    teardown
    setup "update trial: failed boot (attempts>=1) -> previous image restored"
    with_flag
    echo new >"$SB/us/kindling/rootfs.ext3"
    echo old >"$SB/us/kindling/rootfs.ext3.old"
    : >"$SB/us/kindling/update.trial"
    echo 1 >"$SB/us/kindling/boot.attempts"
    run_script
    assert_rc0
    assert_content "$SB/us/kindling/rootfs.ext3" old
    assert_content "$SB/us/kindling/rootfs.ext3.bad" new
    assert_missing "$SB/us/kindling/update.trial"
    assert_missing "$SB/us/kindling/rootfs.ext3.old"
    assert_content "$SB/us/kindling/boot.attempts" 2
    assert_log 'update trial failed'
    teardown
    setup "update trial: counter cleared (boot good) -> nothing rolled back"
    with_flag
    echo new >"$SB/us/kindling/rootfs.ext3"
    echo old >"$SB/us/kindling/rootfs.ext3.old"
    : >"$SB/us/kindling/update.trial"
    run_script
    assert_content "$SB/us/kindling/rootfs.ext3" new
    assert_exists "$SB/us/kindling/update.trial"
    teardown
    setup "update trial: failed trial + newer .new waiting -> rollback, then apply .new"
    with_flag
    echo bad >"$SB/us/kindling/rootfs.ext3"
    echo good >"$SB/us/kindling/rootfs.ext3.old"
    echo newer >"$SB/us/kindling/rootfs.ext3.new"
    : >"$SB/us/kindling/update.trial"
    echo 1 >"$SB/us/kindling/boot.attempts"
    run_script
    assert_content "$SB/us/kindling/rootfs.ext3" newer
    assert_content "$SB/us/kindling/rootfs.ext3.old" good
    assert_content "$SB/us/kindling/rootfs.ext3.bad" bad
    assert_exists "$SB/us/kindling/update.trial"
    teardown
    setup "update trial: --check never rolls back"
    echo new >"$SB/us/kindling/rootfs.ext3"
    echo old >"$SB/us/kindling/rootfs.ext3.old"
    : >"$SB/us/kindling/update.trial"
    echo 1 >"$SB/us/kindling/boot.attempts"
    run_script --check
    assert_content "$SB/us/kindling/rootfs.ext3" new
    assert_exists "$SB/us/kindling/update.trial"
    teardown
}

t_stock_leftovers() {
    setup "x job still running after stop -> Xorg left alone, wpa_supplicant killed"
    with_flag; with_rootfs
    STUB_X_RUNNING=1; export STUB_X_RUNNING
    run_script
    assert_called '^killall -q wpa_supplicant$'
    assert_not_called '^killall .*Xorg'
    assert_log 'x job not stopped'
    teardown
}

t_runit_overlay() {
    CURRENT="runit overlay scripts"
    O="$ROOT/board/kindle/pw2/rootfs-overlay"
    for f in etc/runit/1 etc/runit/2 etc/runit/3 sbin/kindling-shutdown sbin/init; do
        if sh -n "$O/$f" 2>/dev/null; then ok; else bad "syntax error in $f"; fi
    done
    grep -q 'rm .*boot.attempts' "$O/etc/runit/2" && bad "runit/2 still touches boot.attempts" || ok
    grep -q 'KINDLING_SUPERVISED' "$O/etc/runit/3" && ok || bad "runit/3 ignores KINDLING_SUPERVISED"
}

t_stage3_supervised() {
    # runit/3 sets its own PATH (stubs don't apply): if it ever took the
    # unsupervised path it would run the real swapoff/mount/reboot. Never as root.
    if [ "$(id -u)" = 0 ]; then echo "  (skipped as root)"; return 0; fi
    setup "runit/3 under the switcher: stops services and returns (no reboot)"
    # shellcheck disable=SC2086
    PATH="$STUBS:$PATH" KINDLING_SUPERVISED=1 $TEST_SH "$ROOT/board/kindle/pw2/rootfs-overlay/etc/runit/3" >"$SB/out" 2>&1
    RC=$?
    assert_rc0
    grep -q 'kindling: reboot -f\|kindling: poweroff -f' "$SB/out" && bad "stage 3 tried to reboot itself" || ok
    grep -q 'boot switcher unmounts' "$SB/out" && ok || bad "stage 3 did not return to the switcher"
    teardown
}

t_logkeeper() {
    setup "kindling-logkeeper --once: caps the tmpfs log, writes a short tail to p4"
    LK="$ROOT/board/kindle/pw2/rootfs-overlay/usr/sbin/kindling-logkeeper"
    i=0; while [ $i -lt 3000 ]; do echo "service line $i"; i=$((i + 1)); done >"$SB/runsvdir.log"
    echo "stage 1 log" >"$SB/boot.log"
    # shellcheck disable=SC2086
    KINDLING_SVLOG="$SB/runsvdir.log" KINDLING_BOOTLOG="$SB/boot.log" \
        KINDLING_LASTLOG="$SB/us/kindling/last-boot.log" KINDLING_SVLOG_MAX=20000 \
        $TEST_SH "$LK" --once
    sz="$(wc -c <"$SB/runsvdir.log")"
    [ "$sz" -le 20000 ] && ok || bad "runsvdir.log not capped ($sz bytes)"
    grep -q 'service line 2999' "$SB/runsvdir.log" && ok || bad "cap dropped the newest lines"
    assert_exists "$SB/us/kindling/last-boot.log"
    n="$(wc -l <"$SB/us/kindling/last-boot.log")"
    [ "$n" -le 205 ] && ok || bad "last-boot.log has $n lines, expected a ~200-line tail"
    grep -q 'stage 1 log' "$SB/us/kindling/last-boot.log" && ok || bad "stage 1 log missing"
    grep -q 'service line 2999' "$SB/us/kindling/last-boot.log" && ok || bad "service tail missing"
    assert_missing "$SB/us/kindling/last-boot.log.tmp"
    teardown
}

echo "emergency.sh tests (shell: $TEST_SH)"
for t in t_flag_missing t_no_kindling_dir t_rootfs_missing t_mount_fails t_init_missing \
         t_stage2_not_exec t_fail_after_stop_bind t_fail_after_stop_stage1 t_restart_fails_reboots \
         t_attempts_exhausted t_attempts_garbage t_happy_path t_happy_path_stage2_clears \
         t_stage2_dies_fast t_base_us_preferred t_lock_prevents_retry t_detached_spawn \
         t_log_rotation t_check_mode t_host_scripts t_setup_dry_run t_backup_dry_run t_extract_verify \
         t_extract_from_image t_update_applied t_update_only_new t_update_bad_rolls_back \
         t_update_no_flag_untouched t_update_check_mode t_update_failure_after_stop_keeps_image \
         t_deploy_dry_run t_deploy_space t_usb_escape_precheck t_usb_escape_lipc_fallback t_usb_escape_handoff \
         t_ota_stays_stock t_ota_bail_never_reboots t_e2fsck t_loop_devices t_preflight \
         t_shutdown_poweroff t_cleanup_leaks t_uptime_guard t_rollback_power_loss t_update_trial \
         t_stock_leftovers t_runit_overlay t_stage3_supervised t_logkeeper; do
    before=$FAIL
    $t
    if [ "$FAIL" = "$before" ]; then echo "  ok   $t"; else echo "  FAIL $t"; fi
done

echo "passed assertions: $PASS, failed: $FAIL"

# The early boot hook (kindling-early.conf, emergency.sh --early, the
# install/uninstall scripts) has its own file; run it with the same shell.
export TEST_SH
EARLY_RC=0
sh "$HERE/early-boot.sh" || EARLY_RC=1
# The boot splash swap (install/uninstall-boot-splash.sh, the stock-splash
# restore preference) too.
SPLASH_RC=0
sh "$HERE/boot-splash.sh" || SPLASH_RC=1
# And its sibling, the low level screens swap (install/uninstall-p1-screens.sh).
SCREENS_RC=0
sh "$HERE/p1-screens.sh" || SCREENS_RC=1
# And the early boot logo swap (install/uninstall-wfm-splash.sh, the waveform FAT).
WFM_RC=0
sh "$HERE/wfm-splash.sh" || WFM_RC=1
[ "$FAIL" = 0 ] && [ "$EARLY_RC" = 0 ] && [ "$SPLASH_RC" = 0 ] && [ "$SCREENS_RC" = 0 ] && [ "$WFM_RC" = 0 ]
