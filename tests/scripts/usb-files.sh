#!/bin/sh
# shellcheck shell=sh
#
# Host tests for the USB port (Settings > Network > USB usage,
# docs/plans/2026-12-02-usb-files.md, Task 3):
#   /etc/sv/usb/run              network | files | none (KINDLING_USB_MODE);
#                                files: link detection, eject / unplug ->
#                                detach, a computer closes the reader;
#                                /run/kindling-usb + "usb" on the events FIFO
#   /etc/sv/usb/finish           books taken back when the service stops
#   /usr/sbin/kindling-usbfiles  attach | detach | status (around a stub
#                                kindling-docimg mount|umount, KINDLING_DOCIMG)
# Sandbox: sysfs and /proc under KINDLING_SYSROOT, storage under
# KINDLING_STORAGE, the settings file read through the real
# /usr/sbin/kindling-setting. modprobe/rmmod/kindling-docimg/pidof/kill/...
# are stubs that log their call to $LOG; kindling-docimg mount|umount keeps a
# fake /proc/mounts, modprobe and rmmod the fake /proc/modules. The files loop runs one pass (KINDLING_USB_ONCE=1).
#
# Usage: tests/scripts/usb-files.sh   (TEST_SH=dash to pick the shell)

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
OVL="$ROOT/board/kindle/pw2/rootfs-overlay"

if [ -z "${TEST_SH:-}" ]; then
    if command -v busybox >/dev/null 2>&1; then TEST_SH="busybox sh"
    elif command -v dash >/dev/null 2>&1; then TEST_SH="dash"
    else TEST_SH="sh"; fi
fi

PASS=0
FAIL=0
SB="$(mktemp -d "${TMPDIR:-/tmp}/kindling-usb.XXXXXX")" || exit 1
READER=
trap '[ -n "$READER" ] && kill "$READER" 2>/dev/null; rm -rf "$SB"' EXIT
LOG="$SB/calls"

UDC="$SB/sys/devices/platform/fsl-usb2-udc/gadget"
LUN="$UDC/gadget-lun0/file"
CHG="$SB/sys/class/power_supply/max77696-charger"
STORAGE="$SB/storage"
IMG="$STORAGE/kindling/documents.img"
MNT="$STORAGE/documents"
MOUNTS="$SB/proc/mounts"
MODULES="$SB/proc/modules"

export KINDLING_SYSROOT="$SB"
export KINDLING_STORAGE="$STORAGE"
export KINDLING_SETTINGS="$SB/settings.conf"
export KINDLING_USB_STATE="$SB/run/kindling-usb"
export KINDLING_EVENTS="$SB/run/events"
export KINDLING_NOSUSPEND="$SB/run/nosuspend"
export KINDLING_USBFILES_LOCK="$SB/run/usbfiles.lock"
export KINDLING_USBFILES_DIRTY="$SB/run/usbfiles.dirty"
export KINDLING_USBFILES="$SB/bin/kindling-usbfiles"
export KINDLING_KILL="$SB/bin/kill"
export KINDLING_DOCIMG="$SB/bin/kindling-docimg"
export KINDLING_USB_ONCE=1

mkdir -p "$SB/bin" "$SB/proc" "$SB/run" "$SB/sys/class/net" "$CHG" "$STORAGE/kindling" "$MNT"

