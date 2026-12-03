#!/bin/sh
# shellcheck shell=sh
#
# Host tests for the early boot logo swap (the waveform FAT's splash.raw.gz):
#   * tools/wfm-splash/wfm-splash.py: the exact format (786432 bytes, 768
#     stride, white padding, Amazon's gzip header), deterministic output,
#     the PNG round trip, bad inputs;
#   * scripts/install-wfm-splash.sh / uninstall-wfm-splash.sh against a fake
#     device (stock root, a fake /dev/mmcblk0 with the FAT's boot sector at
#     byte 29626368, fake sysfs) through the stub ssh and tests/scripts/
#     stubs-wfm (losetup, vfat mount = a directory): install, idempotency,
#     both backups (device + host) made once and never overwritten, every
#     refusal (not stock, OTA, display job, mounted, attached, boot sector,
#     layout, no free loop, wrong offset, unknown original, ours without a
#     backup), the cleanup trap (umount + losetup -d on failure and on a
#     dropped session), --check-only, --dry-run, via chroot (Code Kindling);
#   * the loops as on the device (2026-12-03): stock /dev/loop/N nodes 0-16
#     on a tmpfs /dev, loop0-8 all bound, busybox `losetup -f` naming a
#     /dev/loop0 that doesn't exist and `losetup -a` printing nothing, loopN
#     created on demand: the scripts pick /dev/loop/9 themselves, mknod a
#     missing node (and remove it), refuse a bound candidate, a wrong
#     offset/size after the attach, no "7 loop" in /proc/devices, a missing
#     node on a non-tmpfs /dev, and never detach a loop they didn't attach;
#     uninstall from the device backup, the host copy or --from;
#   * the fake disk never changes (no raw write), dd only ever reads it.
# The Kindle is never touched.
#
# Usage: tests/scripts/wfm-splash.sh     (TEST_SH=dash to pick the shell)

# shellcheck source=tests/scripts/harness.sh
. "$(cd "$(dirname "$0")" && pwd)/harness.sh"

INSTALL="$ROOT/scripts/install-wfm-splash.sh"
UNINSTALL="$ROOT/scripts/uninstall-wfm-splash.sh"
CONV="$ROOT/tools/wfm-splash/wfm-splash.py"
WSTUBS="$HERE/stubs-wfm"
OFF=29626368

md5() { md5sum <"$1" | cut -d' ' -f1; }

# mkpng OUT SEED [W H DEPTH CTYPE]: a real PNG (filter types mixed) via python3
mkpng() {
    python3 - "$@" <<'PY'
import struct, sys, zlib
out, seed = sys.argv[1], int(sys.argv[2])
w, h, depth, ctype = (int(x) for x in (sys.argv[3:7] if len(sys.argv) > 3 else (758, 1024, 8, 0)))
ch = {0: 1, 2: 3}[ctype]
bpp = ch * depth // 8
raw = b''
for y in range(h):
    row = bytes(((x * 7 + y * 3 + seed * 11) // 5) % 256 if (x // 37 + y // 41 + seed) % 3 else 255
                for x in range(w * bpp))
    raw += b'\x00' + row
def chunk(t, b):
    return struct.pack('>I', len(b)) + t + b + struct.pack('>I', zlib.crc32(t + b) & 0xffffffff)
open(out, 'wb').write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, depth, ctype, 0, 0, 0)) +
                      chunk(b'IDAT', zlib.compress(raw)) + chunk(b'IEND', b''))
PY
}

# ===========================================================================
# The converter
# ===========================================================================
t_converter() {
    setup "wfm-splash.py: format, padding, header, determinism, round trip"
    mkpng "$SB/a.png" 1
    python3 "$CONV" to-raw "$SB/a.png" "$SB/a.raw.gz" >/dev/null && ok || bad "to-raw failed"
    python3 - "$SB/a.png" "$SB/a.raw.gz" >"$SB/py.out" 2>&1 <<'PY'
import gzip, struct, sys, zlib
sys.path.insert(0, '')
png, gz = sys.argv[1], sys.argv[2]
g = open(gz, 'rb').read()
assert g[:10] == b'\x1f\x8b\x08\x00\x00\x00\x00\x00\x02\x03', g[:10].hex()
raw = gzip.decompress(g)
assert len(raw) == 786432, len(raw)
# the source pixels, decoded independently (filter 0 only: mkpng writes those)
d = open(png, 'rb').read()
idat = b''; p = 8
while p < len(d):
    n, t = struct.unpack('>I4s', d[p:p + 8])
    if t == b'IDAT': idat += d[p + 8:p + 8 + n]
    p += 12 + n
px = zlib.decompress(idat)
for y in (0, 1, 511, 1023):
    src = px[y * 759 + 1:(y + 1) * 759]
    assert raw[y * 768:y * 768 + 758] == src, 'row %d' % y
    assert raw[y * 768 + 758:(y + 1) * 768] == b'\xff' * 10, 'padding row %d' % y
assert all(raw[y * 768 + 758:(y + 1) * 768] == b'\xff' * 10 for y in range(1024))
print('ok')
PY
    grep -q '^ok$' "$SB/py.out" && ok || bad "format check: $(cat "$SB/py.out")"
    python3 "$CONV" to-raw "$SB/a.png" "$SB/b.raw.gz" >/dev/null
    [ "$(md5 "$SB/a.raw.gz")" = "$(md5 "$SB/b.raw.gz")" ] && ok || bad "to-raw is not deterministic"
    python3 "$CONV" to-png "$SB/a.raw.gz" "$SB/rt.png" >/dev/null && ok || bad "to-png failed"
    python3 "$CONV" compare "$SB/a.png" "$SB/rt.png" >/dev/null && ok || bad "round trip differs: $(python3 "$CONV" compare "$SB/a.png" "$SB/rt.png")"
    ( . "$ROOT/scripts/lib/boot-splash.sh"; png_check "$SB/rt.png" >/dev/null) && ok || bad "round-trip PNG fails png_check"
    python3 "$CONV" to-png "$SB/a.raw.gz" "$SB/full.png" --full >/dev/null
    python3 "$CONV" compare "$SB/a.png" "$SB/full.png" >/dev/null && bad "--full should be 768 wide" || ok
    python3 "$CONV" check "$SB/a.raw.gz" | grep -q "^ok $(md5 "$SB/a.raw.gz") " && ok || bad "check output"
    teardown

    setup "wfm-splash.py: bad inputs are refused"
    mkpng "$SB/rgb.png" 1 758 1024 8 2
    mkpng "$SB/small.png" 1 506 38 8 0
    mkpng "$SB/ok.png" 2
    head -c 3000 "$SB/ok.png" >"$SB/trunc.png"
    for f in rgb small trunc; do
        python3 "$CONV" to-raw "$SB/$f.png" "$SB/$f.raw.gz" >"$SB/out" 2>&1 && bad "$f.png accepted" || ok
        assert_missing "$SB/$f.raw.gz"
    done
    grep -q 'not an 8-bit grayscale' "$SB/out" 2>/dev/null || python3 "$CONV" to-raw "$SB/rgb.png" "$SB/x" 2>&1 | grep -q 'not an 8-bit grayscale' && ok || bad "rgb message"
    python3 - "$SB" <<'PY'
import gzip, sys
d = sys.argv[1]
open(d + '/short.raw.gz', 'wb').write(gzip.compress(b'\xff' * 786431, mtime=0))
open(d + '/long.raw.gz', 'wb').write(gzip.compress(b'\xff' * 786433, mtime=0))
g = gzip.compress(b'\xff' * 786432, mtime=0)
open(d + '/trail.raw.gz', 'wb').write(g + b'junk')
open(d + '/cut.raw.gz', 'wb').write(g[:-6])
open(d + '/notgz.raw.gz', 'wb').write(b'\xff' * 1000)
PY
    for f in short long trail cut notgz; do
        python3 "$CONV" check "$SB/$f.raw.gz" >/dev/null 2>&1 && bad "$f.raw.gz passes check" || ok
    done
    teardown
}

