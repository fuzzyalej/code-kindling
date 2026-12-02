#!/bin/sh
# shellcheck shell=sh
#
# Host tests for /usr/sbin/kindling-docimg boot|mount|umount (the books in
# kindling/documents.img, docs/plans/2026-12-02-usb-files.md, Task 2) and its call in
# /etc/sv/kindling-launcher/run.
#
# Storage is a sandbox dir. mount, umount, losetup, mkfs.vfat, fsck.vfat, df,
# mountpoint, fuser, sync and kindling-splash are stubs that log their call to $LOG
# (generated here, like net-services.sh, because tests/scripts/stubs/mount
# and umount belong to the emergency.sh tests). "Mounting" the image hides
# the target dir as <dir>.under and puts a symlink to $W/img in its place;
# umount undoes it. mkfs.vfat makes a sparse file of the asked size and
# empties $W/img. cp, find, stat, cmp are the host's.
#
# Usage: tests/scripts/docimg.sh   (TEST_SH=dash to pick the shell)

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
OVL="$ROOT/board/kindle/pw2/rootfs-overlay"
SCRIPT="$OVL/usr/sbin/kindling-docimg"

if [ -z "${TEST_SH:-}" ]; then
    if command -v busybox >/dev/null 2>&1; then TEST_SH="busybox sh"
    elif command -v dash >/dev/null 2>&1; then TEST_SH="dash"
    else TEST_SH="sh"; fi
fi

PASS=0
FAIL=0
SB="$(mktemp -d "${TMPDIR:-/tmp}/kindling-docimg.XXXXXX")" || exit 1
trap 'rm -rf "$SB"' EXIT
LOG="$SB/calls"
W="$SB/w"
export W LOG
mkdir -p "$SB/bin"

stub() { # stub <name> [body]
    printf '#!/bin/sh\necho "%s $*" >> "$LOG"\n%s\n' "$1" "${2:-}" > "$SB/bin/$1"
    chmod +x "$SB/bin/$1"
}
stub sync
stub kindling-splash
stub mountpoint 'for a in "$@"; do d=$a; done
[ -L "$d" ] || [ "$d" = "$W/storage" ]'
stub mount 'for a in "$@"; do t=$a; done
if [ -n "${STUB_MOUNT_FAIL:-}" ]; then
    case "$t" in $STUB_MOUNT_FAIL) exit 32 ;; esac
fi
[ -L "$t" ] && exit 32
mkdir -p "$t" && mv "$t" "$t.under" && ln -s "$W/img" "$t"'
stub umount 'for a in "$@"; do t=$a; done
[ "$1" = -l ] && exit 1
if [ -n "${STUB_UMOUNT_FAIL:-}" ]; then
    case "$t" in $STUB_UMOUNT_FAIL) exit 1 ;; esac
fi
[ -L "$t" ] || exit 1
rm -f "$t" && mv "$t.under" "$t"'
# losetup DEV (status): "DEV: 0 FILE" when DEV matches $STUB_LOOP_SHOW
stub losetup '[ "$1" = -d ] && exit 0
if [ $# = 1 ]; then
    case "$1" in ${STUB_LOOP_SHOW:-none}) echo "$1: 0 $W/storage/kindling/documents.img"; exit 0 ;; esac
    exit 1
fi
if [ -n "${STUB_LOOP_BUSY:-}" ]; then
    case "$1" in $STUB_LOOP_BUSY) exit 1 ;; esac