stub() { # stub <name> [body]
    printf '#!/bin/sh\necho "%s $*" >> "%s"\n%s\n' "$1" "$LOG" "${2:-}" > "$SB/bin/$1"
    chmod +x "$SB/bin/$1"
}
for s in sync usleep insmod kindling-usbinet route; do stub $s; done
# sleep ends the network loop (usb0 gone)
stub sleep 'rm -rf "'"$SB"'/sys/class/net/usb0"'
stub logger 'exit 0'
stub kill
stub kindling-devname 'echo sams-kindle'
stub ifconfig
stub pidof '[ -n "${STUB_PIDOF:-}" ] || exit 1; echo "$STUB_PIDOF"'
# modprobe: one log line per argument too; loading a gadget makes its sysfs
stub modprobe 'for a; do echo "modprobe-arg $a" >> "'"$LOG"'"; done
case $1 in
g_ether) mkdir -p "'"$SB"'/sys/class/net/usb0" ;;
g_file_storage) mkdir -p "'"$UDC"'/gadget-lun0"; : > "'"$LUN"'"; echo 0 > "'"$UDC"'/connected" ;;
esac
echo "$1 1 0 - Live 0x0" >> "'"$MODULES"'"'
stub rmmod 'grep -v "^$1 " "'"$MODULES"'" > "'"$MODULES"'.t"; mv "'"$MODULES"'.t" "'"$MODULES"'"
[ "$1" = g_ether ] && rm -rf "'"$SB"'/sys/class/net/usb0"; exit 0'
# kindling-docimg umount|mount (Task 2's contract): umount fails with its
# "busy: ..." line when STUB_DOCIMG_BUSY is set; mount refuses while
# kindling-usbfiles status says attached, fails with STUB_DOCIMG_MOUNT_FAIL
stub kindling-docimg 'case $1 in
umount)
    if [ -n "${STUB_DOCIMG_BUSY:-}" ]; then
        echo "kindling-docimg: umount failed" >&2; echo "busy: $STUB_DOCIMG_BUSY" >&2; exit 1
    fi
    grep -v "^[^ ]* '"$MNT"' " "'"$MOUNTS"'" > "'"$MOUNTS"'.t"; mv "'"$MOUNTS"'.t" "'"$MOUNTS"'"
    echo "kindling-docimg: unmounted" >&2 ;;
mount)
    if [ "$("$KINDLING_USBFILES" status)" = attached ]; then
        echo "kindling-docimg: the books image is exported over USB: not mounted" >&2; exit 1
    fi
    if [ -n "${STUB_DOCIMG_MOUNT_FAIL:-}" ]; then
        echo "kindling-docimg: fsck.vfat found errors" >&2; echo "$STUB_DOCIMG_MOUNT_FAIL" >&2; exit 1
    fi
    grep -q " '"$MNT"' " "'"$MOUNTS"'" || echo "/dev/loop/8 '"$MNT"' vfat rw 0 0" >> "'"$MOUNTS"'" ;;
esac'

# sandboxed copies of the overlay scripts
prep() { # prep <overlay path> <sandbox file>
    sed -e "s#/usr/sbin/kindling-setting#$SB/bin/kindling-setting#g" \
        -e "s#/usr/sbin/kindling-usbinet#$SB/bin/kindling-usbinet#g" \
        -e "s#/usr/sbin/kindling-devname#$SB/bin/kindling-devname#g" \
        -e "s#/sys/class/net#$SB/sys/class/net#g" \
        "$OVL/$1" > "$2"
}
prep etc/sv/usb/run "$SB/run.sh"
prep etc/sv/usb/finish "$SB/finish.sh"
printf '#!/bin/sh\nexec %s "%s" "$@"\n' "$TEST_SH" "$OVL/usr/sbin/kindling-setting" > "$SB/bin/kindling-setting"
# the real helper, run with the shell under test; its calls are logged
printf '#!/bin/sh\necho "kindling-usbfiles $*" >> "%s"\nexec %s "%s" "$@"\n' \
    "$LOG" "$TEST_SH" "$OVL/usr/sbin/kindling-usbfiles" > "$SB/bin/kindling-usbfiles"
chmod +x "$SB/bin/kindling-setting" "$SB/bin/kindling-usbfiles"