# ===========================================================================
# The fake device
# ===========================================================================
wsetup() {
    setup "$1"
    unset STUB_LOSETUP_FAIL STUB_LOSETUP_SLIP STUB_LOSETUP_SIZE STUB_LOSETUP_DETACH_FAIL STUB_LOSETUP_QUERY_BUSY \
          STUB_MKNOD_FAIL STUB_WFM_MOUNT_FAIL STUB_WFM_MOUNT_HUP STUB_WFM_UMOUNT_FAIL STUB_DISPLAY_RUNNING WFM_VIA DRY_RUN
    D="$SB/root"
    K="$D/mnt/base-us/kindling"
    F="$SB/fat"
    mkdir -p "$D/etc/upstart" "$D/var/tmp" "$D/dev/loop" "$D/sys/block/mmcblk0/mmcblk0p1" "$K" \
             "$D/opt/amazon/low_level_screens" "$F/images" "$F/waveform_to_use" "$SB/loops"
    # As on stock: /tmp is an ABSOLUTE link to /var/tmp (the /var tmpfs).
    ln -s "$D/var/tmp" "$D/tmp"
    echo 'start on battery_ready and loaded_touch' >"$D/etc/upstart/system_setup.conf"
    printf 'rootfs / rootfs rw 0 0\n/dev/root / ext3 ro,noatime 0 0\ntmpfs /dev tmpfs rw,relatime,mode=755 0 0\n/dev/loop/0 /mnt/base-us vfat rw 0 0\n' >"$D/mounts"
    echo 65536 >"$D/sys/block/mmcblk0/mmcblk0p1/start"
    mkdir -p "$D/proc"
    printf 'Character devices:\n  1 mem\n  5 /dev/tty\n\nBlock devices:\n  1 ramdisk\n259 blkext\n  7 loop\n  8 sd\n179 mmc\n' >"$D/proc/devices"
    # The disk: kernels and p1 stand-ins around the FAT's boot sector.
    python3 - "$D/dev/mmcblk0" <<'PY'
import sys
sys.path.insert(0, '')
OFF, END = 29626368, 33554432
bs = bytearray(512)
head = bytes.fromhex('eb58906d6b646f736673000004102000020000fc0ef8000020004000000000000000000001000000000000000200000001000600000000000000000000000000000029')
bs[0:len(head)] = head
bs[0x43:0x47] = bytes.fromhex('86c22e61')
bs[0x47:0x5a] = bytes.fromhex('20202020202020202020204641543332202020')
bs[510:512] = b'\x55\xaa'
with open(sys.argv[1], 'wb') as f:
    f.truncate(END + 65536)
    f.seek(0x41000); f.write(b'KERNEL' * 100)
    f.seek(OFF); f.write(bs); f.write(b'FATDATA' * 100)
    f.seek(END); f.write(b'P1-SUPERBLOCK' * 100)
PY
    DISK_MD5="$(md5 "$D/dev/mmcblk0")"
    echo $(( ($(wc -c <"$D/dev/mmcblk0")) / 512 )) >"$D/sys/block/mmcblk0/size"
    # The loops as on the device: stock nodes /dev/loop/0-16 (system.conf),
    # no /dev/loopN, and loop0-8 all bound.
    mkdir -p "$SB/nodes"
    i=0
    while [ $i -le 16 ]; do : >"$D/dev/loop/$i"; echo "7 $i" >"$SB/nodes/$i"; i=$((i + 1)); done
    bind_loop 0 /dev/mmcblk0p4 8192
    bind_loop 1 /mnt/base-us/kindling/rootfs.ext3 0
    for i in 2 3 4 5 6 7; do bind_loop $i "/mnt/base-us/system/stock$i.sqsh" 0; done
    bind_loop 8 /mnt/base-us/kindling/documents.img 0
    # The FAT's contents: Amazon's splash.raw.gz (a stand-in), the waveform.
    python3 -c "import gzip,sys; open(sys.argv[1],'wb').write(gzip.compress(bytes(range(256))*3072, mtime=0))" "$F/images/splash.raw.gz"
    echo reboot >"$F/images/reboot.raw.gz"
    echo wrf >"$F/waveform_to_use/320_TEST.wrf.gz"
    AMAZON_WFM_SPLASH_MD5="$(md5 "$F/images/splash.raw.gz")"
    # Our splash (source, device copy, p1 copy) and Amazon's p1 splash.
    mkpng "$SB/src.png" 3
    cp "$SB/src.png" "$K/splash.png"
    cp "$SB/src.png" "$D/opt/amazon/low_level_screens/splash.png"
    mkpng "$SB/amazon-p1.png" 9
    AMAZON_SPLASH_MD5="$(md5 "$SB/amazon-p1.png")"
    python3 "$CONV" to-raw "$SB/src.png" "$SB/ours.raw.gz" >/dev/null
    OURS="$(md5 "$SB/ours.raw.gz")"
    REMOTE_ROOT="$D"; REMOTE_MOUNTS="$D/mounts"; STUB_LOOP_STATE="$SB/loops"; STUB_LOOP_NODES="$SB/nodes"; STUB_WFM_FAT="$F"
    WFM_HOST_BACKUP="$SB/hostbak"
    export REMOTE_ROOT REMOTE_MOUNTS STUB_LOOP_STATE STUB_LOOP_NODES STUB_WFM_FAT WFM_HOST_BACKUP AMAZON_WFM_SPLASH_MD5 AMAZON_SPLASH_MD5
    LOOPS_BEFORE="$(loops_now)"
}
# bind_loop N FILE OFFSET: loopN bound by someone else (stock, Code Kindling)
bind_loop() {
    echo "$3 $2 rw" >"$SB/loops/$1"
    mkdir -p "$D/sys/block/loop$1/loop"
    echo "$3" >"$D/sys/block/loop$1/loop/offset"
    echo "$2" >"$D/sys/block/loop$1/loop/backing_file"
    echo 0 >"$D/sys/block/loop$1/loop/sizelimit"
    echo $((1000 + $1)) >"$D/sys/block/loop$1/size"
}
# the bound loops (stub state + sysfs) and the loop nodes, one line each
loops_now() {
    for f in "$SB/loops"/*; do [ -f "$f" ] && echo "state ${f##*/}: $(cat "$f")"; done
    for y in "$D"/sys/block/loop*; do
        [ -d "$y/loop" ] || [ "$(cat "$y/size" 2>/dev/null)" != 0 ] || continue
        echo "sysfs ${y##*/}: $(cat "$y/size" 2>/dev/null) $(cat "$y/loop/offset" 2>/dev/null) $(cat "$y/loop/backing_file" 2>/dev/null)"
    done
    for f in "$D"/dev/loop/*; do [ -e "$f" ] && echo "node ${f##*/}: $(cat "$SB/nodes/${f##*/}" 2>/dev/null)"; done
}
# ck_view: run as from Code Kindling. The ssh shell reaches the stock root as
# /proc/1/root: every entry there is the stock one, except tmp. Stock's /tmp
# is an absolute link to /var/tmp, and seen through /proc/1/root that link
# resolves in Code Kindling's own root ($SB/ck), not in the stock /var/tmp
# the chroot sees (the bug seen on the device).
ck_view() {
    mkdir -p "$D/proc/1/root" "$SB/ck/var/tmp"
    for e in "$D"/*; do
        case "${e##*/}" in proc|tmp) continue ;; esac
        ln -s "$e" "$D/proc/1/root/${e##*/}"
    done
    ln -s "$SB/ck/var/tmp" "$D/proc/1/root/tmp"
    WFM_VIA=chroot; STUB_WFM_CHROOT="$D"; export WFM_VIA STUB_WFM_CHROOT
}
# nothing of ours left in either tmp (the stock one, Code Kindling's)
tmp_clean() {
    _l="$(ls -A "$D/var/tmp" "$SB/ck/var/tmp" 2>/dev/null | grep -v ':$' | grep -v '^$' | grep -vx 'kindling-wfm-splash\.remote\.out')"
    [ -z "$_l" ] && ok || bad "left in tmp: $(printf '%s' "$_l" | tr '\n' ' ')"
}
wteardown() {
    unset REMOTE_ROOT REMOTE_MOUNTS STUB_LOOP_STATE STUB_LOOP_NODES STUB_WFM_FAT WFM_HOST_BACKUP AMAZON_WFM_SPLASH_MD5 \
          AMAZON_SPLASH_MD5 WFM_VIA STUB_WFM_CHROOT
    teardown
}
run_host() {
    # shellcheck disable=SC2086
    PATH="$WSTUBS:$STUBS:$PATH" KINDLE_IP=10.9.9.9 $TEST_SH "$@" >"$SB/out" 2>&1
    RC=$?
}
assert_out()     { grep -q -- "$1" "$SB/out" && ok || bad "output lacks '$1': $(tail -n 4 "$SB/out")"; }
assert_not_out() { grep -q -- "$1" "$SB/out" && bad "output has '$1': $(grep -- "$1" "$SB/out" | head -n 1)" || ok; }
assert_rc_fail() { [ "$RC" != 0 ] && ok || bad "expected failure, got rc 0: $(tail -n 3 "$SB/out")"; }
assert_md5()     { [ "$(md5 "$1" 2>/dev/null)" = "$2" ] && ok || bad "$1 has md5 '$(md5 "$1" 2>/dev/null)', expected $2"; }
fat_is()         { assert_md5 "$F/images/splash.raw.gz" "$1"; }
fat_md5()        { cat "$F/images/splash.raw.gz" 2>/dev/null | md5sum | cut -d' ' -f1; }
# released: the loops exactly as before (ours detached, nobody else's
# touched, no node left behind), no vfat mount, no mount point, no temp file,
# the disk unchanged, dd never pointed at a device for writing, no facts
# buffer left in the stock tmp
released() {
    _n="$(loops_now)"
    [ "$_n" = "$LOOPS_BEFORE" ] && ok || bad "loops differ from before: $(printf '%s\n' "$_n" | grep -vxF "$LOOPS_BEFORE" | tr '\n' ';') missing: $(printf '%s\n' "$LOOPS_BEFORE" | grep -vxF "$_n" | tr '\n' ';')"
    grep '^losetup -d' "$SB/stub.log" | grep -v '/dev/loop/\(9\|[1-9][0-9]\)$' && bad "losetup -d on a loop below 9" || ok
    [ -e "$D/var/tmp/kindling-wfm-splash.remote.out.facts" ] && bad "facts buffer left in /var/tmp" || ok
    grep ' vfat ' "$D/mounts" | grep -qv '/mnt/base-us' && bad "vfat still mounted: $(grep ' vfat ' "$D/mounts")" || ok
    [ -e "$D/tmp/kindling-wfm.mnt" ] && bad "mount point left: $(ls -ld "$D/tmp/kindling-wfm.mnt")" || ok
    [ -e "$F/images/splash.raw.gz.kindling-tmp" ] && [ ! -d "$F/images/splash.raw.gz.kindling-tmp" ] &&
        bad "temp file left in the FAT" || ok
    assert_md5 "$D/dev/mmcblk0" "$DISK_MD5"
    grep '^dd ' "$SB/stub.log" | grep -q 'of=[^ ]*/dev/' && bad "dd wrote to a device: $(grep '^dd ' "$SB/stub.log")" || ok
}
no_upload() { [ -e "$D/tmp/kindling-wfm-splash.upload" ] && bad "upload left in /tmp" || ok; }
installed() {
    fat_is "$OURS"
    assert_md5 "$K/wfm-backup/splash.raw.gz.amazon" "$AMAZON_WFM_SPLASH_MD5"
    assert_md5 "$SB/hostbak/splash.raw.gz.amazon" "$AMAZON_WFM_SPLASH_MD5"
    released
    no_upload
}

