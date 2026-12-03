# shellcheck shell=sh
# Shared bits of scripts/install-wfm-splash.sh and scripts/uninstall-wfm-splash.sh
# (the early boot logo swap: our splash as images/splash.raw.gz in the hidden
# FAT "waveform partition" that recovery-util, the initramfs /init, draws at
# ~4.4 s). Source after scripts/lib/remote.sh and scripts/lib/early-boot.sh
# (fact; test hooks REMOTE_ROOT / REMOTE_MOUNTS).
#
# Filesystem level only: a FREE loop device at the FAT's offset, mount -t
# vfat, cp/mv inside it. The loop is picked here, never by busybox: on the
# device busybox 1.28.3 `losetup -f` only tries /dev/loopN (stock names them
# /dev/loop/N), so it prints /dev/loop0 without checking anything, and
# `losetup -a` prints nothing; loop0-8 are all bound (user storage, Code
# Kindling's rootfs, squashfs, documents.img). See "loops" below. Never a raw write. The only dd is the optional
# read-only backup of the region (docs/DEVICE-FACTS.md, "Early boot logo").
# Amazon's wfm_mount / wfm_umount / wfm_erase are never called (wfm_mount
# hard-codes /dev/loop/1 and runs mkdosfs on it if the mount fails).

# ---- the region (raw eMMC user area, bytes) -----------------------------------
WFM_BS=1024                 # dd block size of the region backup
WFM_SKIP=28932              # = WFM_OFFSET / 1024
WFM_COUNT=3836              # = the FAT's 3836 sectors of 1024 bytes
WFM_OFFSET=29626368         # 0x1C41000 = 4096 * 7233 (Amazon's wfm_mount)
WFM_SIZE=3928064            # 3836 KiB
WFM_END=33554432            # 0x2000000: p1 starts at the very next byte
# The arithmetic, asserted (a wrong number here could point at p1 or a kernel).
[ $((WFM_SKIP * WFM_BS)) = "$WFM_OFFSET" ] &&
[ $((4096 * 7233)) = "$WFM_OFFSET" ] &&
[ $((WFM_COUNT * WFM_BS)) = "$WFM_SIZE" ] &&
[ $((WFM_OFFSET + WFM_SIZE)) = "$WFM_END" ] &&
[ $(((WFM_SKIP + WFM_COUNT) * WFM_BS)) = "$WFM_END" ] &&
[ $((65536 * 512)) = "$WFM_END" ] || {
    echo "ERROR: scripts/lib/wfm-splash.sh: region constants are inconsistent; refusing" >&2
    exit 1
}

# Decompressed size of a splash.raw.gz: 768 x 1024, 1 byte per pixel.
WFM_RAW_SIZE=786432
# md5 of Amazon's images/splash.raw.gz (FW 5.12.2.2, dated 2021-09-01; the
# read-only check of 2026-12-02). A first install backs up only this file
# (anything else needs --force). Test hook: AMAZON_WFM_SPLASH_MD5.
AMAZON_WFM_SPLASH_MD5="${AMAZON_WFM_SPLASH_MD5:-e36eb1712feaf7651d95d7a241a9ae68}"

# The FAT's boot sector as mkdosfs wrote it (hex), minus the volume ID at
# 0x43-0x46 (random per device): bytes 0x00-0x42 (jump, "mkdosfs", 1024-byte
# sectors, 16 per cluster, 32 reserved, 2 FATs, 3836 sectors, media f8,
# FAT32 with 1 sector per FAT, root cluster 2, signature 0x29), 0x47-0x59
# (blank label, "FAT32   ") and 0x1FE-0x1FF (55 aa).
WFM_BOOT_HEAD=eb58906d6b646f736673000004102000020000fc0ef8000020004000000000000000000001000000000000000200000001000600000000000000000000000000000029
WFM_BOOT_LABEL=20202020202020202020204641543332202020
WFM_BOOT_SIG=55aa