svc() { : > "$LOG"; PATH="$SB/bin:$PATH" $TEST_SH "$SB/run.sh" > "$SB/out" 2>&1; RC=$?; }
usbfiles() { : > "$LOG"; PATH="$SB/bin:$PATH" "$SB/bin/kindling-usbfiles" "$@" > "$SB/out" 2> "$SB/err"; RC=$?; }
ok()   { PASS=$((PASS + 1)); echo "  ok   - $1"; }
bad()  { FAIL=$((FAIL + 1)); echo "  FAIL - $1"; sed 's/^/         /' "$LOG" "$SB/out" "$SB/err" 2>/dev/null; }
called()     { if grep -q "$2" "$LOG"; then ok "$1"; else bad "$1"; fi; }
not_called() { if grep -q "$2" "$LOG"; then bad "$1"; else ok "$1"; fi; }
check() { if eval "$2"; then ok "$1"; else bad "$1"; fi; }
in_order() { # in_order <desc> <pattern>...
    d=$1; shift
    n=0
    for p in "$@"; do
        m=$(grep -n "$p" "$LOG" | head -n 1 | cut -d: -f1)
        if [ -z "$m" ] || [ "$m" -le "$n" ]; then bad "$d"; return; fi
        n=$m
    done
    ok "$d"
}
settings() { printf '%s\n' "$@" > "$KINDLING_SETTINGS"; }
state_is() { [ "$(cat "$KINDLING_USB_STATE" 2>/dev/null)" = "$(printf 'mode=%s\nlink=%s\nmedium=%s' "$1" "$2" "$3")" ]; }
prev_state() { printf 'mode=%s\nlink=%s\nmedium=%s\n' "$1" "$2" "$3" > "$KINDLING_USB_STATE"; }
lun() { cat "$LUN" 2>/dev/null; }

# The books image: a FAT32 boot sector (bytes/sector 512 at offset 11,
# 32 reserved sectors at 14, "FAT32" at 82) and FAT[1] at 512*32+4; its top
# byte 0x0f = clean, 0x07 = dirty (the computer has it mounted).
FAT1_HI=$((512 * 32 + 7))
poke() { # poke <offset> <printf octal escapes>
    printf "$2" | dd of="$IMG" bs=1 seek="$1" conv=notrunc 2>/dev/null
}
mkimg() {
    dd if=/dev/zero of="$IMG" bs=512 count=40 2>/dev/null
    poke 11 '\000\002'; poke 14 '\040\000'; poke 82 'FAT32   '
    poke $((FAT1_HI - 3)) '\377\377\377\017'
}
host_dirty() { poke $FAT1_HI '\007'; }
host_clean() { poke $FAT1_HI '\017'; }

# events FIFO with a reader holding it open (as the launcher does)
mkfifo "$KINDLING_EVENTS"
: > "$SB/events.out"
( exec 3<>"$KINDLING_EVENTS"; while IFS= read -r l <&3; do echo "$l" >> "$SB/events.out"; done ) &
READER=$!
fifo_reset() { : > "$SB/events.out"; }
fifo_got_usb() {
    i=0
    while [ $i -lt 20 ]; do
        grep -qx usb "$SB/events.out" && return 0
        sleep 0.1; i=$((i + 1))
    done
    return 1
}

# fresh device: nothing loaded, unplugged, books image mounted
reset() {
    : > "$MODULES"
    rm -rf "$UDC" "$SB/sys/class/net/usb0" "$KINDLING_USBFILES_LOCK" "$SB"/proc/[0-9]*
    rm -f "$KINDLING_USB_STATE" "$KINDLING_NOSUSPEND" "$KINDLING_SETTINGS" "$KINDLING_USBFILES_DIRTY"
    echo 0 > "$CHG/online"
    mkimg; : > "$STORAGE/kindling/documents.migrated"
    echo "/dev/loop/8 $MNT vfat rw,noatime 0 0" > "$MOUNTS"
    unset STUB_PIDOF STUB_DOCIMG_BUSY STUB_DOCIMG_MOUNT_FAIL
    fifo_reset
}
# files mode, gadget loaded (empty LUN), computer link $1 (1/0), charger $2
files_gadget() {
    mkdir -p "$UDC/gadget-lun0"
    : > "$LUN"
    echo "$1" > "$UDC/connected"
    echo "$2" > "$CHG/online"
    echo "g_file_storage 1 0 - Live 0x0" > "$MODULES"
    settings KINDLING_USB_MODE=files
}
# the state after `kindling-usbfiles attach`: image on the drive, not mounted
attached() {
    printf '%s\n' "$IMG" > "$LUN"
    : > "$KINDLING_NOSUSPEND"
    : > "$MOUNTS"
}
mounted() { grep -q "^/dev/loop/[0-9]* $MNT " "$MOUNTS"; }