# ===========================================================================
# install-wfm-splash.sh
# ===========================================================================
t_install() {
    wsetup "install: --png -> backups (device, host, region), ours in the FAT, all released"
    run_host "$INSTALL" --png "$SB/src.png"
    assert_rc0
    installed
    assert_out 'backed up the FAT'
    assert_out 'region backup'
    [ "$(wc -c <"$K/wfm-backup/wfm-region-0x1c41000.img" | tr -d ' ')" = 3928064 ] && ok || bad "region backup size"
    cmp -s "$K/wfm-backup/wfm-region-0x1c41000.img" "$SB/hostbak/wfm-region-0x1c41000.img" && ok || bad "host region copy differs"
    # the region backup is exactly bytes 29626368..33554431 of the disk
    tail -c +$((OFF + 1)) "$D/dev/mmcblk0" | head -c 3928064 | cmp -s - "$K/wfm-backup/wfm-region-0x1c41000.img" && ok ||
        bad "region backup is not the region"
    assert_called '^dd if=.*/dev/mmcblk0 of=.*wfm-region-0x1c41000.img.tmp bs=1024 skip=28932 count=3836$'
    [ "$(grep -c '^dd ' "$SB/stub.log")" = 1 ] && ok || bad "dd ran $(grep -c '^dd ' "$SB/stub.log") times"
    assert_called "^losetup -r -o $OFF $D/dev/loop/9 $D/dev/mmcblk0\$"
    assert_called "^losetup -o $OFF $D/dev/loop/9 $D/dev/mmcblk0\$"
    assert_not_called '^losetup -[fa]'
    assert_not_called '^mknod'
    assert_not_called "^losetup .*/dev/loop/[0-8]\$"
    assert_called '^mount -t vfat -o rw,noatime'
    assert_called '^losetup -d'
    assert_order "^losetup -o $OFF" '^mount -t vfat -o rw'
    assert_not_called 'wfm_mount\|wfm_umount\|wfm_erase\|mkdosfs'
    # rw only once, after the backups were fetched (the host copy existed by then)
    [ "$(grep -c "^losetup -o $OFF" "$SB/stub.log")" = 1 ] && ok || bad "rw attach count"
    assert_out 'Installed our splash'
    # Again: identical -> no rw attach, no upload (idempotent).
    : >"$SB/stub.log"
    run_host "$INSTALL" --png "$SB/src.png"
    assert_rc0
    assert_out 'already installed'
    assert_not_called "^losetup -o $OFF"
    assert_not_called '^ssh cat >'
    assert_not_called '^dd '
    installed
    wteardown

    wsetup "install: default source = the device's kindling/splash.png"
    run_host "$INSTALL"
    assert_rc0
    assert_out 'source: root@10.9.9.9:/mnt/base-us/kindling/splash.png'
    installed
    wteardown

    wsetup "install: only /mnt/us/kindling on the user storage -> backups there"
    mkdir -p "$D/mnt/us"; mv "$K" "$D/mnt/us/kindling"; rmdir "$D/mnt/base-us"; K="$D/mnt/us/kindling"
    run_host "$INSTALL" --png "$SB/src.png"
    assert_rc0
    installed
    wteardown

    wsetup "install: from Code Kindling (stock root via chroot /proc/1/root, stock /tmp a link)"
    ck_view
    run_host "$INSTALL"
    assert_rc0
    assert_out 'chroot /proc/1/root'
    assert_called "^ssh cat > '$D/proc/1/root/var/tmp/kindling-wfm-splash.upload'"
    installed
    tmp_clean
    # --check-only (read-only) from Code Kindling too
    run_host "$INSTALL" --check-only
    assert_rc0
    assert_out 'already installed'
    released
    tmp_clean
    wteardown

    wsetup "install: --dry-run runs nothing"
    run_host "$INSTALL" --dry-run --png "$SB/src.png"
    assert_rc0
    assert_not_called '^ssh'
    assert_not_called '^losetup'
    fat_is "$AMAZON_WFM_SPLASH_MD5"
    assert_out "md5 $AMAZON_WFM_SPLASH_MD5 -> $OURS"
    assert_out 'dd if=/dev/mmcblk0 bs=1024 skip=28932 count=3836'
    assert_out "losetup -o $OFF"
    assert_missing "$K/wfm-backup"
    wteardown

    wsetup "install: --check-only looks read-only, changes nothing"
    run_host "$INSTALL" --check-only --png "$SB/src.png"
    assert_rc0
    assert_out 'check only: would install'
    assert_called "^losetup -r -o $OFF"
    assert_not_called "^losetup -o $OFF"
    assert_called '^mount -t vfat -o ro,noatime'
    assert_not_called '^mount -t vfat -o rw'
    assert_not_called '^ssh cat >'
    assert_not_called '^dd '
    fat_is "$AMAZON_WFM_SPLASH_MD5"
    assert_missing "$K/wfm-backup"
    released
    wteardown

    wsetup "install: leftover temp file in the FAT -> warned, removed"
    echo half >"$F/images/splash.raw.gz.kindling-tmp"
    run_host "$INSTALL" --png "$SB/src.png"
    assert_rc0
    assert_out 'leftover'
    installed
    wteardown

    wsetup "install: p1's splash.png differs from the source -> warned"
    mkpng "$D/opt/amazon/low_level_screens/splash.png" 5
    run_host "$INSTALL" --png "$SB/src.png"
    assert_rc0
    assert_out "p1's splash.png (md5 .*) is not this PNG"
    wteardown

    wsetup "install: --no-region-backup -> no dd"
    run_host "$INSTALL" --png "$SB/src.png" --no-region-backup
    assert_rc0
    assert_not_called '^dd '
    assert_missing "$K/wfm-backup/wfm-region-0x1c41000.img"
    installed
    wteardown

    if command -v gcc >/dev/null 2>&1 && command -v make >/dev/null 2>&1; then
        wsetup "install: --render builds kindling-splash on the host"
        run_host "$INSTALL" --check-only --render
        assert_rc0
        assert_out 'rendered on the host'
        assert_out 'check only: would install'
        wteardown
    fi
}