fi
exit 0'
stub mkfs.vfat 'for a in "$@"; do f=$k; k=$a; done
[ -e "$f" ] && exit 1
truncate -s "${k}K" "$f" && rm -rf "$W/img" && mkdir -p "$W/img"
exit "${STUB_MKFS_RC:-0}"'
stub fsck.vfat 'exit "${STUB_FSCK_RC:-0}"'
stub fuser 'echo "${STUB_FUSER:-}"'
# Available = $STUB_DF_STORAGE_KB for the storage, $STUB_DF_IMG_KB otherwise
stub df 'for a in "$@"; do p=$a; done
if [ "$p" = "$W/storage" ]; then k=${STUB_DF_STORAGE_KB:-3072000}; else k=${STUB_DF_IMG_KB:-1048576}; fi
echo "Filesystem           1K-blocks      Used Available Use% Mounted on"
echo "/dev/somedevice-with-a-long-name"
echo "                       9999999         0  $k   0% $p"'
# stat -f -c '%a %S' DIR (kindling-docimg's free space, KINDLING_STATFS):
# the same numbers as the df stub, in 1 KiB blocks
stub statfs 'for a in "$@"; do p=$a; done
if [ "$p" = "$W/storage" ]; then k=${STUB_DF_STORAGE_KB:-3072000}; else k=${STUB_DF_IMG_KB:-1048576}; fi
echo "$k 1024"'
KINDLING_STATFS="$SB/bin/statfs"; export KINDLING_STATFS

ok()   { PASS=$((PASS + 1)); echo "  ok   - $1"; }
bad()  { FAIL=$((FAIL + 1)); echo "  FAIL - $1"; sed 's/^/         /' "$SB/out" "$LOG" 2>/dev/null; }
check() { if eval "$2"; then ok "$1"; else bad "$1"; fi; }
called()     { if grep -q "$2" "$LOG"; then ok "$1"; else bad "$1"; fi; }
not_called() { if grep -q "$2" "$LOG"; then bad "$1"; else ok "$1"; fi; }

ST="$W/storage"
DOCS="$ST/documents"
IMG="$ST/kindling/documents.img"
MARK="$ST/kindling/documents.migrated"
STATE="$W/run/kindling-docimg"

# fresh sandbox: storage with kindling/rootfs.ext3 (200 MB, sparse), empty
# documents/, 3000 MB free
setup() {
    echo "case \"$1\""
    rm -rf "$W"
    mkdir -p "$ST/kindling" "$DOCS" "$W/run" "$W/img"
    truncate -s 200M "$ST/kindling/rootfs.ext3"
    unset STUB_MOUNT_FAIL STUB_LOOP_BUSY STUB_MKFS_RC STUB_FSCK_RC STUB_DF_IMG_KB \
        STUB_UMOUNT_FAIL STUB_LOOP_SHOW STUB_FUSER
    STUB_DF_STORAGE_KB=$((3000 * 1024)); export STUB_DF_STORAGE_KB
}
# an already migrated storage: image + marker, image content in $W/img
migrated() { truncate -s 1G "$IMG"; : > "$MARK"; }
# run [CMD]: kindling-docimg CMD (default boot); status in $RC, stderr in $SB/err
run() {
    : > "$LOG"
    PATH="$SB/bin:$PATH" KINDLING_STORAGE="$ST" KINDLING_DOCIMG_STATE="$STATE" \
        KINDLING_DOCIMG_WORK="$W/run/work" KINDLING_LOOPDIR=/dev/loop \
        KINDLING_USBFILES="$W/kindling-usbfiles" KINDLING_SYSROOT="$W/sys" \
        $TEST_SH "$SCRIPT" "${1:-boot}" > "$SB/out" 2> "$SB/err"
    RC=$?
    cat "$SB/err" >> "$SB/out"
}
state() { grep -qx "$1" "$STATE" 2>/dev/null; }
# the p4 folder: hidden under the mount while the image is mounted
p4docs() { if [ -L "$DOCS" ]; then echo "$DOCS.under"; else echo "$DOCS"; fi; }
empty_dir() { [ -d "$1" ] && [ -z "$(ls -A "$1")" ]; }
no_lazy() { not_called "$1: never umount -l" '^umount -l'; }