echo "usb/run: network mode"
reset
svc
check "network mode unchanged: g_ether loaded" 'grep -q "^modprobe-arg g_ether$" "$LOG"'
called "network mode unchanged: iProduct is the device name" '^modprobe-arg iProduct=sams-kindle$'
called "network mode unchanged: iManufacturer" '^modprobe-arg iManufacturer=Code Kindling$'
called "network mode unchanged: MACs" '^modprobe g_ether host_addr=02:4b:49:4e:44:48 dev_addr=02:4b:49:4e:44:4c '
called "network mode unchanged: usb0 addressed" '^ifconfig usb0 192.168.15.244 netmask 255.255.255.0 up$'
called "network mode unchanged: kindling-usbinet apply" '^kindling-usbinet apply$'
not_called "network mode unchanged: no mass storage" 'g_file_storage'
check "network mode: state mode=network" 'state_is network none none'
check "network mode: FIFO got usb" fifo_got_usb
reset
settings KINDLING_USB_MODE=bogus
svc
check "unknown USB usage value: network" 'grep -q "^modprobe g_ether " "$LOG"'

reset
files_gadget 1 1
attached
rm -f "$KINDLING_SETTINGS"
svc
in_order "network after files: books taken back, then g_file_storage unloaded, then g_ether" \
    '^kindling-usbfiles detach --force$' '^rmmod g_file_storage$' '^modprobe g_ether '
check "network after files: LUN cleared, books mounted" '[ -z "$(lun)" ] && mounted'

echo "usb/run: files mode"
reset
echo "g_ether 1 0 - Live 0x0" > "$MODULES"
mkdir -p "$SB/sys/class/net/usb0"
settings KINDLING_USB_MODE=files KINDLING_USB_INET=1
svc
in_order "files mode loads empty gadget: usb0 down, g_ether out, g_file_storage in" \
    '^ifconfig usb0 down$' '^rmmod g_ether$' '^modprobe g_file_storage removable=1$'
not_called "files mode loads empty gadget: no file= (no medium)" 'file='
called "files mode: kindling-usbinet apply (drops the usb0 route)" '^kindling-usbinet apply$'
check "files mode: state mode=files link=none medium=none" 'state_is files none none'
check "files mode: FIFO got usb" fifo_got_usb
check "files mode: run exits 0 after one pass" '[ "$RC" = 0 ]'
fifo_reset
svc
not_called "files mode, gadget already loaded: not reloaded" '^modprobe'
check "files mode, no change: no FIFO line" '! fifo_got_usb'

reset
files_gadget 0 1
STUB_PIDOF=77 svc
check "charger only stays waiting: link=charger" 'state_is files charger none'
not_called "charger only stays waiting: no SIGTERM" '^kill'
not_called "charger only stays waiting: no attach/detach" '^kindling-usbfiles'

reset
files_gadget 1 1
prev_state files none none
STUB_PIDOF=77 svc
called "host stops the reader: kill -TERM 77" '^kill -TERM 77$'
check "host: state link=host medium=none" 'state_is files host none'
check "host: FIFO got usb" fifo_got_usb
not_called "host: the service does not attach" '^kindling-usbfiles attach'
STUB_PIDOF=77 svc
not_called "host still there: reader not signalled again" '^kill'
svc
not_called "host, no reader: no kill" '^kill'

reset
files_gadget 1 1
prev_state files host attached
attached
: > "$LUN"            # the computer ejected the drive
svc
called "eject detaches: kindling-usbfiles detach --force" '^kindling-usbfiles detach --force$'
called "eject detaches: logged as host-eject" '^logger -t kindling-usbfiles .*detached (host-eject, forced)'
check "eject detaches: books mounted again" mounted
check "eject detaches: state medium=none" 'state_is files host none'
check "eject detaches: FIFO got usb" fifo_got_usb
check "eject detaches: suspend allowed again" '[ ! -e "$KINDLING_NOSUSPEND" ]'