t_install_backups() {
    wsetup "install: device backups present -> kept as they are (never overwritten), no dd"
    mkdir -p "$K/wfm-backup"
    cp "$F/images/splash.raw.gz" "$K/wfm-backup/splash.raw.gz.amazon"
    head -c 3928064 /dev/zero >"$K/wfm-backup/wfm-region-0x1c41000.img"
    touch -d '2021-12-03 06:37' "$K/wfm-backup/splash.raw.gz.amazon"
    st="$(ls -l --time-style=+%s "$K/wfm-backup/")"
    run_host "$INSTALL" --png "$SB/src.png"
    assert_rc0
    assert_not_called '^dd '
    assert_not_out 'backed up the FAT'
    [ "$(ls -l --time-style=+%s "$K/wfm-backup/")" = "$st" ] && ok || bad "device backups were rewritten"
    installed
    wteardown

    wsetup "install: a host copy with other content -> kept, the device's saved next to it"
    mkdir -p "$SB/hostbak"; echo other >"$SB/hostbak/splash.raw.gz.amazon"
    run_host "$INSTALL" --png "$SB/src.png"
    assert_rc0
    assert_content "$SB/hostbak/splash.raw.gz.amazon" other
    assert_md5 "$SB/hostbak/splash.raw.gz.amazon.$AMAZON_WFM_SPLASH_MD5" "$AMAZON_WFM_SPLASH_MD5"
    fat_is "$OURS"
    wteardown

    wsetup "install: a new splash later -> replaced, backups never overwritten"
    run_host "$INSTALL" --png "$SB/src.png"
    mkpng "$SB/v2.png" 4
    python3 "$CONV" to-raw "$SB/v2.png" "$SB/v2.raw.gz" >/dev/null
    : >"$SB/stub.log"
    run_host "$INSTALL" --png "$SB/v2.png"
    assert_rc0
    fat_is "$(md5 "$SB/v2.raw.gz")"
    assert_md5 "$K/wfm-backup/splash.raw.gz.amazon" "$AMAZON_WFM_SPLASH_MD5"
    assert_not_called '^dd '
    assert_not_out 'backed up the FAT'
    released
    wteardown

    wsetup "install: a non-Amazon device backup -> warned, kept as it is"
    mkdir -p "$K/wfm-backup"; echo older >"$K/wfm-backup/splash.raw.gz.amazon"
    run_host "$INSTALL" --png "$SB/src.png" --no-region-backup
    assert_rc0
    assert_out "is not Amazon's known file"
    assert_content "$K/wfm-backup/splash.raw.gz.amazon" older
    fat_is "$OURS"
    wteardown
}