# ---------------------------------------------------------------------------
setup "first boot migrates"
mkdir -p "$DOCS/a/x.sdr"
echo "book x" > "$DOCS/a/x.epub"
echo "pos" > "$DOCS/a/x.sdr/x.mbp"
echo "clips" > "$DOCS/My Clippings.txt"
touch -d @1500000000 "$DOCS/a/x.epub"
touch -d @1500000100 "$DOCS/My Clippings.txt"
run
called "image made with label KINDLING, FAT32" "^mkfs.vfat -F 32 -n KINDLING -C $IMG.new "
check "image has a/x.epub" '[ "$(cat "$W/img/a/x.epub" 2>/dev/null)" = "book x" ]'
check "image has a/x.sdr/x.mbp" '[ -f "$W/img/a/x.sdr/x.mbp" ]'
check "image has My Clippings.txt" '[ -f "$W/img/My Clippings.txt" ]'
check "mtimes kept" '[ "$(stat -c %Y "$W/img/a/x.epub")" = 1500000000 ] && [ "$(stat -c %Y "$W/img/My Clippings.txt")" = 1500000100 ]'
check "p4 documents/ empty" 'empty_dir "$(p4docs)"'
check "marker written" '[ -e "$MARK" ]'
check "image renamed, no .new" '[ -f "$IMG" ] && [ ! -e "$IMG.new" ]'
check "state mounted" 'state state=mounted && state imported=0'
check "image mounted on documents/" '[ -L "$DOCS" ]'
called "loop device /dev/loop/8" "^losetup /dev/loop/8 $IMG\$"
called "mounted with p4's vfat options" "^mount -t vfat -o rw,noatime,utf8,shortname=mixed,flush,umask=0022 /dev/loop/8 $DOCS\$"
called "fsck.vfat -a before mounting" "^fsck.vfat -a $IMG\$"
no_lazy "first boot"

setup "size math"
truncate -s 100M "$DOCS/big.pdf"
run
check "free 3000, rootfs 200 -> size_mb=2736" 'state size_mb=2736'
called "mkfs size 2736 MB in KiB" "^mkfs.vfat .* $IMG.new $((2736 * 1024))\$"
check "book copied" '[ "$(stat -c %s "$W/img/big.pdf")" = 104857600 ]'
setup "size math: capped"
STUB_DF_STORAGE_KB=$((5000 * 1024)); export STUB_DF_STORAGE_KB
run
check "free 5000 -> capped at size_mb=4095" 'state size_mb=4095'
check "image below 4294967295 bytes" '[ "$(stat -c %s "$IMG")" -lt 4294967295 ]'

setup "too small"
STUB_DF_STORAGE_KB=$((500 * 1024)); export STUB_DF_STORAGE_KB
echo "book" > "$DOCS/b.epub"
run
check "state unavailable" 'state state=unavailable'
check "reason: not enough free space" 'grep -q "^reason=.*not enough free space" "$STATE"'
check "books untouched" '[ "$(cat "$DOCS/b.epub")" = book ] && [ ! -L "$DOCS" ]'
check "no image, no .new, no marker" '[ ! -e "$IMG" ] && [ ! -e "$IMG.new" ] && [ ! -e "$MARK" ]'
not_called "no mkfs" '^mkfs'
not_called "nothing mounted" '^mount '
setup "too small: books bigger than the image"
STUB_DF_STORAGE_KB=$((700 * 1024)); export STUB_DF_STORAGE_KB
truncate -s 450M "$DOCS/huge.pdf"
run
check "state unavailable" 'state state=unavailable'
check "reason: not enough free space" 'grep -q "^reason=.*not enough free space" "$STATE"'
check "book untouched, no .new" '[ -f "$DOCS/huge.pdf" ] && [ ! -e "$IMG.new" ] && [ ! -e "$IMG" ]'
not_called "no mkfs" '^mkfs'

setup "copy fails verification"
echo "book" > "$DOCS/b.epub"
STUB_DF_STORAGE_KB=$((3000 * 1024)); export STUB_DF_STORAGE_KB
# a cp that copies nothing, for this run only
mkdir -p "$SB/cpfail"
printf '#!/bin/sh\nexit 1\n' > "$SB/cpfail/cp"; chmod +x "$SB/cpfail/cp"
: > "$LOG"
PATH="$SB/cpfail:$SB/bin:$PATH" KINDLING_STORAGE="$ST" KINDLING_DOCIMG_STATE="$STATE" \
    KINDLING_DOCIMG_WORK="$W/run/work" KINDLING_LOOPDIR=/dev/loop KINDLING_USBFILES="$W/kindling-usbfiles" \
    $TEST_SH "$SCRIPT" boot > "$SB/out" 2>&1
