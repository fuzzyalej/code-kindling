#!/bin/sh
# Host test for kindling-splash (ASCII art splash with live boot steps).
# Renders into memory framebuffers (-o, and -F: a PGM file standing in for
# /dev/fb0, refreshes logged to FILE.log) and checks:
#   - art.h is assets/splash.txt; the text layout reproduces it exactly
#   - pixels: 758x1024, black/white only, centred, every cell exactly one
#     glyph of the monospace grid (OCR against font.h), the frame bars line up
#   - kindling-early-splash's PNG == the first draw of a boot with no steps
#   - early path: on top of that PNG (as the stock eips drew it), stage 1
#     only DU-refreshes the step rows, no GC16, and ends identical to a full
#     render; bridge path: one GC16; --step updates its row(s) in place
#   - --step never touches a screen that is not the splash, is silent and
#     quick without a framebuffer, and gives up on a busy lock
# Usage: tests/splash/run.sh <kindling-splash binary>
set -u
BIN=${1:?usage: run.sh <kindling-splash>}
case "$BIN" in /*) ;; *) BIN="$(pwd)/$BIN" ;; esac
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
SRC="$ROOT/src/kindling-splash"
D=$(mktemp -d "${TMPDIR:-/tmp}/kindling-splash.XXXXXX")
trap 'rm -rf "$D"' EXIT
FAILS=0
fail() { echo "FAIL: $*"; FAILS=$((FAILS + 1)); }
ok() { echo "ok: $*"; }
py() { python3 -I "$HERE/check.py" "$@"; }
# rows_within A B LO HI: A and B differ, and only in pixel rows LO..HI.
rows_within() {
    set -- "$(py rows "$1" "$2")" "$3" "$4"
    case "$1" in none) return 1 ;; esac
    # shellcheck disable=SC2086
    set -- $1 "$2" "$3"
    [ "$1" -ge "$3" ] && [ "$2" -le "$4" ]
}

FH=24
COLS=$(awk '{ if (length($0) > m) m = length($0) } END { print m }' "$ROOT/assets/splash.txt")
ROWS=$(wc -l <"$ROOT/assets/splash.txt")

# Deterministic inputs: kernel release, image version, state file.
echo "git: 1234abcd" >"$D/release"
KINDLING_RELEASE_FILE="$D/release"
KINDLING_SPLASH_KERNEL=3.0.35-lab126
KINDLING_SPLASH_STATE="$D/state"
KINDLE_FB_DEV=/nonexistent/fb0     # never the host's real framebuffer
export KINDLING_RELEASE_FILE KINDLING_SPLASH_KERNEL KINDLING_SPLASH_STATE KINDLE_FB_DEV
unset KINDLING_SPLASH_STEPS
fresh() { rm -f "$D/state" "$D/state.lock" "$D"/*.log; unset KINDLING_SPLASH_STEPS; }
EARLY_STEPS="storage=ok rootfs=ok e2fsck=clean amazon=gone"

# ---- art.h and font.h ----------------------------------------------------------
sh "$SRC/tools/gen-art.sh" "$ROOT/assets/splash.txt" >"$D/art.h"
cmp -s "$D/art.h" "$SRC/art.h" && ok "art.h matches assets/splash.txt" ||
    fail "art.h is out of date: make -C src/kindling-splash art"
LC_ALL=C grep -q '[^ -~]' "$ROOT/assets/splash.txt" && fail "splash.txt has non-ASCII characters" ||
    ok "splash.txt is printable ASCII"
[ "$COLS" -le 63 ] && [ "$ROWS" -le 42 ] && ok "art ${COLS}x${ROWS} fits 758x1024 at 12x24" ||
    fail "art ${COLS}x${ROWS} does not fit"

# ---- text layout -----------------------------------------------------------------
fresh
KINDLING_SPLASH_STEPS="$EARLY_STEPS runit=ok books=mounted" "$BIN" -t >"$D/final.txt"
sed 's/{GIT}/1234abcd/' "$ROOT/assets/splash.txt" | diff - "$D/final.txt" >"$D/diff" &&
    ok "all steps but the launcher done == assets/splash.txt" ||
    { fail "layout differs from assets/splash.txt:"; cat "$D/diff"; }
"$BIN" -t >"$D/initial.txt"
grep -q '^  \[\*\] kernel 3.0.35-lab126 \.* ok$' "$D/initial.txt" &&
    grep -q '^  \[\*\] user storage \.* _$' "$D/initial.txt" &&
    ! grep -q 'rootfs\|books\|launcher' "$D/initial.txt" &&
    ok "initial: kernel ok, storage pending, the rest not shown yet" ||
    { fail "initial state text"; grep -n '\[\*\]' "$D/initial.txt"; }
KINDLING_SPLASH_STEPS="runit=ok" "$BIN" -t | grep -c ' --$' | grep -qx 4 &&
    ok "steps never reported show '--'" || fail "unreported steps"
(unset KINDLING_SPLASH_KERNEL; "$BIN" -t) | grep -q "kernel $(uname -r) " &&
    ok "kernel label is uname -r" || fail "kernel label"
# kindling-docimg's states fit on the books row, uncut
for r in mounted folder unavailable; do
    KINDLING_SPLASH_STEPS="$EARLY_STEPS runit=ok books=$r" "$BIN" -t |
        grep -q "^  \[\*\] books \.* $r\$" && ok "books row shows '$r' whole" || fail "books row cuts '$r'"
done
echo "git: 0123456789abcdef0123456789abcdef-dirty" >"$D/release"
KINDLING_SPLASH_STEPS="$EARLY_STEPS" "$BIN" -t | grep '\[\*\] rootfs' >"$D/long"
awk '{ exit !(length($0) <= '"$COLS"' && $0 ~ /\.\.\. ok$/) }' "$D/long" &&
    ok "a long version is cut, dots and result kept: $(cat "$D/long")" || fail "long version: $(cat "$D/long")"
echo "git: 1234abcd" >"$D/release"

# ---- pixels of the initial splash ------------------------------------------------
fresh
"$BIN" -o "$D/init.pgm" || fail "-o exited $?"
"$BIN" -o "$D/init.png" || fail "-o png exited $?"
py same "$D/init.pgm" "$D/init.png" && ok "PNG == PGM" ||
    fail "PNG == PGM"
py bilevel "$D/init.pgm" && ok "black and white only (DU shows it exactly)" ||
    fail "black and white only (DU shows it exactly)"
py ocr "$D/init.pgm" $FH "$COLS" "$ROWS" >"$D/ocr.txt" &&
    diff "$D/initial.txt" "$D/ocr.txt" >"$D/diff" &&
    ok "OCR: every cell is exactly one glyph on the ${COLS}x${ROWS} grid, text as expected" ||
    { fail "OCR of the initial render"; cat "$D/diff"; }
out=$(py bars "$D/init.pgm" $FH "$COLS" "$ROWS") && ok "$out" || fail "frame bars: $out"
out=$(python3 -I -c "
try:
    from PIL import Image
except ImportError:
    print('skipped (no PIL)'); raise SystemExit(0)
im = Image.open('$D/init.png'); im.load()
assert im.mode == 'L' and im.size == (758, 1024), (im.mode, im.size)
print('ok')" 2>&1) && ok "PIL decodes the PNG: $out" || fail "PIL decode: $out"

# ---- early path: kindling-early-splash PNG, eips, then stage 1 -------------------
fresh
mkdir -p "$D/us/kindling"
KINDLING_SPLASH_BIN="$BIN" sh "$ROOT/board/kindle/pw2/rootfs-overlay/usr/sbin/kindling-early-splash" \
    "$D/us" >"$D/es.out" 2>&1 || fail "kindling-early-splash: $(cat "$D/es.out")"
PNG="$D/us/kindling/splash.png"
[ "$(cat "$PNG.ver" 2>/dev/null)" = 1234abcd ] && ok "splash.png.ver = image version" || fail "splash.png.ver"
py same "$PNG" "$D/init.png" && ok "kindling-early-splash PNG == kindling-splash -o" ||
    fail "kindling-early-splash PNG == kindling-splash -o"
# The same picture as the first draw of a boot with no steps (bridge, gray screen).
py fill "$D/fb-first.pgm" noise
"$BIN" -F "$D/fb-first.pgm" >"$D/draw.out" || fail "first draw exited $?"
grep -qx 'kindling-splash: full redraw (GC16)' "$D/draw.out" && ok "first draw logs: $(cat "$D/draw.out")" ||
    fail "first draw output: $(cat "$D/draw.out")"
py same "$D/fb-first.pgm" "$PNG" && ok "early PNG == first draw on the display, pixel for pixel" ||
    fail "early PNG == first draw on the display, pixel for pixel"
[ "$(cat "$D/fb-first.pgm.log")" = "GC16 0 0 758 1024" ] && ok "first draw over another screen: one GC16" ||
    fail "first draw refreshes: $(cat "$D/fb-first.pgm.log")"

# eips drew splash.png; stage 1 starts with the steps emergency.sh reported.
fresh
py fill "$D/fb.pgm" "$PNG"
KINDLING_SPLASH_STEPS="$EARLY_STEPS" "$BIN" -F "$D/fb.pgm" >"$D/draw.out" || fail "stage 1 draw exited $?"
grep -qx 'kindling-splash: splash already up, 5 step row(s) updated (DU)' "$D/draw.out" &&
    ok "stage 1 draw logs: $(cat "$D/draw.out")" || fail "stage 1 draw output: $(cat "$D/draw.out")"
log=$(cat "$D/fb.pgm.log")
grep -q GC16 "$D/fb.pgm.log" && fail "stage 1 flashed (GC16) over the early splash: $log" ||
    ok "stage 1 over the early splash: no GC16 ($log)"
# Steps storage..runit are art rows 22..26 (0-based): y = 80 + 24*row.
[ "$log" = "DU 0 608 758 120" ] && ok "one DU of exactly the rows that changed (storage..runit)" ||
    fail "expected 'DU 0 608 758 120', got '$log'"
rows_within "$PNG" "$D/fb.pgm" 608 727 && ok "pixels changed only inside those rows" ||
    fail "changed rows $(py rows "$PNG" "$D/fb.pgm") not within 608..727"
fresh
py fill "$D/ref.pgm" white
KINDLING_SPLASH_STEPS="$EARLY_STEPS" "$BIN" -F "$D/ref.pgm"
py same "$D/fb.pgm" "$D/ref.pgm" && ok "in-place result == full render of the same state (seamless)" ||
    fail "in-place result == full render of the same state (seamless)"

# ---- live steps -----------------------------------------------------------------
fresh
KINDLING_SPLASH_STEPS="$EARLY_STEPS"; export KINDLING_SPLASH_STEPS
py fill "$D/fb.pgm" "$PNG"
"$BIN" -F "$D/fb.pgm"
: >"$D/fb.pgm.log"
cp "$D/fb.pgm" "$D/before.pgm"
"$BIN" --step runit ok -F "$D/fb.pgm"; rc=$?
[ $rc -eq 0 ] && [ "$(cat "$D/fb.pgm.log")" = "DU 0 704 758 48" ] &&
    ok "--step runit: DU of the runit + books rows only" ||
    fail "--step runit rc=$rc refreshes '$(cat "$D/fb.pgm.log")'"
rows_within "$D/before.pgm" "$D/fb.pgm" 704 751 && ok "pixels changed only in rows 704..751" ||
    fail "--step runit changed rows $(py rows "$D/before.pgm" "$D/fb.pgm")"
py ocr "$D/fb.pgm" $FH "$COLS" "$ROWS" >"$D/ocr.txt"
grep -q '^  \[\*\] runit stage 1 \.* ok$' "$D/ocr.txt" && grep -q '^  \[\*\] books \.* _$' "$D/ocr.txt" &&
    ! grep -q launcher "$D/ocr.txt" &&
    ok "OCR after --step runit: 'runit stage 1 ... ok', 'books ... _'" || fail "OCR after --step runit"
: >"$D/fb.pgm.log"
"$BIN" --step runit ok -F "$D/fb.pgm"
[ ! -s "$D/fb.pgm.log" ] && ok "same step again: no refresh" || fail "repeated step refreshed"
"$BIN" --step books mounted -F "$D/fb.pgm"
[ "$(cat "$D/fb.pgm.log")" = "DU 0 728 758 48" ] && ok "--step books: DU of the books + launcher rows" ||
    fail "--step books refreshes '$(cat "$D/fb.pgm.log")'"
py ocr "$D/fb.pgm" $FH "$COLS" "$ROWS" >"$D/ocr.txt"
grep -q '^  \[\*\] books \.* mounted$' "$D/ocr.txt" && grep -q '^  \[\*\] launcher \.* _$' "$D/ocr.txt" &&
    ok "OCR after --step books: 'books ... mounted', 'launcher ... _'" || fail "OCR after --step books"
: >"$D/fb.pgm.log"
"$BIN" --step launcher ok -F "$D/fb.pgm"
[ "$(cat "$D/fb.pgm.log")" = "DU 0 752 758 24" ] && ok "--step launcher: DU of its row" ||
    fail "--step launcher refreshes '$(cat "$D/fb.pgm.log")'"
sed 's/{GIT}/1234abcd/; s/launcher \(\.*\) _$/launcher \1 ok/' "$ROOT/assets/splash.txt" >"$D/done.txt"
py ocr "$D/fb.pgm" $FH "$COLS" "$ROWS" | diff "$D/done.txt" - >"$D/diff" &&
    ok "final screen reads as assets/splash.txt with 'launcher ... ok'" || { fail "final screen"; cat "$D/diff"; }
grep -qx 'launcher ok' "$D/state" && grep -qx 'e2fsck clean' "$D/state" && ok "state file kept" ||
    fail "state file: $(cat "$D/state")"
unset KINDLING_SPLASH_STEPS

# --step before the splash is drawn: recorded, drawn by the next draw.
fresh
py fill "$D/fb.pgm" noise
cp "$D/fb.pgm" "$D/before.pgm"
"$BIN" --step storage ok -F "$D/fb.pgm"; rc=$?
[ $rc -eq 0 ] && py same "$D/fb.pgm" "$D/before.pgm" && [ ! -s "$D/fb.pgm.log" ] &&
    ok "--step on another screen (launcher, stock UI): screen untouched" ||
    fail "--step touched a foreign screen (rc=$rc, log '$(cat "$D/fb.pgm.log" 2>/dev/null)')"
grep -qx 'storage ok' "$D/state" && ok "... but the step is recorded" || fail "step not recorded"
"$BIN" -F "$D/fb.pgm"
py ocr "$D/fb.pgm" $FH "$COLS" "$ROWS" | grep -q '^  \[\*\] user storage \.* ok$' &&
    ok "the next draw shows it" || fail "recorded step not drawn"

# Concurrent steps (stage 1's background draw racing the next step): none lost.
fresh
py fill "$D/fb.pgm" white
for s in storage rootfs e2fsck amazon runit books launcher; do
    "$BIN" --step "$s" ok -F "$D/fb.pgm" &
done
wait
[ "$(wc -l <"$D/state")" -eq 8 ] && ok "7 concurrent --step calls: all recorded" ||
    fail "concurrent steps lost: $(cat "$D/state")"

# ---- never in the way -------------------------------------------------------------
fresh
t0=$(date +%s)
out=$("$BIN" --step runit ok 2>&1); rc=$?
out2=$("$BIN" --step runit ok -F "$D/fb.pgm" 2>&1)
[ -z "$out2" ] && ok "--step prints nothing" || fail "--step printed '$out2'"
t1=$(date +%s)
[ $rc -eq 1 ] && [ -z "$out" ] && [ $((t1 - t0)) -le 1 ] &&
    ok "no framebuffer: --step exits 1 at once, silently" || fail "no fb: rc=$rc out='$out' $((t1 - t0))s"
grep -qx 'runit ok' "$D/state" && ok "no framebuffer: step still recorded" || fail "no fb: not recorded"
KINDLING_SPLASH_STATE=/nonexistent/dir/state "$BIN" --step runit ok -F "$D/fb.pgm"; rc=$?
[ $rc -eq 0 ] && ok "no state directory: still draws (rc 0)" || fail "no state dir: rc=$rc"
fresh
python3 -I -c "
import fcntl, sys, time
f = open('$D/state.lock', 'w'); fcntl.flock(f, fcntl.LOCK_EX)
open('$D/locked', 'w').close(); time.sleep(4)" &
lockpid=$!
i=0; while [ ! -e "$D/locked" ] && [ $i -lt 50 ]; do sleep 0.1; i=$((i + 1)); done
t0=$(date +%s)
"$BIN" --step runit ok -F "$D/fb.pgm"; rc=$?
t1=$(date +%s)
wait $lockpid
[ $rc -eq 3 ] && [ $((t1 - t0)) -le 3 ] && ok "lock held by someone else: gives up after ~2 s (rc 3)" ||
    fail "busy lock: rc=$rc after $((t1 - t0))s"

"$BIN" -x >/dev/null 2>&1; [ $? -eq 2 ] && ok "bad option: 2" || fail "bad option should exit 2"
"$BIN" --step nosuch ok >/dev/null 2>&1; [ $? -eq 2 ] && ok "unknown step: 2" || fail "unknown step should exit 2"
"$BIN" -o /nonexistent-dir/x.pgm >/dev/null 2>&1; [ $? -eq 2 ] && ok "unwritable -o: 2" ||
    fail "unwritable output should exit 2"

# ---- previews (look at them) -------------------------------------------------------
if [ -n "${SPLASH_PREVIEW_DIR:-}" ]; then
    mkdir -p "$SPLASH_PREVIEW_DIR"
    cp "$PNG" "$SPLASH_PREVIEW_DIR/1-early-splash.png"
    fresh
    py fill "$D/p.pgm" "$PNG"
    KINDLING_SPLASH_STEPS="$EARLY_STEPS" "$BIN" -F "$D/p.pgm"
    "$BIN" -F "$D/p.pgm" --step runit ok
    python3 -I -c "
from PIL import Image; Image.open('$D/p.pgm').save('$SPLASH_PREVIEW_DIR/2-stage1-runit-done.png')"
    "$BIN" -F "$D/p.pgm" --step books mounted
    "$BIN" -F "$D/p.pgm" --step launcher ok
    python3 -I -c "
from PIL import Image; Image.open('$D/p.pgm').save('$SPLASH_PREVIEW_DIR/3-launcher-ok.png')"
    echo "previews in $SPLASH_PREVIEW_DIR"
fi

if [ "$FAILS" -ne 0 ]; then
    echo "FAILED: $FAILS check(s)"
    exit 1
fi
echo "PASS kindling-splash"