t_install_refusals() {
    # refuse NAME SETUP-CODE EXPECTED-MESSAGE [CLEANUP-CODE]
    refuse() {
        wsetup "install: $1 -> refused, nothing changed"
        eval "$2"
        fat_before="$(fat_md5)"
        run_host "$INSTALL" --png "$SB/src.png"
        assert_rc_fail
        assert_out "$3"
        assert_not_called "^losetup -o $OFF"
        assert_not_called '^mount -t vfat -o rw'
        assert_not_called '^dd '
        [ "$(fat_md5)" = "$fat_before" ] && ok || bad "the FAT's splash.raw.gz changed"
        eval "${4:-}"
        assert_missing "$K/wfm-backup/splash.raw.gz.amazon"
        released
        no_upload
        wteardown
    }
    refuse "not stock" 'rm -f "$D/etc/upstart/system_setup.conf"' 'no stock root'
    refuse "OTA running" 'STUB_OTA_RUNNING=1; export STUB_OTA_RUNNING' 'OTA update is running'
    refuse "display job running" 'STUB_DISPLAY_RUNNING=1; export STUB_DISPLAY_RUNNING' 'display job is running'
    refuse "Amazon's /mnt/wfm mounted" 'echo "/dev/loop/1 /mnt/wfm vfat rw 0 0" >>"$D/mounts"' 'mounted right now: /dev/loop/1:/mnt/wfm' \
        'sed -i "/mnt\/wfm/d" "$D/mounts"'
    refuse "a loop already attached at the offset" \
        'PATH="$WSTUBS:$PATH" losetup -o $OFF "$D/dev/loop/12" "$D/dev/mmcblk0"; : >"$SB/stub.log"' 'already attached at byte 29626368: loop12' \
        'PATH="$WSTUBS:$PATH" losetup -d "$D/dev/loop/12"; sed -i "/^losetup -d/d" "$SB/stub.log"'
    refuse "boot sector not the FAT" \
        'printf "XX" | dd of="$D/dev/mmcblk0" bs=1 seek=$((OFF + 3)) conv=notrunc 2>/dev/null; DISK_MD5="$(md5 "$D/dev/mmcblk0")"' 'not the waveform FAT'
    refuse "boot sector with another size" \
        'printf "\375" | dd of="$D/dev/mmcblk0" bs=1 seek=$((OFF + 19)) conv=notrunc 2>/dev/null; DISK_MD5="$(md5 "$D/dev/mmcblk0")"' 'not the expected mkdosfs FAT32'
    refuse "no 55aa" \
        'printf "\000" | dd of="$D/dev/mmcblk0" bs=1 seek=$((OFF + 510)) conv=notrunc 2>/dev/null; DISK_MD5="$(md5 "$D/dev/mmcblk0")"' 'no 55aa'
    refuse "p1 elsewhere" 'echo 65537 >"$D/sys/block/mmcblk0/mmcblk0p1/start"' 'p1 does not start at byte 33554432'
    refuse "no free loop (9-63 bound too)" \
        'i=9; while [ $i -le 63 ]; do bind_loop $i /mnt/base-us/x$i.img 0; i=$((i + 1)); done; LOOPS_BEFORE="$(loops_now)"' \
        'no free loop device on the device: loop9-loop63 are all bound'
    refuse "/proc/devices without loop" 'sed -i "/ loop$/d" "$D/proc/devices"' "lists no '7 loop'"
    refuse "candidate node missing, /dev not a tmpfs" \
        'rm -f "$D/dev/loop/9"; sed -i "s#^tmpfs /dev tmpfs#/dev/root /dev ext3#" "$D/mounts"; LOOPS_BEFORE="$(loops_now)"' \
        "/dev/loop/9 is missing and /dev is 'ext3', not a tmpfs"
    refuse "candidate node is not 7:9" 'echo "7 3" >"$SB/nodes/9"; LOOPS_BEFORE="$(loops_now)"' 'is not the block device 7:9'
    refuse "candidate bound behind sysfs' back" 'STUB_LOSETUP_QUERY_BUSY=9; export STUB_LOSETUP_QUERY_BUSY' 'could not look inside' \
        'assert_out "loop9 is already set up"; assert_not_called "^losetup -d"; assert_not_called "^losetup -r"'
    refuse "loop lands with the wrong size" 'STUB_LOSETUP_SIZE=12345; export STUB_LOSETUP_SIZE' 'could not look inside' \
        'assert_out "has 12345 sectors, expected 7800"; assert_called "^losetup -d $D/dev/loop/9\$"'
    refuse "mknod fails" 'rm -f "$D/dev/loop/9"; STUB_MKNOD_FAIL=1; export STUB_MKNOD_FAIL; LOOPS_BEFORE="$(loops_now)"' 'could not look inside' \
        'assert_out "mknod .*/dev/loop/9 b 7 9 failed"; assert_not_called "^losetup -[rod]"'
    refuse "attach fails" 'STUB_LOSETUP_FAIL=1; export STUB_LOSETUP_FAIL' 'could not look inside' \
        'assert_not_called "^losetup -d"'
    refuse "loop lands at the wrong offset" 'STUB_LOSETUP_SLIP=4096; export STUB_LOSETUP_SLIP' 'could not look inside'
    refuse "vfat mount fails" 'STUB_WFM_MOUNT_FAIL=1; export STUB_WFM_MOUNT_FAIL' 'could not look inside'
    refuse "no waveform in the FAT" 'rm -rf "$F/waveform_to_use"' 'no waveform_to_use'
    refuse "no splash.raw.gz in the FAT" 'rm -f "$F/images/splash.raw.gz"; AMAZON_WFM_SPLASH_MD5=x' 'no images/splash.raw.gz in the FAT'
    refuse "no kindling dir" 'rm -rf "$K"; mkdir -p "$D/tmp/k"; cp "$SB/src.png" "$D/tmp/k/"' 'no kindling/ directory'
    refuse "unknown original" 'echo other-firmware | gzip >"$F/images/splash.raw.gz"' "not Amazon's known file"
    refuse "ours already there without a backup" 'cp "$SB/ours.raw.gz" "$F/images/splash.raw.gz"; AMAZON_WFM_SPLASH_MD5=x' 'there is no wfm-backup'
    refuse "the device backup holds ours" 'mkdir -p "$K/wfm-backup"; cp "$SB/ours.raw.gz" "$K/wfm-backup/splash.raw.gz.amazon"' 'holds our splash' \
        'assert_md5 "$K/wfm-backup/splash.raw.gz.amazon" "$OURS"; rm -f "$K/wfm-backup/splash.raw.gz.amazon"'
    refuse "the Amazon PNG as source" 'cp "$SB/amazon-p1.png" "$SB/src.png"' 'Amazon splash itself'
    refuse "a source PNG of the wrong size" 'mkpng "$SB/src.png" 1 506 38 8 0' 'not 758x1024'
    refuse "a truncated source PNG" 'head -c 4000 "$SB/amazon-p1.png" >"$SB/src.png"' 'truncated'
    refuse "device unreachable" 'STUB_SSH_DOWN=1; export STUB_SSH_DOWN' 'cannot reach'

    wsetup "install: refused when the loop lands at the wrong offset: it is detached again"
    STUB_LOSETUP_SLIP=4096; export STUB_LOSETUP_SLIP
    run_host "$INSTALL" --check-only --png "$SB/src.png"
    assert_rc_fail
    assert_out 'is at offset 29630464, not 29626368'
    assert_called '^losetup -d'
    assert_not_called '^mount'
    released
    wteardown

    wsetup "install: unknown original with --force -> backed up as it is"
    echo other-firmware | gzip >"$F/images/splash.raw.gz"
    OTHER="$(md5 "$F/images/splash.raw.gz")"
    run_host "$INSTALL" --png "$SB/src.png" --force
    assert_rc0
    fat_is "$OURS"
    assert_md5 "$K/wfm-backup/splash.raw.gz.amazon" "$OTHER"
    assert_md5 "$SB/hostbak/splash.raw.gz.amazon" "$OTHER"
    released
    wteardown
}

