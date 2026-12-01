#!/bin/sh
# test_loop.sh — end-to-end test of kindling-launcher's real event loop.
#
#   tests/launcher/test_loop.sh <launcher-mock binary>
#
# The binary is the launcher linked against libkindle-eink built with
# -DKINDLE_FB_MOCK (memory framebuffer). Touch input comes from a FIFO
# carrying struct input_event (KINDLE_TOUCH_DEV), written by python3; powerd
# events go through the events FIFO. Checks:
#   1. the activity file is touched on input
#   2. tapping an EPUB launches the (fake) kindling-reader, a MOBI (fake)
#      KOReader; a reader exit code 2 draws the dialog
#   3. "suspend"/"wake" lines on the events FIFO are handled
#   4. Files: long-press + "Delete" in the confirm dialog removes a file
#   5. a protected file (kindling/) survives the same gesture
#   6. SIGTERM ends the launcher
#   7. "boot good": boot.attempts/update.trial are kept until a touch, then
#      deleted (KINDLING_BOOTGOOD_MS shortens the 60 s uptime condition)
set -u
BIN=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
HERE=$(cd "$(dirname "$0")" && pwd)
command -v python3 >/dev/null || { echo "test_loop: python3 missing, skipped"; exit 0; }

T=$(mktemp -d "${TMPDIR:-/tmp}/kl-loop.XXXXXX")
LPID=
cleanup() {
	[ -n "$LPID" ] && kill "$LPID" 2>/dev/null
	[ -n "${WPID:-}" ] && kill "$WPID" 2>/dev/null
	rm -rf "$T"
}
trap cleanup EXIT INT TERM

fail=0
check() { # check <desc> <command...>
	d=$1; shift
	if "$@"; then echo "  ok   $d"; else echo "  FAIL $d"; fail=1; fi
}
wait_for() { # wait_for <seconds> <command...>
	n=$(( $1 * 10 )); shift
	while [ $n -gt 0 ]; do "$@" && return 0; sleep 0.1; n=$((n - 1)); done
	return 1
}

S=$T/storage
mkdir -p "$S/documents" "$S/kindling" "$T/ko"
: > "$S/documents/Alpha.epub"
: > "$S/documents/Beta.mobi"
: > "$S/junk.bin"
: > "$S/kindling/zz-protected.bin"
echo 1 > "$S/kindling/boot.attempts"
: > "$S/kindling/update.trial"
printf '#!/bin/sh\nprintf "%%s\\n" "$2" > %s/opened\nexit 0\n' "$T" > "$T/ko/luajit"
chmod +x "$T/ko/luajit"
: > "$T/ko/reader.lua"
# Fake kindling-reader: logs its argument; exits with the code in $T/reader.rc.
printf '#!/bin/sh\nprintf "%%s\\n" "$1" >> %s/reader.log\nexit $(cat %s/reader.rc)\n' "$T" "$T" > "$T/reader"
chmod +x "$T/reader"
echo 0 > "$T/reader.rc"
mkfifo "$T/touch" "$T/events"

# Writer: keeps the touch FIFO open and turns commands from $T/cmd into
# input_event structs ("tap X Y" / "long X Y").
mkfifo "$T/cmd"
python3 -I - "$T/touch" "$T/cmd" <<'EOF' &
import os, struct, sys, time
fd = os.open(sys.argv[1], os.O_RDWR)
fmt = "llHHi"  # struct input_event: timeval + type + code + value
def ev(t, c, v):
    s, us = divmod(int(time.time() * 1e6), 1000000)
    os.write(fd, struct.pack(fmt, s, us, t, c, v))
def down(x, y):
    ev(3, 0, x); ev(3, 1, y); ev(1, 330, 1); ev(0, 0, 0)
def up():
    ev(1, 330, 0); ev(0, 0, 0)
while True:
    with open(sys.argv[2]) as f:
        for line in f:
            p = line.split()
            if not p:
                continue
            x, y = int(p[1]), int(p[2])
            down(x, y)
            time.sleep(0.05 if p[0] == "tap" else 0.8)
            up()
EOF
WPID=$!
sleep 0.3