check "state unavailable, books untouched" 'state state=unavailable && [ -f "$DOCS/b.epub" ] && [ ! -L "$DOCS" ]'
check "no image, no .new, no marker" '[ ! -e "$IMG" ] && [ ! -e "$IMG.new" ] && [ ! -e "$MARK" ]'
called "loop released" '^losetup -d /dev/loop/8'

setup "interrupted copy restarts"
echo "book" > "$DOCS/b.epub"
echo "half" > "$IMG.new"
run
called "migration redone (mkfs)" "^mkfs.vfat .* $IMG.new "
check "old .new removed (log)" 'grep -q "unfinished" "$SB/out"'
check "book in the image, p4 empty" '[ -f "$W/img/b.epub" ] && empty_dir "$(p4docs)"'
check "image + marker, state mounted" '[ -f "$IMG" ] && [ ! -e "$IMG.new" ] && [ -e "$MARK" ] && state state=mounted'

setup "resume deletes only identical files"
truncate -s 1G "$IMG"
echo "same" > "$W/img/x.epub"
echo "image copy" > "$W/img/y.epub"
echo "same" > "$DOCS/x.epub"
echo "storage copy" > "$DOCS/y.epub"
run
not_called "no mkfs" '^mkfs'
check "identical x.epub deleted from p4" '[ ! -e "$(p4docs)/x.epub" ] && [ "$(cat "$W/img/x.epub")" = same ]'
check "different y.epub kept as y (2).epub" '[ "$(cat "$W/img/y.epub")" = "image copy" ] && [ "$(cat "$W/img/y (2).epub" 2>/dev/null)" = "storage copy" ]'
check "p4 documents/ empty" 'empty_dir "$(p4docs)"'
check "marker written, imported=1" '[ -e "$MARK" ] && state state=mounted && state imported=1'
no_lazy "resume"

setup "stray import"
migrated
echo "old" > "$W/img/a.epub"
mkdir -p "$DOCS/shelf"
echo "new" > "$DOCS/new.epub"
echo "deep" > "$DOCS/shelf/deep.epub"
touch -d @1600000000 "$DOCS/new.epub"
run
check "strays moved into the image" '[ "$(cat "$W/img/new.epub")" = new ] && [ "$(cat "$W/img/shelf/deep.epub")" = deep ]'
check "stray mtime kept" '[ "$(stat -c %Y "$W/img/new.epub")" = 1600000000 ]'
check "p4 folder empty (subfolders removed)" 'empty_dir "$(p4docs)"'
check "imported=2, state mounted" 'state imported=2 && state state=mounted'
check "image book untouched" '[ "$(cat "$W/img/a.epub")" = old ]'
called "strays moved before the image goes over documents/" "^mount .* $W/run/work/img\$"
no_lazy "stray import"

setup "stray name clash keeps both"
migrated
echo "one" > "$W/img/a.epub"
echo "two" > "$DOCS/a.epub"
mkdir -p "$DOCS/s"; echo "notes" > "$DOCS/s/README"
mkdir -p "$W/img/s"; echo "old notes" > "$W/img/s/README"; echo "older" > "$W/img/s/README (2)"
run
check "image keeps a.epub" '[ "$(cat "$W/img/a.epub")" = one ]'
check "stray saved as a (2).epub" '[ "$(cat "$W/img/a (2).epub" 2>/dev/null)" = two ]'
check "no extension, (2) taken -> README (3)" '[ "$(cat "$W/img/s/README (3)" 2>/dev/null)" = notes ] && [ "$(cat "$W/img/s/README (2)")" = older ]'
check "imported=2" 'state imported=2'