t_loops() {
    wsetup "loops: the device state of 2026-12-03 -> /dev/loop/9, not busybox's /dev/loop0"
    PATH="$WSTUBS:$PATH" losetup -f >"$SB/f" 2>&1; PATH="$WSTUBS:$PATH" losetup -a >"$SB/a" 2>&1
    assert_content "$SB/f" /dev/loop0
    [ -s "$SB/a" ] && bad "losetup -a printed something" || ok
    : >"$SB/stub.log"
    run_host "$INSTALL" --check-only --png "$SB/src.png"
    assert_rc0
    assert_out "free loop $D/dev/loop/9 (present)"
    assert_out 'loop0=/dev/mmcblk0p4@8192'
    assert_called "^losetup -r -o $OFF $D/dev/loop/9 $D/dev/mmcblk0\$"
    assert_not_called '^losetup -[fa]'
    assert_not_called '/dev/loop0'
    released
    wteardown

    wsetup "loops: node missing on the tmpfs /dev -> mknod b 7 9, removed again"
    rm -f "$D/dev/loop/9" "$SB/nodes/9"
    LOOPS_BEFORE="$(loops_now)"
    run_host "$INSTALL" --png "$SB/src.png"
    assert_rc0
    assert_out "free loop $D/dev/loop/9 (mknod)"
    assert_called "^mknod $D/dev/loop/9 b 7 9\$"
    assert_order "^mknod $D/dev/loop/9" "^losetup -o $OFF $D/dev/loop/9"
    assert_missing "$D/dev/loop/9"
    [ -d "$D/sys/block/loop9" ] && ok || bad "loop9 was not created on demand"
    installed
    wteardown

    wsetup "loops: a bound loop9 is skipped -> loop10, loop9 never touched"
    bind_loop 9 /mnt/base-us/other.img 0
    LOOPS_BEFORE="$(loops_now)"
    run_host "$INSTALL" --png "$SB/src.png"
    assert_rc0
    assert_called "^losetup -o $OFF $D/dev/loop/10 "
    assert_not_called "^losetup.*/dev/loop/9\$"
    installed
    wteardown

    wsetup "loops: loop9 in use without loop/ (size > 0) is skipped too"
    mkdir -p "$D/sys/block/loop9"; echo 8 >"$D/sys/block/loop9/size"
    LOOPS_BEFORE="$(loops_now)"
    run_host "$INSTALL" --check-only --png "$SB/src.png"
    assert_rc0
    assert_called "^losetup -r -o $OFF $D/dev/loop/10 "
    released
    wteardown

    wsetup "loops: the trap never detaches a loop it didn't attach (hang-up after the attach of another's loop)"
    # losetup fails (busy behind sysfs' back), then a hang-up during the next
    # read-only look: the only losetup -d ever is of the loop we attached
    STUB_LOSETUP_QUERY_BUSY=9; export STUB_LOSETUP_QUERY_BUSY
    run_host "$INSTALL" --check-only --png "$SB/src.png"
    assert_rc_fail
    assert_not_called '^losetup -d'
    unset STUB_LOSETUP_QUERY_BUSY
    STUB_WFM_MOUNT_HUP=ro; export STUB_WFM_MOUNT_HUP
    : >"$SB/stub.log"
    run_host "$INSTALL" --check-only --png "$SB/src.png"
    assert_called '^mount-hup'
    assert_rc_fail
    [ "$(grep -c '^losetup -d' "$SB/stub.log")" = 1 ] && ok || bad "losetup -d count: $(grep '^losetup -d' "$SB/stub.log")"
    assert_called "^losetup -d $D/dev/loop/9\$"
    released
    wteardown

    wsetup "loops: the old way (busybox losetup -f) fails on this device state"
    # what 8c8270c ran: losetup -r -o OFF $(losetup -f) DISK
    PATH="$WSTUBS:$PATH" losetup -r -o $OFF "$(PATH="$WSTUBS:$PATH" losetup -f)" "$D/dev/mmcblk0" >"$SB/old" 2>&1 && bad "old way attached" || ok
    grep -q "losetup: $D/dev/mmcblk0: No such file or directory" "$SB/old" && ok || bad "old way message: $(cat "$SB/old")"
    wteardown
}