WFM_NAME=splash.raw.gz
WFM_REL=images/splash.raw.gz
# On the device's user storage (the stock root's /mnt/base-us/kindling, or
# /mnt/us/kindling): the one-time backups.
WFM_BACKUP_SUB=wfm-backup
WFM_BACKUP_FILE=splash.raw.gz.amazon
WFM_REGION_FILE=wfm-region-0x1c41000.img
# The stock tmpfs: the upload, the device-side log, the mount point, the
# wrapper's script file. /var/tmp, NOT /tmp: on stock, /tmp is an ABSOLUTE
# symlink to /var/tmp. From Code Kindling the host side reaches the stock root
# as /proc/1/root, and /proc/1/root/tmp -> /var/tmp resolves in Code
# Kindling's own root, while inside `chroot /proc/1/root` it is the stock
# /var/tmp: one file, two places. /var/tmp has no link on its path (/var is
# the stock /var tmpfs, a mount in the stock root), so "$r/var/tmp/x" outside
# and /var/tmp/x inside are the same file (debugfs on the p1 dump: /tmp is
# the only absolute link on the paths below; /var, /mnt/us, /mnt/base-us,
# /opt/amazon/low_level_screens, /dev, /sys, /etc/upstart are directories).
WFM_TMP=/var/tmp
WFM_UPLOAD_REL=$WFM_TMP/kindling-wfm-splash.upload
WFM_OUT_REL=$WFM_TMP/kindling-wfm-splash.remote.out
WFM_MNT_REL=$WFM_TMP/kindling-wfm.mnt
# ---- loops ------------------------------------------------------------------------
# Kernel 3.0.35, CONFIG_BLK_DEV_LOOP=y, no max_loop= on the command line (the
# device's IKCONFIG and /proc/cmdline): loop_init() makes loop0-7 and
# registers a probe for the whole minor range, so opening a block node 7:N
# creates loopN on demand (that is how loop8 exists); there is no
# /dev/loop-control (3.1+). Stock /dev is a tmpfs (/etc/upstart/system.conf:
# mount -t tmpfs tmpfs /dev, mknod /dev/loop/0-16; udev: NAME="loop/%n").
# We take the first loopN, N >= WFM_LOOP_FIRST, that sysfs shows unbound
# (no /sys/block/loopN, or no loopN/loop/ and size 0), as /dev/loop/N; the
# node is created (mknod b 7 N, removed again) only when missing, only on a
# tmpfs /dev, only with "7 loop" in /proc/devices. 0-8 are left alone even
# if free: stock and Code Kindling bind those by number.
WFM_LOOP_FIRST=9
WFM_LOOP_LAST=63
# Host copies of the backups (never inside the repo: the region holds
# repair.raw.gz, which shows the device serial).
WFM_HOST_BACKUP="${WFM_HOST_BACKUP:-$HOME/kindling-backup/wfm}"

# ---- transport ------------------------------------------------------------------
# Every device script runs in the STOCK root: directly on stock (USBNetwork),
# or from Code Kindling's ssh through `chroot /proc/1/root` (PID 1 is the
# stock upstart, its root is the stock p1). Either way it uses the stock
# busybox 1.28.3 and the stock paths. The script goes on stdin into a file in
# the stock /var/tmp (dropbear: no length limit; not /tmp, see WFM_TMP),
# stdin from /dev/null. WFM_VIA
# tells the script which way it came (shown in the facts).
WFM_WRAP='PATH="$PATH:/usr/sbin:/sbin"; if [ -f /etc/upstart/system_setup.conf ]; then r=""; v=stock; elif [ -f /proc/1/root/etc/upstart/system_setup.conf ]; then r=/proc/1/root; v=chroot; else echo "ERR no stock root at / or /proc/1/root"; exit 9; fi; f=/var/tmp/.kindling-wfm.$$; cat >"$r$f" || exit 9; if [ -z "$r" ]; then WFM_VIA=$v sh "$f" </dev/null; else WFM_VIA=$v chroot "$r" /bin/sh "$f" </dev/null; fi; rc=$?; rm -f "$r$f"; exit $rc # KINDLING_STDIN_SCRIPT'

wfm_exec() {
    # shellcheck disable=SC2086
    printf '%s\n' "$1" | ssh $SSH_BASE_OPTS ${SSH_OPTS:-} "$(target)" "$WFM_WRAP"
}
# wfm_capture SCRIPT PLACEHOLDER [LABEL]: like remote_capture, through the
# wrapper. A dry run prints LABEL (the whole script with WFM_DRY_VERBOSE=1).
wfm_capture() {
    if [ "$DRY_RUN" = 1 ]; then
        if [ "${WFM_DRY_VERBOSE:-0}" = 1 ]; then
            printf '[dry-run] ssh %s (in the stock root) <<SCRIPT\n%s\nSCRIPT\n' "$(target)" "$1" >&2
        else
            printf '[dry-run] ssh %s (in the stock root): %s\n' "$(target)" "${3:-script}" >&2
        fi
        echo "${2:-}"
        return 0
    fi
    wfm_exec "$1"
}

# What a dry run says each device script does.
WFM_LOOP_LABEL="/dev/loop/N (first unbound N >= $WFM_LOOP_FIRST per sysfs; mknod b 7 N on the tmpfs /dev if missing)"
WFM_LABEL_FACTS="read-only facts: checks, then losetup -r -o $WFM_OFFSET $WFM_LOOP_LABEL /dev/mmcblk0 (offset, backing, size proved), mount -t vfat -o ro, md5 of $WFM_REL, umount, losetup -d"
WFM_LABEL_BACKUP="one-time backups on the user storage (never overwritten): read-only dd if=/dev/mmcblk0 bs=$WFM_BS skip=$WFM_SKIP count=$WFM_COUNT of=kindling/$WFM_BACKUP_SUB/$WFM_REGION_FILE; read-only attach+mount, cp $WFM_REL -> kindling/$WFM_BACKUP_SUB/$WFM_BACKUP_FILE (tmp + md5 + mv)"
WFM_LABEL_WRITE="checks again; losetup -o $WFM_OFFSET $WFM_LOOP_LABEL /dev/mmcblk0 (offset, backing, size proved), mount -t vfat; cp -> $WFM_REL.kindling-tmp, md5, mv -f over $WFM_REL, sync, md5; umount, losetup -d (trap: also on failure); attach+mount read-only again, md5"

# Host: the stock root as the ssh shell sees it (push/fetch go through the
# ssh shell, not the chroot). Needs FACTS.
wfm_pfx() { [ "$(fact via)" = chroot ] && echo /proc/1/root || echo ""; }