setup "image fails fsck"
migrated
echo "book" > "$DOCS/b.epub"
STUB_FSCK_RC=4; export STUB_FSCK_RC
run
check "state folder" 'state state=folder'
check "reason logged and in the state" 'grep -q "^reason=.*fsck" "$STATE" && grep -q "kindling-docimg: .*fsck" "$SB/out"'
check "p4 folder used as is" '[ ! -L "$DOCS" ] && [ -f "$DOCS/b.epub" ]'
check "image left in place" '[ -f "$IMG" ]'
not_called "nothing mounted" '^mount '
not_called "no loop device taken" '^losetup /dev'
setup "fsck fixed errors (exit 1): mounted"
migrated
STUB_FSCK_RC=1; export STUB_FSCK_RC
run
check "state mounted" 'state state=mounted'

setup "idempotent"
migrated
echo "x" > "$W/img/x.epub"
echo "stray" > "$DOCS/s.epub"
run
check "first run: mounted, imported=1" 'state state=mounted && state imported=1'
run
not_called "second run: no mkfs" '^mkfs'
not_called "second run: no mount" '^mount '
not_called "second run: no losetup" '^losetup'
check "second run: state mounted, imported kept" 'state state=mounted && state imported=1 && state size_mb=1024'
check "second run: still mounted" '[ -L "$DOCS" ]'

setup "migration with no books"
run
check "empty image made and mounted" 'state state=mounted && [ -e "$MARK" ] && [ -L "$DOCS" ]'

setup "loop/8 busy -> loop/9"
migrated
STUB_LOOP_BUSY=/dev/loop/8; export STUB_LOOP_BUSY
run
called "uses /dev/loop/9" "^mount -t vfat -o .* /dev/loop/9 $DOCS\$"
setup "no free loop device"
migrated
STUB_LOOP_BUSY="/dev/loop/*"; export STUB_LOOP_BUSY
run
check "state folder, reason loop" 'state state=folder && grep -q "^reason=.*loop" "$STATE"'

setup "mount over documents/ fails"
migrated
STUB_MOUNT_FAIL="$DOCS"; export STUB_MOUNT_FAIL
run
check "state folder" 'state state=folder'
called "loop released" '^losetup -d /dev/loop/8'

setup "marker but no image"
: > "$MARK"
echo "book" > "$DOCS/b.epub"
run
check "state folder, no migration" 'state state=folder && [ ! -e "$IMG" ] && [ -f "$DOCS/b.epub" ]'
not_called "no mkfs" '^mkfs'

setup "image exported over USB: left alone"
migrated
printf '#!/bin/sh\necho attached\n' > "$W/kindling-usbfiles"; chmod +x "$W/kindling-usbfiles"
echo "previous" > "$STATE"
run
not_called "nothing mounted" '^mount '
not_called "no fsck" '^fsck'
check "state file untouched" '[ "$(cat "$STATE")" = previous ]'

setup "storage not mounted"
mv "$ST" "$W/st2"; ST2="$W/st2"
: > "$LOG"
PATH="$SB/bin:$PATH" KINDLING_STORAGE="$ST2" KINDLING_DOCIMG_STATE="$STATE" \
    KINDLING_DOCIMG_WORK="$W/run/work" $TEST_SH "$SCRIPT" boot > "$SB/out" 2>&1
check "state unavailable" 'state state=unavailable'
not_called "no mkfs" '^mkfs'

setup "bad argument"
run_bad() { PATH="$SB/bin:$PATH" KINDLING_STORAGE="$ST" $TEST_SH "$SCRIPT" "$@" > "$SB/out" 2>&1; }
: > "$LOG"
run_bad
rc=$?
check "no argument: usage, exit 2, nothing done" '[ "$rc" = 2 ] && grep -q usage "$SB/out" && [ ! -s "$LOG" ]'