reset
files_gadget 1 1
prev_state files host attached
attached
fifo_reset
svc
not_called "attached, computer there: no detach" '^kindling-usbfiles detach'
not_called "attached, computer there: no attach" '^kindling-usbfiles attach'
check "attached: state medium=attached" 'state_is files host attached'

reset
files_gadget 1 1
prev_state files host attached
attached
echo 0 > "$UDC/connected"   # cable pulled: no eject, LUN file stays set
echo 0 > "$CHG/online"
svc
called "unplug while attached detaches" '^kindling-usbfiles detach --force$'
called "unplug while attached: logged as unplug" '^logger -t kindling-usbfiles .*detached (unplug, forced)'
check "unplug while attached: LUN cleared, docimg mount, mounted" \
    '[ -z "$(lun)" ] && grep -q "^kindling-docimg mount$" "$LOG" && mounted'
check "unplug while attached: state link=none medium=none" 'state_is files none none'

reset
files_gadget 1 1
attached
: > "$LUN"
mkdir -p "$KINDLING_USBFILES_LOCK"
svc
not_called "attach/detach running (lock held): the service waits" '^kindling-usbfiles'
rmdir "$KINDLING_USBFILES_LOCK"

reset
files_gadget 1 1
rm -f "$UDC/connected"
svc
check "no connected attribute: link=unknown" 'state_is files unknown none'
attached
echo 0 > "$CHG/online"
svc
called "link unknown, cable gone: detach" '^kindling-usbfiles detach --force$'

echo "usb/run: Mac eject (FAT clean bit)"
reset
files_gadget 1 1
prev_state files host attached
attached
host_dirty            # the Mac mounted the volume
svc
not_called "mac: dirty alone does not detach" '^kindling-usbfiles detach'
check "mac: dirty seen during this attach" '[ -e "$KINDLING_USBFILES_DIRTY" ]'
called "mac: the mount is logged" '^logger -t kindling-usb .*mounted the drive'
check "mac: state still medium=attached" 'state_is files host attached'
fifo_reset
host_clean            # the Mac ejected: clean bit back, LUN file still set
svc
called "mac eject: dirty then clean detaches (--force)" '^kindling-usbfiles detach --force$'
called "mac eject: logged as host-clean" '^logger -t kindling-usbfiles .*detached (host-clean, forced)'
check "mac eject: LUN cleared, books mounted" '[ -z "$(lun)" ] && mounted'
check "mac eject: state medium=none" 'state_is files host none'
check "mac eject: FIFO got usb" fifo_got_usb
check "mac eject: dirty marker gone" '[ ! -e "$KINDLING_USBFILES_DIRTY" ]'

reset
files_gadget 1 1
prev_state files host attached
attached
svc
svc
not_called "clean without dirty does not detach" '^kindling-usbfiles detach'
check "clean without dirty: still attached" '[ "$(lun)" = "$IMG" ] && state_is files host attached'

reset
files_gadget 1 1
prev_state files host attached
attached
host_dirty
svc
echo 0 > "$UDC/connected"; echo 0 > "$CHG/online"   # yanked while mounted
svc
called "unplug while dirty force-detaches" '^kindling-usbfiles detach --force$'
check "unplug while dirty: LUN cleared, books mounted" '[ -z "$(lun)" ] && mounted'

reset
files_gadget 1 1
: > "$KINDLING_USBFILES_DIRTY"   # left over, nothing attached
svc
check "nothing attached: stale dirty marker removed" '[ ! -e "$KINDLING_USBFILES_DIRTY" ]'

echo "usb/run: usb0 never named when it does not exist"
reset
files_gadget 1 1
attached
svc
finish_sh() { PATH="$SB/bin:$PATH" $TEST_SH "$SB/finish.sh" >> "$SB/out" 2>&1; }
finish_sh
svc
not_called "files mode, no usb0: no modprobe g_ether" '^modprobe g_ether'
not_called "files mode, no usb0: no insmod g_ether" '^insmod.*g_ether'
not_called "files mode, no usb0: no ifconfig usb0" '^ifconfig usb0'
not_called "files mode, no usb0: nothing names usb0" 'usb0'