# ---- device-side code -------------------------------------------------------------
# Header: the values, from the host.
wfm_header() {
    cat <<EOF
PATH="\$PATH:/usr/sbin:/sbin"
R=$(squote "$REMOTE_ROOT")
M=$(squote "$REMOTE_MOUNTS")
LFIRST=$WFM_LOOP_FIRST; LLAST=$WFM_LOOP_LAST
OFF=$WFM_OFFSET; SIZE=$WFM_SIZE; END=$WFM_END; SKIP=$WFM_SKIP; COUNT=$WFM_COUNT; BS=$WFM_BS
BOOT_HEAD=$WFM_BOOT_HEAD
BOOT_LABEL=$WFM_BOOT_LABEL
BOOT_SIG=$WFM_BOOT_SIG
REL=$WFM_REL
BKSUB=$WFM_BACKUP_SUB; BKFILE=$WFM_BACKUP_FILE; REGFILE=$WFM_REGION_FILE
UPLOAD="\$R$WFM_UPLOAD_REL"
OUT="\$R$WFM_OUT_REL"
MNT="\$R$WFM_MNT_REL"
EOF
    # The helpers: no host expansion below.
    cat <<'EOF'
DISK="$R/dev/mmcblk0"
VIA="${WFM_VIA:-stock}"
L=""; A=""; MADE=""; MOUNTED=0
md5() { md5sum <"$1" 2>/dev/null | cut -d' ' -f1; }
fsize() { wc -c <"$1" 2>/dev/null | tr -d ' '; }
# hex FILE SKIP COUNT: COUNT bytes from SKIP as one hex string (read only)
hex() { od -An -tx1 -v -j "$2" -N "$3" "$1" 2>/dev/null | tr -d ' \n'; }
# boot_why HEX: why HEX (512 bytes) is not the waveform FAT's boot sector
boot_why() {
    [ "${#1}" = 1024 ] || { echo "could not read its 512-byte boot sector (got ${#1} hex digits)"; return; }
    [ "$(printf '%s' "$1" | cut -c1-134)" = "$BOOT_HEAD" ] ||
        { echo "boot sector is not the expected mkdosfs FAT32 (3836 x 1024-byte sectors): $(printf '%s' "$1" | cut -c1-134)"; return; }
    [ "$(printf '%s' "$1" | cut -c143-180)" = "$BOOT_LABEL" ] ||
        { echo "boot sector label/type differ: $(printf '%s' "$1" | cut -c143-180)"; return; }
    [ "$(printf '%s' "$1" | cut -c1021-1024)" = "$BOOT_SIG" ] || { echo "no 55aa boot signature"; return; }
}
# loops attached to the disk at OFF (any process, any name): "loopN" words
attached() {
    for d in "$R"/sys/block/loop*/loop; do
        [ -r "$d/offset" ] || continue
        [ "$(cat "$d/offset" 2>/dev/null)" = "$OFF" ] || continue
        case "$(cat "$d/backing_file" 2>/dev/null)" in
            "$DISK"|*/dev/mmcblk0) b="${d%/loop}"; printf ' %s' "${b##*/}" ;;
        esac
    done
}
# mount lines that are the waveform FAT: Amazon's /mnt/wfm, our mount point,
# or any mount of a loop attached at OFF
fat_mounts() {
    a="$(attached)"
    while read -r src dst typ rest; do
        hit=0
        case "$dst" in /mnt/wfm|"$MNT") hit=1 ;; esac
        n="${src##*[!0-9]}"
        case "$src" in */loop*) for x in $a; do [ "$x" = "loop$n" ] && hit=1; done ;; esac
        [ "$hit" = 1 ] && printf ' %s:%s' "$src" "$dst"
    done <"$M"
}
display_busy() {
    s="$(status display 2>/dev/null)"
    case "$s" in ''|*stop/waiting*) return 1 ;; esac
    return 0
}
ota_busy() {
    s="$(status ota-update 2>/dev/null)"
    case "$s" in ''|*stop/waiting*) return 1 ;; esac
    return 0
}
# user storage: the kindling dir on p4 (stock paths)
kdir() {
    for k in "$R/mnt/base-us/kindling" "$R/mnt/us/kindling"; do
        [ -d "$k" ] && { echo "$k"; return 0; }
    done
    return 1
}
# p1's start in bytes (sysfs, 512-byte sectors)
p1_start() {
    s="$(cat "$R/sys/block/mmcblk0/mmcblk0p1/start" 2>/dev/null)"
    case "$s" in ''|*[!0-9]*) echo unknown ;; *) echo $((s * 512)) ;; esac
}
# pre_why: everything that must hold before a loop is attached; prints why not
pre_why() {
    [ -e "$DISK" ] || { echo "no $DISK"; return; }
    [ "$(p1_start)" = "$END" ] || { echo "p1 does not start at byte $END (sysfs says $(p1_start)): unknown layout"; return; }
    w="$(boot_why "$(hex "$DISK" "$OFF" 512)")"
    [ -z "$w" ] || { echo "the region at byte $OFF is not the waveform FAT: $w"; return; }
    ota_busy && { echo "an OTA update is running"; return; }
    display_busy && { echo "the stock display job is running (mid-boot: it mounts this FAT); wait a minute"; return; }
    m="$(fat_mounts)"; [ -z "$m" ] || { echo "the waveform FAT is mounted:$m"; return; }
    a="$(attached)"; [ -z "$a" ] || { echo "a loop device is already attached at byte $OFF:$a (an interrupted run? reboot first)"; return; }
}
# ---- loops (see WFM_LOOP_FIRST in scripts/lib/wfm-splash.sh) ----
# Never `losetup -f` / `losetup -a`: busybox 1.28.3 looks only at /dev/loopN.
lsys() { echo "$R/sys/block/loop$1"; }
# loop_state N: "free", or what holds it (sysfs only: opens nothing)
loop_state() {
    s="$(lsys "$1")"
    [ -d "$s" ] || { echo free; return; }
    if [ -e "$s/loop" ]; then
        echo "bound to '$(cat "$s/loop/backing_file" 2>/dev/null)' at offset $(cat "$s/loop/offset" 2>/dev/null)"; return
    fi
    z="$(cat "$s/size" 2>/dev/null)"
    [ "$z" = 0 ] && echo free || echo "in use (size ${z:-unreadable})"
}
# free_loop: the first N in LFIRST..LLAST that sysfs shows unbound
free_loop() {
    n=$LFIRST
    while [ "$n" -le "$LLAST" ]; do
        [ "$(loop_state "$n")" = free ] && { echo "$n"; return 0; }
        n=$((n + 1))
    done
    return 1
}
# every kernel loop, from sysfs: " loopN=backing@offset", " loopN=free"
loops() {
    for s in "$R"/sys/block/loop*; do
        [ -d "$s" ] || continue
        n="${s##*/loop}"
        case "$(loop_state "$n")" in
            free) printf ' loop%s=free' "$n" ;;
            bound*) printf ' loop%s=%s@%s' "$n" "$(cat "$s/loop/backing_file" 2>/dev/null)" "$(cat "$s/loop/offset" 2>/dev/null)" ;;
            *) printf ' loop%s=busy' "$n" ;;
        esac
    done
}
loop_major() { grep -Eq '^[[:space:]]*7[[:space:]]+loop$' "$R/proc/devices" 2>/dev/null; }
# the type of the mount on /dev (the last one wins)
dev_fstype() { awk '$2 == "/dev" { t = $3 } END { print t }' "$M" 2>/dev/null; }
# node_why NODE N: why NODE is not the block device 7:N (empty: it is)
node_why() {
    x="$(stat -L -c '%F %t %T' "$1" 2>/dev/null)"
    [ "$x" = "block special file 7 $(printf '%x' "$2")" ] || echo "$1 is not the block device 7:$2 (stat: ${x:-unreadable})"
}
# node_plan N: how /dev/loop/N is had: "present", "mknod", or "no: why"
node_plan() {
    c="$R/dev/loop/$1"
    if [ -e "$c" ] || [ -L "$c" ]; then
        w="$(node_why "$c" "$1")"; [ -z "$w" ] && echo present || echo "no: $w"; return
    fi
    t="$(dev_fstype)"
    case "$t" in
        tmpfs|devtmpfs) ;;
        *) echo "no: $c is missing and /dev is '${t:-not a mount}', not a tmpfs (no mknod outside a tmpfs)"; return ;;
    esac
    [ -d "$R/dev/loop" ] || { echo "no: $c is missing and there is no /dev/loop directory"; return; }
    echo mknod
}
# bound_to_disk N: loopN's backing file is the disk (any offset)
bound_to_disk() {
    case "$(cat "$(lsys "$1")/loop/backing_file" 2>/dev/null)" in "$DISK"|/dev/mmcblk0) return 0 ;; esac
    return 1
}
# attach ro|rw: a FREE loop at OFF, then prove it landed there. Sets L (and
# MADE when the node was created here).
attach() {
    loop_major || { echo "ERR /proc/devices lists no '7 loop' block major; refusing"; return 1; }
    n="$(free_loop)" || { echo "ERR no free loop device: loop$LFIRST-loop$LLAST are all bound (sysfs)"; return 1; }
    c="$R/dev/loop/$n"
    p="$(node_plan "$n")"
    case "$p" in
        present) ;;
        mknod)
            # MADE only once it is ours (mknod fails on an existing node:
            # that one is never removed)
            mknod "$c" b 7 "$n" || { echo "ERR mknod $c b 7 $n failed"; return 1; }
            MADE="$c"
            w="$(node_why "$c" "$n")"; [ -z "$w" ] || { echo "ERR after mknod: $w"; return 1; }
            echo "INFO created $c (b 7 $n); removed again on exit" ;;
        *) echo "ERR ${p#no: }; refusing"; return 1 ;;
    esac
    # The candidate, before: unbound per sysfs and per the loop driver
    # (busybox `losetup LOOPDEV` fails with ENXIO on a free loop; opening the
    # node also makes loopN appear on 3.0), then sysfs once more.
    st="$(loop_state "$n")"; [ "$st" = free ] || { echo "ERR loop$n is $st; not touching it"; return 1; }
    q="$(losetup "$c" 2>&1)" && { echo "ERR loop$n is already set up ($q); not touching it"; return 1; }
    st="$(loop_state "$n")"; [ "$st" = free ] || { echo "ERR loop$n is $st; not touching it"; return 1; }
    # A: being attached (a signal right after losetup must still detach it)
    A="$c"
    if [ "$1" = ro ]; then
        losetup -r -o "$OFF" "$c" "$DISK" || { A=""; echo "ERR losetup -r -o $OFF $c $DISK failed"; return 1; }
    else
        losetup -o "$OFF" "$c" "$DISK" || { A=""; echo "ERR losetup -o $OFF $c $DISK failed"; return 1; }
    fi
    L="$c"; A=""
    # The candidate, after: bound where we asked, to what we asked, with the
    # size the kernel computes for that (no sizelimit).
    s="$(lsys "$n")/loop"
    [ -r "$s/offset" ] || { echo "ERR no $s/offset after the attach: cannot prove where loop$n landed"; return 1; }
    o="$(cat "$s/offset" 2>/dev/null)"; b="$(cat "$s/backing_file" 2>/dev/null)"
    [ "$o" = "$OFF" ] || { echo "ERR $L is at offset $o, not $OFF"; return 1; }
    case "$b" in "$DISK"|/dev/mmcblk0) ;; *) echo "ERR $L is backed by '$b', not $DISK"; return 1 ;; esac
    if [ -r "$s/sizelimit" ]; then
        z="$(cat "$s/sizelimit" 2>/dev/null)"; [ "$z" = 0 ] || { echo "ERR $L has sizelimit $z, expected 0"; return 1; }
    fi
    ds="$(cat "$R/sys/block/mmcblk0/size" 2>/dev/null)"; lz="$(cat "$(lsys "$n")/size" 2>/dev/null)"
    case "$ds:$lz" in
        :*|*:|*[!0-9:]*) ;;
        *) [ "$lz" = $((ds - OFF / 512)) ] ||
               { echo "ERR $L has $lz sectors, expected $((ds - OFF / 512)) (the disk's $ds minus the offset)"; return 1; } ;;
    esac
    lb="$(hex "$L" 0 512)"
    [ "$lb" = "$(hex "$DISK" "$OFF" 512)" ] || { echo "ERR $L does not show the boot sector at byte $OFF"; return 1; }
    w="$(boot_why "$lb")"; [ -z "$w" ] || { echo "ERR through $L: $w"; return 1; }
    return 0
}
fat_mount() {
    mkdir -p "$MNT" || { echo "ERR mkdir $MNT failed"; return 1; }
    MOUNTED=1
    mount -t vfat -o "$1,noatime" "$L" "$MNT" || { MOUNTED=0; echo "ERR mount -t vfat $L failed"; return 1; }
    grep -q " $MNT vfat " "$M" || { echo "ERR $MNT is not a vfat mount after mount"; return 1; }
    [ -d "$MNT/images" ] || { echo "ERR no images/ in the FAT"; return 1; }
    return 0
}
# release: undo fat_mount/attach (EXIT trap and normal path); 0 if all gone.
# Goes by the mount table and sysfs, not only by the variables: a signal can
# land between a successful mount/losetup and the assignment after it.
# Detaches only the loop this script attached (L; or A, unbound just before
# our losetup and backed by the disk now) and removes only a node it made
# (MADE). Never any other loop.
release() {
    r=0
    if [ "$MOUNTED" = 1 ] || grep -q " $MNT " "$M"; then
        if grep -q " $MNT " "$M"; then
            rm -f "${MNT:?}/${REL:?}.kindling-tmp" 2>/dev/null
            sync
            if umount "$MNT"; then MOUNTED=0; else echo "ERR umount $MNT failed"; r=1; fi
        else
            MOUNTED=0
        fi
    fi
    [ -z "$L" ] && [ -n "$A" ] && bound_to_disk "${A##*/}" && L="$A"
    A=""
    if [ -n "$L" ] && [ "$MOUNTED" = 0 ]; then
        if [ "$(loop_state "${L##*/}")" = free ]; then
            L=""
        elif losetup -d "$L"; then
            L=""
        else
            echo "ERR losetup -d $L failed"; r=1
        fi
    fi
    if [ -n "$MADE" ] && [ -z "$L" ]; then
        rm -f "${MADE:?}" || { echo "ERR rm $MADE failed"; r=1; }
        MADE=""
    fi
    [ "$MOUNTED" = 0 ] && rmdir "$MNT" 2>/dev/null
    return $r
}
# The output of a script that attaches goes to $OUT (stock tmpfs) and is only
# copied to the session at the very end, after release (a dead session can't
# SIGPIPE it half-way); HUP/INT/TERM/PIPE run the EXIT trap.
# guard [tmp]: with "tmp", $OUT is only that buffer (the facts' read-only
# look) and is removed once copied. Otherwise $OUT stays as the log of the
# last attempt (wfm_requery shows it after a dropped session).
guard() {
    G_TMP="${1:-}"
    exec 3>&1 >"$OUT" 2>&1
    trap 'exit 1' HUP INT TERM PIPE
    trap 'release || echo "ERR still attached or mounted ($L $MNT): reboot the Kindle (a normal reboot) before anything else"; cat "$OUT" >&3 2>/dev/null; [ "$G_TMP" = tmp ] && rm -f "${OUT:?}"' EXIT
}
K="$(kdir)"
EOF
}

# Remote script: read-only facts, one key=value per line. Attaches a loop
# READ-ONLY (losetup -r, mount -o ro) only after every check passed, to read
# the current file; released before the script ends.
wfm_facts_script() {
    wfm_header
    cat <<'EOF'
echo "via=$VIA"
[ -f "$R/etc/upstart/system_setup.conf" ] && echo stock=1 || echo stock=0
echo "kernel=$(uname -r 2>/dev/null)"
ota_busy && echo ota=1 || echo ota=0
display_busy && echo display=1 || echo display=0
echo "p1start=$(p1_start)"
echo "boot=$(boot_why "$(hex "$DISK" "$OFF" 512)")"
echo "mounted=$(fat_mounts)"
echo "attached=$(attached)"
echo "loops=$(loops)"
loop_major && echo loopmajor=1 || echo loopmajor=0
echo "devfs=$(dev_fstype)"
FL="$(free_loop)" && echo "freeloop=$R/dev/loop/$FL" || echo freeloop=
[ -n "$FL" ] && echo "loopnode=$(node_plan "$FL")"
echo "kdir=${K#"$R"}"
if [ -n "$K" ]; then
    B="$K/$BKSUB"
    [ -f "$B/$BKFILE" ] && echo "bak=$(md5 "$B/$BKFILE")" || echo bak=none
    [ -f "$B/$REGFILE" ] && echo "region=$(fsize "$B/$REGFILE")" || echo region=none
    [ -f "$K/splash.png" ] && echo "devsplash=$(md5 "$K/splash.png")" || echo devsplash=none
    df -k "$K" 2>/dev/null | tail -n 1 | awk '{ print "ufree=" $4 }'
fi
P="$R/opt/amazon/low_level_screens/splash.png"
[ -f "$P" ] && echo "p1splash=$(md5 "$P")" || echo p1splash=none
W="$(pre_why)"
echo "pre=$W"
[ -z "$W" ] || exit 0
# the read-only look inside
OUT="$OUT.facts"
guard tmp
if attach ro && fat_mount ro; then
    F="$MNT/$REL"
    [ -f "$F" ] && echo "cur=$(md5 "$F")" || echo cur=none
    [ -f "$F" ] && echo "cursize=$(fsize "$F")"
    [ -e "$F.kindling-tmp" ] && echo tmp=1 || echo tmp=0
    ls "$MNT"/waveform_to_use/*.wrf* >/dev/null 2>&1 && echo wave=1 || echo wave=0
    df -k "$MNT" 2>/dev/null | tail -n 1 | awk '{ print "ffree=" $4 }'
    echo probe=ok
else
    echo probe=fail
fi
release && echo released=1 || echo released=0
exit 0
EOF
}

# The facts a dry run pretends to see: stock, Amazon's file, no backups.
wfm_dry_facts() {
    printf 'via=stock\nstock=1\nkernel=3.0.35-lab126\nota=0\ndisplay=0\np1start=%s\nboot=\nmounted=\nattached=\nloops= loop0=/dev/mmcblk0p4@8192\nloopmajor=1\ndevfs=tmpfs\nfreeloop=/dev/loop/9\nloopnode=present\nkdir=/mnt/base-us/kindling\nbak=none\nregion=none\ndevsplash=none\nufree=999999\np1splash=none\npre=\ncur=%s\ncursize=23693\ntmp=0\nwave=1\nffree=3400\nprobe=ok\nreleased=1\n' \
        "$WFM_END" "$AMAZON_WFM_SPLASH_MD5"
}

# Host: every check of the facts that both scripts need. $1 = "missing-ok":
# a FAT without splash.raw.gz is fine (uninstall puts one back).
wfm_check_facts() {
    [ "$(fact stock)" = 1 ] ||
        die "no stock root on $(target) (neither / nor /proc/1/root has /etc/upstart/system_setup.conf); refusing"
    [ "$(fact ota)" = 0 ] || die "an OTA update is running on the device; try again later"
    [ "$(fact display)" = 0 ] ||
        die "the stock display job is running (mid-boot; it mounts this FAT itself); wait a minute and retry"
    [ "$(fact p1start)" = "$WFM_END" ] ||
        die "p1 does not start at byte $WFM_END on the device (sysfs: $(fact p1start)): unknown flash layout; refusing"
    [ -z "$(fact boot)" ] || die "the region at byte $WFM_OFFSET is not the waveform FAT: $(fact boot); refusing"
    [ -z "$(fact mounted)" ] ||
        die "the waveform FAT is mounted right now:$(fact mounted) (stock display job mid-boot, or Amazon's wfm_mount); refusing"
    [ -z "$(fact attached)" ] ||
        die "a loop device is already attached at byte $WFM_OFFSET:$(fact attached) (an interrupted run? the display job?). Reboot the Kindle (a normal reboot), then retry; refusing"
    [ "$(fact loopmajor)" = 1 ] || die "the device's /proc/devices lists no '7 loop' block major; refusing"
    [ -n "$(fact freeloop)" ] ||
        die "no free loop device on the device: loop$WFM_LOOP_FIRST-loop$WFM_LOOP_LAST are all bound (sysfs:$(fact loops)); refusing"
    case "$(fact loopnode)" in
        present|mknod) ;;
        *) die "cannot use $(fact freeloop): $(fact loopnode | sed 's/^no: //'); refusing" ;;
    esac
    [ -z "$(fact pre)" ] || die "device check failed: $(fact pre); refusing"
    [ "$(fact released)" = 1 ] ||
        die "the read-only look inside the FAT could not umount / losetup -d (see the device lines above). Reboot the Kindle (a normal reboot) before anything else; refusing"
    [ "$(fact probe)" = ok ] ||
        die "could not look inside the waveform FAT read-only (losetup -r / mount -o ro): see the device lines above; refusing"
    [ "$(fact wave)" = 1 ] ||
        die "the FAT has no waveform_to_use/*.wrf*: not the waveform partition we know; refusing"
    [ -n "$(fact kdir)" ] ||
        die "no kindling/ directory on the user storage (/mnt/base-us or /mnt/us) for the backups; refusing"
    [ -n "$(fact cur)" ] || die "could not read the FAT's $WFM_REL; refusing"
    [ "$(fact cur)" != none ] || [ "${1:-}" = missing-ok ] ||
        die "no $WFM_REL in the FAT (deleted? recovery-util then shows its built-in Amazon logo). Restore it with scripts/uninstall-wfm-splash.sh first; refusing"
    [ "$(fact tmp)" = 1 ] && warn "a leftover $WFM_REL.kindling-tmp is in the FAT (an interrupted run); it is removed on the way"
    return 0
}

# Host: the device lines of a script's output.
wfm_show() { printf '%s\n' "$1" | sed '/^$/d; s/^/   device: /'; }

# Remote script: put SRC (a file in the stock root, md5 WANT) in place of the
# FAT's splash.raw.gz (md5 CUR): tmp + md5 + mv + sync + md5, release, then
# attach and mount read-only again and compare the md5.
# $1 = SRC (device path, may use $R/$K), $2 = WANT, $3 = CUR.
wfm_write_script() {
    wfm_header
    printf 'SRC="%s"\nWANT=%s\nCUR=%s\n' "$1" "$2" "$3"
    cat <<'EOF'
guard
W="$(pre_why)"; [ -z "$W" ] || { echo "ERR $W"; exit 3; }
[ "$(md5 "$SRC")" = "$WANT" ] || { echo "ERR $SRC changed on the device (md5 $(md5 "$SRC"), want $WANT)"; exit 3; }
attach rw || exit 4
fat_mount rw || exit 4
F="$MNT/$REL"; T="$F.kindling-tmp"
if [ "$CUR" = none ]; then [ ! -e "$F" ] || { echo "ERR $REL appeared since the check; re-run"; exit 5; }
else [ "$(md5 "$F")" = "$CUR" ] || { echo "ERR $REL changed since the check (md5 $(md5 "$F"), was $CUR); re-run"; exit 5; }
fi
rm -f "$T"
cp "$SRC" "$T" && sync || { echo "ERR copy into the FAT failed"; exit 6; }
[ "$(md5 "$T")" = "$WANT" ] || { echo "ERR checksum mismatch in the FAT ($REL.kindling-tmp)"; exit 6; }
mv -f "$T" "$F" && sync || { echo "ERR rename in the FAT failed"; exit 7; }
G="$(md5 "$F")"
[ "$G" = "$WANT" ] || { echo "ERR checksum mismatch on $REL after the rename (md5 $G)"; exit 7; }
release || exit 8
echo "INFO written, released; checking again read-only"
attach ro || exit 9
fat_mount ro || exit 9
G="$(md5 "$F")"
[ "$G" = "$WANT" ] || { echo "ERR read back md5 $G, want $WANT"; exit 9; }
echo "OK written $WANT"
exit 0
EOF
}

# Remote script: the one-time backups on the user storage, before anything
# changes: the FAT's splash.raw.gz (md5 CUR) as kindling/wfm-backup/
# splash.raw.gz.amazon, and with REGION=1 the whole region, read-only:
#   dd if=/dev/mmcblk0 bs=1024 skip=28932 count=3836
# (tmp + checks + rename; an existing backup is NEVER overwritten). The FAT
# is only attached and mounted read-only here. $1 = CUR, $2 = REGION (0|1).
wfm_backup_script() {
    wfm_header
    printf 'CUR=%s\nREGION=%s\n' "$1" "$2"
    cat <<'EOF'
guard
[ -n "$K" ] || { echo "ERR no kindling/ on the user storage"; exit 3; }
B="$K/$BKSUB"
mkdir -p "$B" || { echo "ERR mkdir $B failed"; exit 3; }
W="$(pre_why)"; [ -z "$W" ] || { echo "ERR $W"; exit 3; }
if [ "$REGION" = 1 ] && [ ! -e "$B/$REGFILE" ]; then
    # The arithmetic once more, on the device: the read must end where p1 starts.
    [ $((SKIP * BS)) = "$OFF" ] && [ $(((SKIP + COUNT) * BS)) = "$END" ] && [ $((COUNT * BS)) = "$SIZE" ] &&
        [ "$(p1_start)" = "$END" ] || { echo "ERR region arithmetic does not hold; no backup"; exit 4; }
    rm -f "$B/$REGFILE.tmp"
    dd if="$DISK" of="$B/$REGFILE.tmp" bs="$BS" skip="$SKIP" count="$COUNT" 2>/dev/null && sync ||
        { rm -f "$B/$REGFILE.tmp"; echo "ERR region backup: the read failed"; exit 4; }
    [ "$(fsize "$B/$REGFILE.tmp")" = "$SIZE" ] || { rm -f "$B/$REGFILE.tmp"; echo "ERR region backup has the wrong size"; exit 4; }
    [ "$(hex "$B/$REGFILE.tmp" 0 512)" = "$(hex "$DISK" "$OFF" 512)" ] ||
        { rm -f "$B/$REGFILE.tmp"; echo "ERR region backup does not start with the FAT boot sector"; exit 4; }
    [ ! -e "$B/$REGFILE" ] || { rm -f "$B/$REGFILE.tmp"; echo "ERR $REGFILE appeared meanwhile; not touching it"; exit 4; }
    mv "$B/$REGFILE.tmp" "$B/$REGFILE" && sync || { echo "ERR rename of the region backup failed"; exit 4; }
    echo "INFO region backup: $BKSUB/$REGFILE ($SIZE bytes, md5 $(md5 "$B/$REGFILE"))"
fi
if [ ! -e "$B/$BKFILE" ]; then
    attach ro || exit 5
    fat_mount ro || exit 5
    F="$MNT/$REL"
    [ "$(md5 "$F")" = "$CUR" ] || { echo "ERR $REL changed since the check; re-run"; exit 5; }
    rm -f "$B/$BKFILE.tmp"
    cp "$F" "$B/$BKFILE.tmp" && sync || { echo "ERR backup copy failed"; exit 5; }
    [ "$(md5 "$B/$BKFILE.tmp")" = "$CUR" ] || { rm -f "$B/$BKFILE.tmp"; echo "ERR checksum mismatch on the backup (tmp)"; exit 5; }
    [ ! -e "$B/$BKFILE" ] || { rm -f "$B/$BKFILE.tmp"; echo "ERR $BKFILE appeared meanwhile; not touching it"; exit 5; }
    mv "$B/$BKFILE.tmp" "$B/$BKFILE" && sync || { echo "ERR rename of the backup failed"; exit 5; }
    [ "$(md5 "$B/$BKFILE")" = "$CUR" ] || { echo "ERR checksum mismatch on $BKFILE"; exit 5; }
    echo "INFO backed up the FAT's $REL as $BKSUB/$BKFILE (md5 $CUR)"
fi
echo "OK backups"
exit 0
EOF
}

# Host: advice whenever the FAT's state could not be confirmed.
wfm_unknown_state() {
    cat >&2 <<EOF
ERROR: $1
       The state of the waveform FAT is UNKNOWN. When $(target) is reachable again:
         * re-run $2 --check-only (read-only), then $2 (idempotent);
         * if it says a loop is still attached, reboot the Kindle (a normal
           reboot) first. A missing or broken images/splash.raw.gz is not
           fatal: recovery-util then draws its built-in Amazon logo and the
           boot goes on (docs/RECOVERY.md).
       The device-side log of the last attempt: $WFM_OUT_REL (stock tmpfs)
EOF
    exit 1
}

# Host: after a dropped or failed write, ask again. Sets FACTS.
wfm_requery() {
    FACTS="$(wfm_capture "$(wfm_facts_script)
[ -f \"\$R$WFM_OUT_REL\" ] && sed 's/^/log=/' \"\$R$WFM_OUT_REL\"
exit 0" "$(wfm_dry_facts)" "$WFM_LABEL_FACTS")" || wfm_unknown_state "$1, and the device does not answer any more" "$2"
    _log="$(printf '%s\n' "$FACTS" | sed -n 's/^log=//p')"
    [ -n "$_log" ] && printf '%s\n' "$_log" | sed 's/^/   device log: /'
    [ -z "$(fact attached)$(fact mounted)" ] ||
        wfm_unknown_state "$1; a loop is still attached or mounted:$(fact attached)$(fact mounted)" "$2"
    [ "$(fact released)" = 1 ] ||
        die "the read-only look inside the FAT could not umount / losetup -d (see the device lines above). Reboot the Kindle (a normal reboot) before anything else; refusing"
    [ "$(fact probe)" = ok ] || wfm_unknown_state "$1, and the FAT cannot be read now ($(fact pre))" "$2"
}

# Host: fetch a device file (stock path $1, md5 $2) to the host as $3; never
# overwrites a host copy with other content (that one is kept, the new one
# goes next to it as $3.<md5>).
wfm_fetch() {
    _dst="$3"
    if [ -f "$_dst" ]; then
        [ "$(md5sum <"$_dst" | cut -d' ' -f1)" = "$2" ] && { say "host copy present: $_dst"; return 0; }
        _dst="$3.$2"
        warn "$3 exists on the host with other content; kept, this one goes to $_dst"
        [ -f "$_dst" ] && [ "$(md5sum <"$_dst" | cut -d' ' -f1)" = "$2" ] && return 0
    fi
    if [ "$DRY_RUN" = 1 ]; then
        printf '[dry-run] ssh %s cat %s > %s\n' "$(target)" "$(squote "$REMOTE_ROOT$(wfm_pfx)$1")" "$_dst"
        return 0
    fi
    mkdir -p "$(dirname "$_dst")" || return 1
    remote_exec "cat $(squote "$REMOTE_ROOT$(wfm_pfx)$1")" >"$_dst.part" || { rm -f "$_dst.part"; return 1; }
    [ "$(md5sum <"$_dst.part" | cut -d' ' -f1)" = "$2" ] || { rm -f "$_dst.part"; return 1; }
    mv "$_dst.part" "$_dst" && say "fetched to the host: $_dst"
}