# ---------------------------------------------------------------------------
echo "kindling-docimg mount (kindling-usbfiles detach)"
BOOT_OPTS="rw,noatime,utf8,shortname=mixed,flush,umask=0022"
setup "mount: books back after the computer released them"
migrated
echo "book" > "$W/img/a.epub"
echo "stray" > "$DOCS/s.epub"
printf 'state=mounted\nimported=3\n' > "$STATE"
run mount
check "exit 0" '[ "$RC" = 0 ]'
called "fsck.vfat -a first" "^fsck.vfat -a $IMG\$"
called "first free loop device" "^losetup /dev/loop/8 $IMG\$"
called "mounted on documents/ with boot's options" "^mount -t vfat -o $BOOT_OPTS /dev/loop/8 $DOCS\$"
check "state mounted, imported kept, loop recorded" 'state state=mounted && state imported=3 && state loop=/dev/loop/8 && state size_mb=1024'
check "no stray import: s.epub stays on p4" '[ -f "$(p4docs)/s.epub" ] && [ ! -e "$W/img/s.epub" ]'
not_called "no migration (mkfs)" '^mkfs'
not_called "no staging mount" "^mount .*$W/run/work"
setup "mount: same mount line as boot"
migrated
run
boot_line=$(grep "^mount .* $DOCS\$" "$LOG")
run umount
run mount
mount_line=$(grep "^mount .* $DOCS\$" "$LOG")
check "boot and mount use the identical mount command" '[ -n "$boot_line" ] && [ "$boot_line" = "$mount_line" ]'
setup "mount: already mounted"
migrated
run
run mount
check "exit 0, nothing done" '[ "$RC" = 0 ] && ! grep -q "^mount \|^losetup\|^fsck" "$LOG"'
check "state still mounted" 'state state=mounted'
setup "mount: image fails fsck"
migrated
STUB_FSCK_RC=4; export STUB_FSCK_RC
run mount
check "exit 1" '[ "$RC" = 1 ]'
check "state folder with the fsck reason" 'state state=folder && grep -q "^reason=.*fsck" "$STATE"'
check "reason on stderr" 'grep -q fsck "$SB/err"'
not_called "nothing mounted" '^mount '
setup "mount: fsck fixed errors (exit 1)"
migrated
STUB_FSCK_RC=1; export STUB_FSCK_RC
run mount
check "exit 0, mounted" '[ "$RC" = 0 ] && state state=mounted'
setup "mount: exported over USB"
migrated
printf '#!/bin/sh\necho attached\n' > "$W/kindling-usbfiles"; chmod +x "$W/kindling-usbfiles"
run mount
check "exit 1, reason on stderr" '[ "$RC" = 1 ] && grep -q "exported" "$SB/err"'
not_called "nothing mounted" '^mount '
not_called "no fsck" '^fsck'
setup "mount: no image (never migrated)"
echo "book" > "$DOCS/b.epub"
run mount
check "exit 1, state folder, no migration" '[ "$RC" = 1 ] && state state=folder && [ ! -e "$IMG" ] && [ -f "$DOCS/b.epub" ]'
not_called "no mkfs" '^mkfs'
setup "mount: loop/8 busy"
migrated
STUB_LOOP_BUSY=/dev/loop/8; export STUB_LOOP_BUSY
run mount
check "exit 0 on /dev/loop/9" '[ "$RC" = 0 ] && state loop=/dev/loop/9'
called "mounted from /dev/loop/9" "^mount .* /dev/loop/9 $DOCS\$"
setup "mount: no free loop device"
migrated
STUB_LOOP_BUSY="/dev/loop/*"; export STUB_LOOP_BUSY
run mount
check "exit 1, state folder" '[ "$RC" = 1 ] && state state=folder'
setup "mount: mount fails"
migrated
STUB_MOUNT_FAIL="$DOCS"; export STUB_MOUNT_FAIL
run mount
check "exit 1, state folder" '[ "$RC" = 1 ] && state state=folder'
called "loop released" '^losetup -d /dev/loop/8'