echo "usb/run: none mode"
reset
files_gadget 0 1
echo "g_ether 1 0 - Live 0x0" >> "$MODULES"
mkdir -p "$SB/sys/class/net/usb0"
settings KINDLING_USB_MODE=none
svc
called "none mode: g_ether unloaded" '^rmmod g_ether$'
called "none mode: g_file_storage unloaded" '^rmmod g_file_storage$'
not_called "none mode: no gadget loaded" '^modprobe'
check "none mode: state mode=none" 'state_is none none none'
check "none mode: FIFO got usb" fifo_got_usb

echo "usb/finish"
finish() { : > "$LOG"; PATH="$SB/bin:$PATH" $TEST_SH "$SB/finish.sh" > "$SB/out" 2>&1; }
reset
files_gadget 1 1
attached
host_dirty            # the computer still has it mounted
finish
not_called "finish, no usb0: usb0 left alone" 'usb0'
called "finish force-detaches (even while dirty)" '^kindling-usbfiles detach --force$'
called "finish: logged as service-stop" '^logger -t kindling-usbfiles .*detached (service-stop, forced)'
check "finish while attached: mounted again" mounted
mkdir -p "$SB/sys/class/net/usb0"
finish
called "finish, usb0 there: usb0 down" '^ifconfig usb0 down$'
rmdir "$SB/sys/class/net/usb0"
finish
not_called "finish, idle: no detach" '^kindling-usbfiles'

echo "kindling-usbfiles"
reset
files_gadget 1 1
usbfiles attach
check "attach: exit 0" '[ "$RC" = 0 ]'
called "attach: kindling-docimg umount" '^kindling-docimg umount$'
check "attach: LUN file = image path" '[ "$(lun)" = "$IMG" ]'
check "attach: not mounted any more" '! mounted'
check "attach: suspend guard flag" '[ -e "$KINDLING_NOSUSPEND" ]'
check "attach: lock released" '[ ! -e "$KINDLING_USBFILES_LOCK" ]'
usbfiles status
check "attach: status prints attached" '[ "$(cat "$SB/out")" = attached ]'
usbfiles attach
check "attach again: exit 0, nothing done" '[ "$RC" = 0 ] && ! grep -q "^kindling-docimg" "$LOG"'

reset
files_gadget 1 1
STUB_DOCIMG_BUSY="123 kindling-cover" usbfiles attach
check "attach busy exports nothing: exit 1" '[ "$RC" = 1 ]'
check "attach busy: stderr busy: 123 kindling-cover" '[ "$(cat "$SB/err")" = "busy: 123 kindling-cover" ]'
check "attach busy: LUN file empty" '[ -z "$(lun)" ]'
check "attach busy: still mounted" mounted
check "attach busy: no suspend guard" '[ ! -e "$KINDLING_NOSUSPEND" ]'
check "attach busy: lock released" '[ ! -e "$KINDLING_USBFILES_LOCK" ]'
STUB_DOCIMG_BUSY="123 kindling-cover, 456 sh" usbfiles attach
check "attach busy: docimg's busy line passed through" '[ "$(cat "$SB/err")" = "busy: 123 kindling-cover, 456 sh" ]'

reset
files_gadget 1 1
rm -f "$STORAGE/kindling/documents.migrated"
usbfiles attach
check "attach without a finished migration: refused" '[ "$RC" = 1 ] && [ -z "$(lun)" ] && mounted'

reset
files_gadget 1 1
mkdir -p "$KINDLING_USBFILES_LOCK"; echo 99999 > "$KINDLING_USBFILES_LOCK/pid"
usbfiles attach
check "stale lock (dead pid) is taken over" '[ "$RC" = 0 ] && [ "$(lun)" = "$IMG" ]'

reset
files_gadget 1 1
attached
usbfiles detach
check "detach: exit 0" '[ "$RC" = 0 ]'
check "detach: LUN file cleared" '[ -z "$(lun)" ]'
called "detach: kindling-docimg mount (after the LUN was cleared)" '^kindling-docimg mount$'
check "detach: suspend guard removed" '[ ! -e "$KINDLING_NOSUSPEND" ]'
usbfiles status
check "detach: status prints idle" '[ "$(cat "$SB/out")" = idle ]'
usbfiles detach
check "detach again: exit 0, still mounted" '[ "$RC" = 0 ] && mounted'