t_install_trap() {
    wsetup "install: session hangs up right after the rw mount -> umount + losetup -d, FAT unchanged; re-run completes"
    STUB_WFM_MOUNT_HUP=rw; export STUB_WFM_MOUNT_HUP
    run_host "$INSTALL" --png "$SB/src.png"
    assert_called '^mount-hup'
    assert_rc_fail
    assert_out 'not installed'
    fat_is "$AMAZON_WFM_SPLASH_MD5"
    assert_md5 "$K/wfm-backup/splash.raw.gz.amazon" "$AMAZON_WFM_SPLASH_MD5"
    sed -n '/^mount-hup/,$p' "$SB/stub.log" | grep -q '^umount' && ok || bad "no umount after the hang-up"
    released
    no_upload
    unset STUB_WFM_MOUNT_HUP
    : >"$SB/stub.log"
    run_host "$INSTALL" --png "$SB/src.png"
    assert_rc0
    installed
    wteardown

    wsetup "install: hang-up during the read-only look -> released too"
    STUB_WFM_MOUNT_HUP=ro; export STUB_WFM_MOUNT_HUP
    run_host "$INSTALL" --check-only --png "$SB/src.png"
    assert_called '^mount-hup'
    assert_rc_fail
    released
    wteardown

    wsetup "install: copy into the FAT fails its md5 -> released, FAT unchanged"
    # a directory as the temp file: cp puts the file inside it, the md5 fails
    mkdir "$F/images/splash.raw.gz.kindling-tmp"
    run_host "$INSTALL" --png "$SB/src.png"
    assert_rc_fail
    assert_out 'checksum mismatch in the FAT'
    fat_is "$AMAZON_WFM_SPLASH_MD5"
    released
    no_upload
    rm -rf "$F/images/splash.raw.gz.kindling-tmp"
    run_host "$INSTALL" --png "$SB/src.png"
    assert_rc0
    installed
    wteardown

    wsetup "install: ssh drops under the write -> asked again, done"
    STUB_SSH_DROP='*OK written*'; export STUB_SSH_DROP
    run_host "$INSTALL" --png "$SB/src.png"
    assert_called '^ssh-dropped'
    assert_rc0
    assert_out 'confirmation was lost'
    installed
    wteardown

    wsetup "install: umount fails after the read-only look -> refused, reboot advised, loop not detached under a mount"
    STUB_WFM_UMOUNT_FAIL=1; export STUB_WFM_UMOUNT_FAIL
    run_host "$INSTALL" --png "$SB/src.png"
    assert_rc_fail
    assert_out 'umount .* failed'
    assert_out 'Reboot the Kindle'
    assert_not_called '^losetup -d'
    assert_not_called "^losetup -o $OFF"
    fat_is "$AMAZON_WFM_SPLASH_MD5"
    wteardown

    wsetup "install: losetup -d fails -> refused, reboot advised"
    STUB_LOSETUP_DETACH_FAIL=1; export STUB_LOSETUP_DETACH_FAIL
    run_host "$INSTALL" --png "$SB/src.png"
    assert_rc_fail
    assert_out 'losetup -d .* failed'
    assert_out 'Reboot the Kindle'
    assert_not_called "^losetup -o $OFF"
    fat_is "$AMAZON_WFM_SPLASH_MD5"
    wteardown
}

# ===========================================================================
# uninstall-wfm-splash.sh
# ===========================================================================
t_uninstall() {
    wsetup "uninstall: from the device backup -> Amazon's back, backups kept, released"
    run_host "$INSTALL" --png "$SB/src.png"
    assert_rc0
    : >"$SB/stub.log"
    run_host "$UNINSTALL"
    assert_rc0
    assert_out "first boot logo is back"
    fat_is "$AMAZON_WFM_SPLASH_MD5"
    assert_md5 "$K/wfm-backup/splash.raw.gz.amazon" "$AMAZON_WFM_SPLASH_MD5"
    assert_exists "$SB/hostbak/splash.raw.gz.amazon"
    assert_not_called '^ssh cat >'
    assert_not_called '^dd '
    released
    # Again: nothing to do, no rw attach.
    : >"$SB/stub.log"
    run_host "$UNINSTALL"
    assert_rc0
    assert_out 'nothing to do'
    assert_not_called "^losetup -o $OFF"
    released
    wteardown

    wsetup "uninstall: device backup gone -> the host copy is uploaded"
    run_host "$INSTALL" --png "$SB/src.png"
    rm -rf "$K/wfm-backup"
    run_host "$UNINSTALL"
    assert_rc0
    assert_out "source: $SB/hostbak/splash.raw.gz.amazon (host"
    fat_is "$AMAZON_WFM_SPLASH_MD5"
    released
    no_upload
    wteardown

    wsetup "uninstall: from Code Kindling (chroot /proc/1/root, stock /tmp a link): device backup, then host copy"
    ck_view
    run_host "$INSTALL" --png "$SB/src.png"
    assert_rc0
    installed
    : >"$SB/stub.log"
    run_host "$UNINSTALL"
    assert_rc0
    assert_out "first boot logo is back"
    fat_is "$AMAZON_WFM_SPLASH_MD5"
    released
    tmp_clean
    # again, the device backup gone: the host copy is pushed through /proc/1/root
    run_host "$INSTALL" --png "$SB/src.png"
    assert_rc0
    rm -rf "$K/wfm-backup"
    : >"$SB/stub.log"
    run_host "$UNINSTALL"
    assert_rc0
    assert_out "source: $SB/hostbak/splash.raw.gz.amazon (host"
    assert_called "^ssh cat > '$D/proc/1/root/var/tmp/kindling-wfm-splash.upload'"
    fat_is "$AMAZON_WFM_SPLASH_MD5"
    released
    tmp_clean
    wteardown

    wsetup "uninstall: --from FILE"
    run_host "$INSTALL" --png "$SB/src.png"
    cp "$SB/hostbak/splash.raw.gz.amazon" "$SB/given.raw.gz"
    rm -rf "$K/wfm-backup" "$SB/hostbak"
    run_host "$UNINSTALL" --from "$SB/given.raw.gz"
    assert_rc0
    fat_is "$AMAZON_WFM_SPLASH_MD5"
    released
    wteardown

    wsetup "uninstall: no backup anywhere -> refused"
    run_host "$INSTALL" --png "$SB/src.png"
    rm -rf "$K/wfm-backup" "$SB/hostbak"
    : >"$SB/stub.log"
    run_host "$UNINSTALL"
    assert_rc_fail
    assert_out 'there is no backup'
    assert_not_called "^losetup -o $OFF"
    fat_is "$OURS"
    wteardown

    wsetup "uninstall: a non-Amazon --from file -> refused; --force restores it"
    run_host "$INSTALL" --png "$SB/src.png"
    cp "$SB/ours.raw.gz" "$SB/x.raw.gz"
    mkpng "$SB/other.png" 7; python3 "$CONV" to-raw "$SB/other.png" "$SB/other.raw.gz" >/dev/null
    run_host "$UNINSTALL" --from "$SB/other.raw.gz"
    assert_rc_fail
    assert_out "not Amazon's known"
    fat_is "$OURS"
    run_host "$UNINSTALL" --from "$SB/other.raw.gz" --force
    assert_rc0
    fat_is "$(md5 "$SB/other.raw.gz")"
    released
    wteardown

    wsetup "uninstall: a broken --from file -> refused before any change"
    run_host "$INSTALL" --png "$SB/src.png"
    echo broken >"$SB/bad.raw.gz"
    run_host "$UNINSTALL" --from "$SB/bad.raw.gz" --force
    assert_rc_fail
    assert_out 'not a valid splash.raw.gz'
    fat_is "$OURS"
    wteardown

    wsetup "uninstall: --dry-run and --check-only change nothing"
    run_host "$INSTALL" --png "$SB/src.png"
    : >"$SB/stub.log"
    run_host "$UNINSTALL" --dry-run
    assert_rc0
    assert_not_called '^ssh'
    run_host "$UNINSTALL" --check-only
    assert_rc0
    assert_out 'would restore'
    assert_not_called "^losetup -o $OFF"
    fat_is "$OURS"
    released
    wteardown

    wsetup "uninstall: hang-up after the rw mount -> released, ours still there, re-run restores"
    run_host "$INSTALL" --png "$SB/src.png"
    STUB_WFM_MOUNT_HUP=rw; export STUB_WFM_MOUNT_HUP
    rm -f "$D/mounts.hupped"
    run_host "$UNINSTALL"
    assert_rc_fail
    assert_out 'not restored'
    fat_is "$OURS"
    released
    unset STUB_WFM_MOUNT_HUP
    run_host "$UNINSTALL"
    assert_rc0
    fat_is "$AMAZON_WFM_SPLASH_MD5"
    wteardown

    wsetup "uninstall: the FAT's file is gone (deleted) -> put back from the backup"
    run_host "$INSTALL" --png "$SB/src.png"
    rm -f "$F/images/splash.raw.gz"
    run_host "$UNINSTALL"
    assert_rc0
    assert_out 'md5 none ->'
    fat_is "$AMAZON_WFM_SPLASH_MD5"
    released
    wteardown

    wsetup "uninstall: refused while the display job runs"
    run_host "$INSTALL" --png "$SB/src.png"
    STUB_DISPLAY_RUNNING=1; export STUB_DISPLAY_RUNNING
    run_host "$UNINSTALL"
    assert_rc_fail
    assert_out 'display job is running'
    fat_is "$OURS"
    wteardown
}