echo "kindling-docimg umount (kindling-usbfiles attach)"
setup "umount: unmounts and frees the loop device"
migrated
run
run umount
check "exit 0, documents/ unmounted" '[ "$RC" = 0 ] && [ ! -L "$DOCS" ]'
called "umount documents/" "^umount $DOCS\$"
called "loop freed" '^losetup -d /dev/loop/8$'
no_lazy "umount"
setup "umount: loop found without the state's loop="
migrated
STUB_LOOP_BUSY=/dev/loop/8; export STUB_LOOP_BUSY
run
grep -v '^loop=' "$STATE" > "$STATE.x"; mv "$STATE.x" "$STATE"
STUB_LOOP_SHOW=/dev/loop/9; export STUB_LOOP_SHOW
run umount
check "exit 0" '[ "$RC" = 0 ]'
called "loop/9 freed" '^losetup -d /dev/loop/9$'
setup "umount: busy"
migrated
run
STUB_UMOUNT_FAIL="$DOCS"; STUB_FUSER="  1234  567m"; export STUB_UMOUNT_FAIL STUB_FUSER
mkdir -p "$W/sys/proc/1234" "$W/sys/proc/567"
echo "kindling-reader" > "$W/sys/proc/1234/comm"
echo "sh" > "$W/sys/proc/567/comm"
run umount
check "exit 1" '[ "$RC" = 1 ]'
check "stderr: busy: 1234 kindling-reader, 567 sh" 'grep -qx "busy: 1234 kindling-reader, 567 sh" "$SB/err"'
called "holders from fuser -m" "^fuser -m $DOCS\$"
not_called "loop not freed" '^losetup -d'
no_lazy "busy umount"
check "still mounted" '[ -L "$DOCS" ]'
setup "umount: not mounted"
migrated
run umount
check "exit 0, nothing done" '[ "$RC" = 0 ] && ! grep -q "^umount\|^losetup" "$LOG"'

# ---------------------------------------------------------------------------
echo "kindling-launcher/run"
setup "run script calls kindling-docimg boot before exec"
stub kindling-docimg 'echo "state=mounted" > "$KINDLING_DOCIMG_STATE"'
stub kindling-launcher
sed -e "s#/usr/sbin/kindling-docimg#$SB/bin/kindling-docimg#g" \
    -e "s#/usr/bin/kindling-splash#$SB/bin/kindling-splash#g" \
    -e "s#/usr/bin/kindling-launcher#$SB/bin/kindling-launcher#g" \
    "$OVL/etc/sv/kindling-launcher/run" > "$SB/runscript"
: > "$LOG"
PATH="$SB/bin:$PATH" KINDLING_DOCIMG_STATE="$STATE" $TEST_SH "$SB/runscript" > "$SB/out" 2>&1
order=$(sed 's/ .*//' "$LOG" | tr '\n' ' ')
check "docimg boot, splash books mounted, splash launcher, launcher (in order)" \
    '[ "$order" = "kindling-docimg kindling-splash kindling-splash kindling-launcher " ]'
called "docimg called with boot" '^kindling-docimg boot$'
called "splash books row gets the state" '^kindling-splash --step books mounted$'
a=$(grep -n 'kindling-docimg boot' "$OVL/etc/sv/kindling-launcher/run" | head -n 1 | cut -d: -f1)
b=$(grep -n '^exec /usr/bin/kindling-launcher' "$OVL/etc/sv/kindling-launcher/run" | cut -d: -f1)
check "run script: kindling-docimg boot before exec" '[ -n "$a" ] && [ -n "$b" ] && [ "$a" -lt "$b" ]'

echo "syntax"
check "sh -n usr/sbin/kindling-docimg" "$TEST_SH -n '$SCRIPT'"
check "sh -n etc/sv/kindling-launcher/run" "$TEST_SH -n '$OVL/etc/sv/kindling-launcher/run'"
check "kindling-docimg is executable" '[ -x "$SCRIPT" ]'
check "kindling-docimg never uses umount -l" '! grep -v "^[[:space:]]*#" "$SCRIPT" | grep -q "umount -l"'
check "defconfig: dosfstools mkfs.fat + fsck.fat" \
    'grep -qx BR2_PACKAGE_DOSFSTOOLS=y "$ROOT/configs/kindle_pw2_defconfig" &&
     grep -qx BR2_PACKAGE_DOSFSTOOLS_MKFS_FAT=y "$ROOT/configs/kindle_pw2_defconfig" &&
     grep -qx BR2_PACKAGE_DOSFSTOOLS_FSCK_FAT=y "$ROOT/configs/kindle_pw2_defconfig"'

echo "docimg: $PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]