reset
files_gadget 1 1
usbfiles hostclean
check "hostclean: clean image prints clean" '[ "$RC" = 0 ] && [ "$(cat "$SB/out")" = clean ]'
host_dirty
usbfiles hostclean
check "hostclean: dirty image prints dirty" '[ "$RC" = 0 ] && [ "$(cat "$SB/out")" = dirty ]'
: > "$IMG"
usbfiles hostclean
check "hostclean: not FAT32 -> exit 1, one line" '[ "$RC" = 1 ] && [ ! -s "$SB/out" ] && [ "$(wc -l < "$SB/err")" -eq 1 ]'

reset
files_gadget 1 1
attached
host_dirty
usbfiles detach
check "stop refused while dirty: exit 1" '[ "$RC" = 1 ]'
check "stop refused while dirty: busy line" \
    '[ "$(cat "$SB/err")" = "busy: the computer is using the drive; eject it there" ]'
check "stop refused while dirty: LUN untouched, not mounted" '[ "$(lun)" = "$IMG" ] && ! mounted'
check "stop refused while dirty: suspend guard kept" '[ -e "$KINDLING_NOSUSPEND" ]'
not_called "stop refused while dirty: no docimg mount" '^kindling-docimg'
called "stop refused while dirty: logged" '^logger -t kindling-usbfiles .*detach (stop) refused'
check "stop refused while dirty: lock released" '[ ! -e "$KINDLING_USBFILES_LOCK" ]'
usbfiles detach --force
check "detach --force while dirty: exit 0, LUN cleared, mounted" '[ "$RC" = 0 ] && [ -z "$(lun)" ] && mounted'

reset
files_gadget 1 1
attached
host_dirty; host_clean   # mounted and ejected on the computer
usbfiles detach
check "stop ok when clean: exit 0, LUN cleared, mounted" '[ "$RC" = 0 ] && [ -z "$(lun)" ] && mounted'
called "stop ok when clean: logged with reason stop" '^logger -t kindling-usbfiles .*detached (stop)'
called "attach and detach are logged" '^logger -t kindling-usbfiles .*books mounted again'

reset
files_gadget 1 1
usbfiles attach
called "attach is logged" '^logger -t kindling-usbfiles .*attached '
host_dirty
: > "$KINDLING_USBFILES_DIRTY"
usbfiles detach --bogus
check "detach with an unknown flag: usage, exit 2, nothing done" '[ "$RC" = 2 ] && [ "$(lun)" = "$IMG" ]'

reset
files_gadget 1 1
attached
STUB_DOCIMG_MOUNT_FAIL="books image has errors fsck.vfat could not fix" usbfiles detach
check "detach: docimg mount fails -> exit 1, its reason as one line" \
    '[ "$RC" = 1 ] && [ "$(cat "$SB/err")" = "books image has errors fsck.vfat could not fix" ] && ! mounted'
check "detach: docimg mount fails -> LUN and suspend guard cleared anyway" \
    '[ -z "$(lun)" ] && [ ! -e "$KINDLING_NOSUSPEND" ]'

usbfiles bogus
check "bad argument: usage, exit 2" '[ "$RC" = 2 ] && grep -q usage "$SB/err"'

echo "build wiring"
check "post-build enables usb, not usbnet" \
    'grep -q "^SERVICES=.* usb " "$ROOT/board/kindle/pw2/post-build.sh" && ! grep -q usbnet "$ROOT/board/kindle/pw2/post-build.sh"'
check "no etc/sv/usbnet left" '[ ! -e "$OVL/etc/sv/usbnet" ]'
for f in etc/sv/usb/run etc/sv/usb/finish usr/sbin/kindling-usbfiles; do
    check "$f is executable" "[ -x '$OVL/$f' ]"
    check "sh -n $f" "$TEST_SH -n '$OVL/$f'"
done

echo "usb-files: $PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]