# ===========================================================================
# The ssh wrapper (the stub ssh skips it; run it here, /proc/1/root -> $D's)
# ===========================================================================
t_wrap() {
    for via in chroot stock; do
        wsetup "WFM_WRAP ($via): the script file is where the shell that runs it looks"
        ck_view; unset WFM_VIA
        # shellcheck disable=SC2016
        w="$( . "$ROOT/scripts/lib/remote.sh"; . "$ROOT/scripts/lib/early-boot.sh"; . "$ROOT/scripts/lib/wfm-splash.sh"
              printf '%s' "$WFM_WRAP")"
        if [ "$via" = chroot ]; then
            w="$(printf '%s' "$w" | sed "s#/proc/1/root#$D/proc/1/root#g")"
        else
            # on stock: / is the stock root (paths without $r)
            w="$(printf '%s' "$w" | sed "s#\[ -f /etc/upstart/#[ -f $D/etc/upstart/#; s#f=/#f=$D/#")"
        fi
        printf 'echo "via=$WFM_VIA"\necho ran-ok\n' |
            PATH="$WSTUBS:$STUBS:$PATH" $TEST_SH -c "$w" >"$SB/out" 2>&1
        RC=$?
        assert_rc0
        assert_out 'ran-ok'
        assert_out "via=$via"
        tmp_clean
        wteardown
    done
}

# ===========================================================================
# Static rules
# ===========================================================================
t_static() {
    CURRENT="wfm splash scripts: syntax, no raw writes, no Amazon wfm_* tools"
    for f in scripts/install-wfm-splash.sh scripts/uninstall-wfm-splash.sh scripts/lib/wfm-splash.sh \
             tests/scripts/wfm-splash.sh tests/scripts/stubs-wfm/losetup tests/scripts/stubs-wfm/mount \
             tests/scripts/stubs-wfm/umount tests/scripts/stubs-wfm/chroot tests/scripts/stubs-wfm/mknod \
             tests/scripts/stubs-wfm/stat; do
        if sh -n "$ROOT/$f" 2>/dev/null; then ok; else bad "syntax error in $f"; fi
        if command -v busybox >/dev/null 2>&1; then
            if busybox sh -n "$ROOT/$f" 2>/dev/null; then ok; else bad "busybox sh -n fails on $f"; fi
        fi
    done
    python3 -c "import ast,sys; ast.parse(open(sys.argv[1]).read())" "$CONV" && ok || bad "wfm-splash.py does not parse"
    S="$ROOT/scripts/install-wfm-splash.sh $ROOT/scripts/uninstall-wfm-splash.sh $ROOT/scripts/lib/wfm-splash.sh"
    # shellcheck disable=SC2086
    code="$(cat $S | grep -v '^[[:space:]]*#')"
    # the one dd: a read of the region into a file
    CMD='(^|[;&|(]|then|do|else|\$\()[[:space:]]*'
    n="$(printf '%s\n' "$code" | grep -Ec "${CMD}dd ")"
    [ "$n" = 1 ] && ok || bad "expected exactly one dd command, found $n: $(printf '%s\n' "$code" | grep -E "${CMD}dd ")"
    printf '%s\n' "$code" | grep -E "${CMD}dd " | grep -q 'dd if="$DISK" of="$B/$REGFILE.tmp" bs="$BS" skip="$SKIP" count="$COUNT"' &&
        ok || bad "the dd line changed: $(printf '%s\n' "$code" | grep '\bdd ')"
    printf '%s\n' "$code" | grep -q 'of=/dev\|of="\$DISK"\|of=\$DISK\|seek=' && bad "a write to the disk" || ok
    printf '%s\n' "$code" | grep -Eq "${CMD}"'(/usr/sbin/)?(wfm_mount|wfm_umount|wfm_erase|mkdosfs|mkfs)' &&
        bad "an Amazon wfm_* tool or mkfs is called" || ok
    printf '%s\n' "$code" | grep -q '/dev/loop/1\b' && bad "a fixed loop device" || ok
    # busybox 1.28.3 -f/-a only know /dev/loopN: never used
    printf '%s\n' "$code" | grep -Eq "${CMD}"'losetup -[fa]' && bad "losetup -f/-a is used" || ok
    ( . "$ROOT/scripts/lib/remote.sh"; . "$ROOT/scripts/lib/early-boot.sh"; . "$ROOT/scripts/lib/wfm-splash.sh"
      sh -n -c "$WFM_WRAP" && busybox sh -n -c "$WFM_WRAP" &&
      # stock /tmp is an absolute link: never a path under it (see WFM_TMP)
      case "$WFM_WRAP $WFM_UPLOAD_REL $WFM_OUT_REL $WFM_MNT_REL" in *[\ =]/tmp/*|/tmp/*) false ;; esac &&
      [ $((WFM_SKIP * WFM_BS)) = 29626368 ] && [ $(((WFM_SKIP + WFM_COUNT) * WFM_BS)) = 33554432 ] ) && ok ||
        bad "lib constants / wrapper"
    # the lib refuses inconsistent constants
    sed 's/^WFM_COUNT=3836 /WFM_COUNT=3837 /' "$ROOT/scripts/lib/wfm-splash.sh" >"${TMPDIR:-/tmp}/wfm-lib-bad.$$"
    ( . "${TMPDIR:-/tmp}/wfm-lib-bad.$$" ) 2>/dev/null && bad "inconsistent constants accepted" || ok
    rm -f "${TMPDIR:-/tmp}/wfm-lib-bad.$$"
}

echo "wfm splash tests (shell: $TEST_SH)"
if ! command -v python3 >/dev/null 2>&1; then
    echo "  SKIP: no python3"; exit 0
fi
ALL="t_converter t_install t_install_backups t_install_refusals t_loops t_install_trap t_uninstall t_wrap t_static"
# WFM_TESTS="t_a t_b": run only those.
for t in ${WFM_TESTS:-$ALL}; do
    before=$FAIL
    $t
    if [ "$FAIL" = "$before" ]; then echo "  ok   $t"; else echo "  FAIL $t"; fi
done

echo "wfm splash: passed assertions: $PASS, failed: $FAIL"
[ "$FAIL" = 0 ]