env KINDLING_DEBUG=1 KINDLING_STORAGE="$S" KINDLING_FONT="$HERE/../fonts/DejaVuSans.ttf" \
	KINDLE_TOUCH_DEV="$T/touch" KINDLING_TOUCH_RANGE=0,757,0,1023 \
	KINDLING_EVENTS="$T/events" KINDLING_ACTIVITY="$T/activity" \
	KINDLING_KOREADER="$T/ko" KINDLING_READER="$T/reader" KINDLING_STATUS="$T/status" KINDLING_FRONTLIGHT="$T/fl" \
	KINDLING_WPA_CLI="$HERE/stubs/wpa_cli" KINDLING_SV="$HERE/stubs/sv" \
	KINDLING_WPA_CONF="$T/wpa.conf" KINDLING_SYSROOT="$T/sys" KINDLING_BOOTGOOD_MS=1500 \
	"$BIN" > "$T/log" 2>&1 &
LPID=$!
wait_for 5 grep -q "touch: " "$T/log"
cmd() { echo "$*" > "$T/cmd"; sleep 0.6; }

echo "test_loop"
sleep 2
check "boot good needs a touch: boot.attempts kept without input" test -e "$S/kindling/boot.attempts"
# Library row 0: y = status 40 + header 64 + 32
cmd tap 300 136
check "activity file touched on input" test -e "$T/activity"
check "tapping an EPUB runs kindling-reader with its path" \
	wait_for 5 grep -qx "$S/documents/Alpha.epub" "$T/reader.log"
check "the EPUB did not go to KOReader" test ! -e "$T/opened"
wait_for 3 grep -q "kindling-reader exited: 0" "$T/log"
check "boot good (uptime + refresh + touch) clears boot.attempts" \
	wait_for 5 test ! -e "$S/kindling/boot.attempts"
check "boot good clears update.trial" test ! -e "$S/kindling/update.trial"

# Library sorts Alpha.epub, Beta.mobi: row 1 is y = 136 + 64. MOBI -> KOReader.
cmd tap 300 200
check "tapping a MOBI still opens KOReader" \
	wait_for 5 grep -qx "$S/documents/Beta.mobi" "$T/opened"
wait_for 3 grep -q "KOReader exited: 0" "$T/log"
# A reader that exits 2 (bad file): log line + "Cannot open book" dialog.
echo 2 > "$T/reader.rc"
cmd tap 300 136
check "reader exit 2 is logged" wait_for 5 grep -q "kindling-reader exited: 2" "$T/log"
check "reader failure shows the dialog" wait_for 3 grep -q "dialog: Cannot open book" "$T/log"
cmd tap 379 698
echo 0 > "$T/reader.rc"

printf 'suspend\n' > "$T/events"
check "suspend line handled" wait_for 3 grep -q "powerd: suspend" "$T/log"
printf 'wake\n' > "$T/events"
check "wake line handled" wait_for 3 grep -q "powerd: wake" "$T/log"
sleep 0.3

# Files tab (nav bar middle). Folders sort first (documents, kindling), so
# junk.bin is row 2: y = 40 + 64 + 2*64 + 32 = 264. Dialog "Delete" button
# centre: (538, 698).
cmd tap 379 990
cmd long 300 264
cmd tap 538 698
check "long-press + Delete removes the file" wait_for 3 test ! -e "$S/junk.bin"
check "other files untouched" test -e "$S/documents/Alpha.epub"

# Into kindling/ (row 1), long-press its file (row 1, after the ".." row):
# the "Protected" message appears instead of a confirm dialog; tap it away.
cmd tap 300 200
cmd long 300 200
cmd tap 379 698
check "protected file survives" test -e "$S/kindling/zz-protected.bin"

check "launcher still alive" kill -0 "$LPID"
kill -TERM "$LPID"
check "SIGTERM ends the launcher" wait_for 3 sh -c "! kill -0 $LPID 2>/dev/null"
LPID=
if [ $fail -ne 0 ]; then
	echo "--- launcher log"; cat "$T/log"
	echo "test_loop: FAILED"; exit 1
fi
echo "test_loop: all checks passed"
