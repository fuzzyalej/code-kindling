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
#   2. the first redraw logs the library scan; tapping an EPUB cover
#      launches the (fake) kindling-reader; a MOBI (no reader for it yet)
#      only shows "MOBI books can't be opened yet" and runs nothing; a
#      reader exit code 2 draws the dialog
#   2b. Home search: the box opens the keyboard; typing refilters the strip
#      after a pause (logged); a strip row opens its book; Done keeps the
#      query; the clear button empties it
#   3. "suspend"/"wake" lines on the events FIFO are handled
#   4. Organize: the shelves list; Move to… Unshelved; deleting one of two
#      identical books keeps the shared cover file; deleting a shelf keeps
#      its non-book files; Select → Move to… and Select → Delete act on
#      exactly the checked books
#   5. Organize never lists, logs or touches books under kindling/
#   6. SIGTERM ends the launcher
#   7. "boot good": boot.attempts/update.trial are kept until a touch, then
#      deleted (KINDLING_BOOTGOOD_MS shortens the 60 s uptime condition)
#   8. background covers: the helper (the fake reader's --cover mode) runs for
#      the EPUB only and the index is written; a hung helper is killed before
#      a book opens; a wake and a closed book rescan the library
#   9. Settings: the fragments in loop.d/*.sh (sorted), one per group stream
#      (10-groups: the main screen opens and leaves each group); 25-usbfiles: USB
#      usage and the Connected to computer screen; 60-getbooks: Get Books
#      (kindling-fetch is tests/launcher/stubs/kindling-fetch, its answers in
#      $KL_FETCH_DIR)
#  2c. the Get Books nav button opens its tab
#  10. Home order: a book just read (its .pos written) comes first on return
#
# Book order (library.h): read books first, then newest file first. The fake
# reader writes no .pos until $T/reader.pos exists, so every book gets a fixed
# mtime (fix_mtime) that keeps the name order the checks below rely on.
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
mkdir -p "$S/documents" "$S/kindling"
# Distinct contents: the cover key is a hash of the file.
echo alpha > "$S/documents/Alpha.epub"
echo beta > "$S/documents/Beta.mobi"
fix_mtime() { # fix_mtime <file> <day of 2020-01>: later day = newer = earlier on Home
	touch -m -d "2020-01-$2 12:00:00" "$1"
}
fix_mtime "$S/documents/Alpha.epub" 20
fix_mtime "$S/documents/Beta.mobi" 19
echo 1 > "$S/kindling/boot.attempts"
: > "$S/kindling/update.trial"
# Fake kindling-reader. "--cover BOOK DIR" (the cover helper): logs BOOK to
# covers.log; $T/cover.mode "none" = no cover written, exit 0; "hang" = sleep
# 30. A book open: records in open.state whether the launcher had paused a
# helper and that helper (pid from its "covers: start" line) is gone; logs
# its pid to reader.pid and its argument to reader.log; sleeps for the
# seconds in $T/reader.sleep if it exists; exits with the code in $T/reader.rc.
cat > "$T/reader" <<READER
#!/bin/sh
if [ "\$1" = --cover ]; then
	printf '%s\n' "\$2" >> $T/covers.log
	[ "\$(cat $T/cover.mode)" = hang ] && sleep 30
	exit 0
fi
pid=\$(sed -n 's/.*covers: start .* pid \([0-9]*\)\$/\1/p' $T/log | tail -n 1)
if grep -q "covers: paused" $T/log && [ -n "\$pid" ] && ! kill -0 "\$pid" 2>/dev/null; then
	echo "paused gone" > $T/open.state
else
	echo "running pid=\$pid" > $T/open.state
fi
printf '%s\n' "\$1" >> $T/reader.log
if [ -e $T/reader.pos ]; then # like kindling-reader: <key>.pos, key from last-book
	mkdir -p $S/kindling/reader
	: > $S/kindling/reader/\$(sed -n 2p $S/kindling/last-book).pos
fi
echo \$\$ > $T/reader.pid
[ -e $T/reader.sleep ] && sleep \$(cat $T/reader.sleep)
exit \$(cat $T/reader.rc)
READER
chmod +x "$T/reader"
echo 0 > "$T/reader.rc"
echo none > "$T/cover.mode"
mkfifo "$T/touch" "$T/events"
mkdir "$T/usbfiles" # the kindling-usbfiles stub's state (loop.d/25-usbfiles.sh)
mkdir "$T/fetch"    # the kindling-fetch stub's answers (loop.d/60-getbooks.sh)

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

start_launcher() { # start_launcher <log file>
env KINDLING_DEBUG=1 KINDLING_STORAGE="$S" KINDLING_FONT="$HERE/../fonts/DejaVuSans.ttf" \
	KINDLE_TOUCH_DEV="$T/touch" KINDLING_TOUCH_RANGE=0,757,0,1023 \
	KINDLING_EVENTS="$T/events" KINDLING_ACTIVITY="$T/activity" \
	KINDLING_READER="$T/reader" KINDLING_STATUS="$T/status" KINDLING_FRONTLIGHT="$T/fl" \
	KINDLING_WPA_CLI="$HERE/stubs/wpa_cli" KINDLING_SV="$HERE/stubs/sv" \
	KINDLING_HOSTNAME_CMD="$HERE/stubs/hostname" \
	KINDLING_WPA_CONF="$T/wpa.conf" KINDLING_SYSROOT="$T/sys" KINDLING_BOOTGOOD_MS=1500 \
	KL_STUB_LOG="$T/stub.log" KINDLING_USBINET="$HERE/stubs/kindling-usbinet" \
	KINDLING_AIRPLANE_CMD="$HERE/stubs/kindling-airplane" KINDLING_PING="$HERE/stubs/ping" \
	KINDLING_NTP_SYNC="$HERE/stubs/kindling-ntp-sync" KINDLING_LOGREAD="$HERE/stubs/logread" \
	KINDLING_MD5SUM=md5sum KINDLING_BOOTLOG="$T/boot.log" KINDLING_SVLOG="$T/svlog" \
	KINDLING_USB_STATE="$T/usb" KINDLING_DOCIMG_STATE="$T/docimg" \
	KINDLING_USBFILES="$HERE/stubs/kindling-usbfiles" KL_STUB_USBFILES="$T/usbfiles" \
	KINDLING_FETCH="$HERE/stubs/kindling-fetch" KL_FETCH_DIR="$T/fetch" \
	"$BIN" > "$1" 2>&1 &
LPID=$!
wait_for 5 grep -q "touch: " "$1"
}
start_launcher "$T/log"
cmd() { echo "$*" > "$T/cmd"; sleep 0.6; }
# Nav bar (758 px, four buttons of ~190 px): Home, Get Books, Organize, Settings.
# The old Home (126 990) and Settings (631 992, 672 992) taps still land right.
HOME_NAV="94 992"; GB_NAV="284 992"; ORG="473 992"; SET_NAV="663 992"

echo "test_loop"
sleep 2
check "boot good needs a touch: boot.attempts kept without input" test -e "$S/kindling/boot.attempts"
check "the first redraw scanned the library" grep -q "library: 2 books" "$T/log"
check "cover helper runs for the EPUB only" \
	wait_for 5 grep -qx "$S/documents/Alpha.epub" "$T/covers.log"
check "no cover helper for the MOBI" sh -c "! grep -q Beta.mobi '$T/covers.log'"
nidx() { [ -e "$S/kindling/covers/index" ] && [ "$(tail -n +2 "$S/kindling/covers/index" | wc -l)" -eq "$1" ]; }
check "cover index written" wait_for 5 nidx 2
# Home grid cell 0 centre: x = 758/6, y = status 40 + tabs 64 + search 64 + 242/2
cmd tap 126 289
check "activity file touched on input" test -e "$T/activity"
check "tapping an EPUB runs kindling-reader with its path" \
	wait_for 5 grep -qx "$S/documents/Alpha.epub" "$T/reader.log"
wait_for 3 grep -q "kindling-reader exited: 0" "$T/log"
check "boot good (uptime + refresh + touch) clears boot.attempts" \
	wait_for 5 test ! -e "$S/kindling/boot.attempts"
check "boot good clears update.trial" test ! -e "$S/kindling/update.trial"

# Home sorts Alpha.epub, Beta.mobi: cell 1 is the middle column. The reader
# can't open MOBI yet: a message, no exec, no last-book record.
nexit=$(grep -c "exited: " "$T/log")
cmd tap 379 289
check "tapping a MOBI shows 'MOBI books can't be opened yet'" \
	wait_for 5 grep -q "dialog: MOBI books can't be opened yet (Beta.mobi)" "$T/log"
check "the MOBI ran no reader" sh -c "! grep -q Beta.mobi '$T/reader.log'"
check "the MOBI started nothing (no 'exited' line)" test "$(grep -c "exited: " "$T/log")" -eq "$nexit"
check "the MOBI is not recorded as the last book" sh -c "! grep -q Beta.mobi '$S/kindling/last-book'"
cmd tap 379 698 # OK
# A reader that exits 2 (bad file): log line + "Cannot open book" dialog.
echo 2 > "$T/reader.rc"
cmd tap 126 289
check "reader exit 2 is logged" wait_for 5 grep -q "kindling-reader exited: 2" "$T/log"
check "reader failure shows the dialog" wait_for 3 grep -q "dialog: Cannot open book" "$T/log"
cmd tap 379 698
echo 0 > "$T/reader.rc"

# Search as you type. Key centres for kindle_kbd_area(758,1024) = {0,640,758,384}
# (src/libkindle-eink/kindle-kbd.c): rows (384-24+12)/4 = 93 px from y 652, keys
# 81 px tall (row centres 692, 785, 878, 971); each row spans 20 half-key units
# of avail = 742 - 8*(keys-1) px, key x = 8 + units*avail/20 + i*8.
#   a: row 1, 9 keys, avail 678, indent 1 -> x 41..108   => (75, 785)
#   l: row 1, i 8, units 17..19         -> x 648..715  => (682, 785)
#   x: row 2, 9 keys (shift 3 units), i 2, units 5..7 -> x 193..260 => (227, 878)
#   Done: row 3, 3 keys, avail 726, units 14..20 -> x 532..749 => (641, 971)
KEY_A="75 785"; KEY_L="682 785"; KEY_X="227 878"; KEY_DONE="641 971"
# Home search box (status 40 + tabs 64 + 32); its clear button is the 64 px at
# the right; the first strip row (typing layout: status 40 + field 64 + 80/2).
SEARCH="379 136"; CLEAR="726 136"; STRIP0="379 144"
nreads() { wc -l < "$T/reader.log"; }
nr=$(nreads)
cmd tap $SEARCH
cmd tap $KEY_A
cmd tap $KEY_L
check "typing 'al' refilters after the pause" wait_for 3 grep -q "search: 'al' 1 matches" "$T/log"
cmd tap $STRIP0
check "tapping a strip row opens the match" \
	wait_for 5 sh -c "[ \$(wc -l < '$T/reader.log') -gt $nr ] && tail -n 1 '$T/reader.log' | grep -qx '$S/documents/Alpha.epub'"
wait_for 3 sh -c "[ \$(grep -c 'kindling-reader exited: 0' '$T/log') -ge 2 ]"
cmd tap $SEARCH
cmd tap $KEY_X
cmd tap $KEY_DONE
check "Done keeps the query 'x' (no match)" wait_for 3 grep -q "search: 'x' 0 matches" "$T/log"
nr=$(nreads)
cmd tap 126 289
sleep 1
check "the grid stays filtered after Done: cell 0 opens nothing" test "$(nreads)" -eq "$nr"
cmd tap $CLEAR
# The Home clear emptied the query: typing 'a' searches for 'a', not 'xa'.
# Then the typing screen's own clear (field row: status 40 + 64/2).
cmd tap $SEARCH
cmd tap $KEY_A
check "the Home clear emptied the query" wait_for 3 grep -q "search: 'a' 2 matches" "$T/log"
cmd tap 726 72
check "the clear in the typing screen empties the query" \
	wait_for 3 grep -q "search: '' 2 matches" "$T/log"
nr=$(nreads)
cmd tap 126 289
check "back on the unfiltered grid: cell 0 opens Alpha" \
	wait_for 5 sh -c "[ \$(wc -l < '$T/reader.log') -gt $nr ] && tail -n 1 '$T/reader.log' | grep -qx '$S/documents/Alpha.epub'"
wait_for 3 sh -c "[ \$(grep -c 'kindling-reader exited: 0' '$T/log') -ge 3 ]"

# Get Books: the nav button opens the tab (nothing runs there yet: Task L4).
cmd tap $GB_NAV
check "Get Books opens" wait_for 3 grep -q "getbooks: enter" "$T/log"
cmd tap $HOME_NAV

# A wake rescans; a hung helper is killed before a book opens; a book added
# while reading shows up once the book closes.
echo hang > "$T/cover.mode"
echo gamma > "$S/documents/Gamma.epub"
fix_mtime "$S/documents/Gamma.epub" 16
printf 'wake\n' > "$T/events"
check "wake rescans the library" wait_for 3 grep -q "library: 3 books" "$T/log"
check "cover helper started for the new book" \
	wait_for 5 grep -q "covers: start Gamma.epub pid " "$T/log"
nr=$(nreads)
echo 1 > "$T/reader.sleep"
cmd tap 126 289
check "the book opens" wait_for 5 sh -c "[ \$(wc -l < '$T/reader.log') -gt $nr ]"
echo delta > "$S/documents/Delta.epub"
fix_mtime "$S/documents/Delta.epub" 17
check "helper is paused while reading" grep -qx "paused gone" "$T/open.state"
check "new book after closing a book" wait_for 5 grep -q "library: 4 books" "$T/log"
rm -f "$T/reader.sleep"
sleep 0.3

# Organize fixtures, picked up by the wake below: a shelf S with a book and a
# non-book file, and two identical books (one key) whose cover is cached.
mkdir -p "$S/documents/S"
echo one > "$S/documents/S/One.epub"
: > "$S/documents/S/notes.jpg"
echo twin > "$S/documents/Twin.epub"
echo twin > "$S/documents/S/Twin.epub"
fix_mtime "$S/documents/S/One.epub" 15
fix_mtime "$S/documents/Twin.epub" 14
fix_mtime "$S/documents/S/Twin.epub" 14
TWIN_KEY=$(python3 -I - "$S/documents/Twin.epub" <<'EOF2'
import os, sys
st = os.stat(sys.argv[1])
with open(sys.argv[1], "rb") as f:
    data = b"%d:" % st.st_size + f.read(65536)
h = 0xcbf29ce484222325
for c in data:
    h = ((h ^ c) * 0x100000001b3) & 0xFFFFFFFFFFFFFFFF
print("%016x" % h)
EOF2
)
TWIN_PGM=$S/kindling/covers/$TWIN_KEY.pgm
printf 'P5\n1 1\n255\n\377' > "$TWIN_PGM"
# Books under kindling/ must never be listed or touched.
mkdir -p "$S/kindling/covers"
echo hidden > "$S/kindling/Hidden.epub"
echo hidden > "$S/kindling/covers/x.epub"

printf 'suspend\n' > "$T/events"
check "suspend line handled" wait_for 3 grep -q "powerd: suspend" "$T/log"
printf 'wake\n' > "$T/events"
check "wake line handled" wait_for 3 sh -c "[ \$(grep -c 'powerd: wake' '$T/log') -ge 2 ]"
sleep 0.3

# 7, not 9: kindling/Hidden.epub and kindling/covers/x.epub are not books of the library.
check "the wake rescan found the Organize books, not kindling/" wait_for 3 grep -q "library: 7 books" "$T/log"

# Organize (758x1024). Content = {0, 40, 758, 920} (status 40, nav 64).
# Nav bar: Organize is the third of four buttons: $ORG = (473, 992).
# Shelves list: kl_list_layout(content, header 64, pager 64, row 64): row i
#   centre y = 40 + 64 + 64*i + 32 -> row 0 = (379, 136).
# Shelf view: header 40..104, kl_org_bar = {0, 104, 758, 64}; its buttons are
#   kl_hsplit({16, 110, 726, 52}, n, 12, i): n = 3 -> 234 px each, Delete
#   (i 1) at x 262..496 -> (379, 136); rows of 80 px from y 168: row i
#   centre y = 168 + 80*i + 40 -> row 0 = (379, 208).
# ui_choose, 4 labels: kl_choice_rect = {48, 312, 662, 400}; kl_choice_button
#   i = {72, 312 + 96 + 72*i, 614, 64}: Move to… (379, 440), Delete (379, 584).
# ui_pick, 2 items: no pager, rows of 64 from 104: row 1 (Unshelved) = (379, 200).
# Dialogs: kl_dialog_button(1) = {391, 658, 295, 80} -> confirm (538, 698);
#   a one-button message spans both -> (379, 698).
SHELF0="379 136"; ROW0="379 208"; BAR_DELETE="379 136"
CH_MOVE="379 440"; CH_DELETE="379 584"; PICK_UNSHELVED="379 200"
DLG_OK="538 698"; MSG_OK="379 698"
cmd tap $ORG
check "Organize lists shelves" wait_for 3 grep -q "organize: shelves 1" "$T/log"
cmd tap $SHELF0
cmd tap $ROW0
cmd tap $CH_MOVE
cmd tap $PICK_UNSHELVED
check "move a book to Unshelved" \
	wait_for 3 sh -c "test -e '$S/documents/One.epub' && test ! -e '$S/documents/S/One.epub'"
# Back in S: Twin is row 0 now.
cmd tap $ROW0
cmd tap $CH_DELETE
cmd tap $DLG_OK
check "deleting one of two identical books keeps the cover file" \
	wait_for 3 sh -c "test ! -e '$S/documents/S/Twin.epub' && test -e '$S/documents/Twin.epub' && test -e '$TWIN_PGM'"
cmd tap $BAR_DELETE
cmd tap $DLG_OK
check "delete shelf keeps non-book files" \
	wait_for 3 sh -c "test -e '$S/documents/S/notes.jpg' && grep -q 'organize: shelf delete S kept 1' '$T/log'"
cmd tap $MSG_OK

# Select mode. S stays (notes.jpg): Shelves row 0 = S, row 1 = Unshelved
# (379, 200). Unshelved, newest file first (fix_mtime: name order): Alpha,
# Beta, Delta, Gamma, One, Twin.
# Its bar has one button (Select) over the whole bar -> (379, 136); in Select
#   mode four: kl_hsplit({16, 110, 726, 52}, 4, 12, i) = 172 px each at
#   x = 16 + 184*i: Move to… (i 1) 200..372 -> (286, 136), Delete (i 2)
#   384..556 -> (470, 136). A tap anywhere on a row toggles its checkbox: row i
#   centre y = 168 + 80*i + 40 -> rows 1, 2, 3 = 288, 368, 448.
# ui_pick from Unshelved: S, Unshelved -> row 0 (S) = (379, 136).
SHELF1="379 200"; BAR_ONE="379 136"; SEL_MOVE="286 136"; SEL_DELETE="470 136"
ROW1="379 288"; ROW2="379 368"; ROW3="379 448"; PICK_S="379 136"
cmd tap $SHELF1
cmd tap $BAR_ONE
cmd tap $ROW2
cmd tap $ROW3
cmd tap $SEL_MOVE
cmd tap $PICK_S
check "Select → Move to… moves exactly the two checked books" \
	wait_for 3 sh -c "test -e '$S/documents/S/Delta.epub' && test -e '$S/documents/S/Gamma.epub' && \
		test ! -e '$S/documents/Delta.epub' && test ! -e '$S/documents/Gamma.epub' && \
		test -e '$S/documents/Alpha.epub' && test -e '$S/documents/Beta.mobi' && \
		test -e '$S/documents/One.epub' && test -e '$S/documents/Twin.epub'"
# Still Unshelved, Select off: Alpha, Beta, One, Twin. Check Beta and One.
cmd tap $BAR_ONE
cmd tap $ROW1
cmd tap $ROW2
cmd tap $SEL_DELETE
cmd tap $DLG_OK
check "Select → Delete deletes exactly the two checked books" \
	wait_for 3 sh -c "test ! -e '$S/documents/Beta.mobi' && test ! -e '$S/documents/One.epub' && \
		test -e '$S/documents/Alpha.epub' && test -e '$S/documents/Twin.epub' && \
		test -e '$S/documents/S/Delta.epub' && test -e '$S/documents/S/Gamma.epub' && \
		test -e '$S/documents/S/notes.jpg'"
check "the batch delete logged two deletes" \
	sh -c "[ \$(grep -c 'organize: deleted .*/documents/\(Beta.mobi\|One.epub\)\$' '$T/log') -eq 2 ]"
check "kindling/ is never offered" sh -c "! grep 'organize' '$T/log' | grep -q -e 'kindling/' -e 'Hidden.epub' -e 'x.epub'"
check "kindling/ books are kept" test -e "$S/kindling/Hidden.epub" -a -e "$S/kindling/covers/x.epub"

# Settings (milestone 12): one fragment per group stream, in name order. Each
# starts and ends on the Settings main screen. Coordinates: the nav bar's
# Settings button, a group screen's Back button, and row i of the main screen
# or of a group screen (both have 80 px rows under a 64 px header).
SET_BACK="80 72"
set_xy() { echo "379 $((144 + 80 * $1))"; }
for f in "$HERE"/loop.d/*.sh; do
	[ -e "$f" ] || continue
	. "$f"
done

# Home order: Alpha, Delta, Gamma, Twin (newest first, none read: the fake
# reader wrote no .pos so far). Read Delta (cell 1) with a .pos written: back
# on Home it is cell 0, and stays there after the idle covers tick.
cmd tap 126 990
: > "$T/reader.pos"
nexit() { grep -c 'kindling-reader exited: 0' "$T/log"; }
ne=$(nexit)
nr=$(nreads)
cmd tap 379 289
check "cell 1 opens Delta" \
	wait_for 5 sh -c "[ \$(wc -l < '$T/reader.log') -gt $nr ] && tail -n 1 '$T/reader.log' | grep -qx '$S/documents/S/Delta.epub'"
wait_for 3 sh -c "[ \$(grep -c 'kindling-reader exited: 0' '$T/log') -gt $ne ]"
rm -f "$T/reader.pos"
sleep 0.5
ne=$(nexit)
nr=$(nreads)
cmd tap 126 289
check "the book just read comes first on Home" \
	wait_for 5 sh -c "[ \$(wc -l < '$T/reader.log') -gt $nr ] && tail -n 1 '$T/reader.log' | grep -qx '$S/documents/S/Delta.epub'"
wait_for 3 sh -c "[ \$(grep -c 'kindling-reader exited: 0' '$T/log') -gt $ne ]"

# SIGTERM while reading: the reader (its own process group) is stopped too.
# Home is the nav bar's left button.
cmd tap 126 990
echo 30 > "$T/reader.sleep"
nr=$(nreads)
cmd tap 126 289
check "a long read starts" wait_for 5 sh -c "[ \$(wc -l < '$T/reader.log') -gt $nr ]"
rpid=$(cat "$T/reader.pid")
check "launcher still alive" kill -0 "$LPID"
kill -TERM "$LPID"
check "SIGTERM ends the launcher" wait_for 3 sh -c "! kill -0 $LPID 2>/dev/null"
LPID=
check "SIGTERM while reading: the reader is gone" \
	sh -c "! kill -0 $rpid 2>/dev/null && ! pgrep -g $rpid >/dev/null"
check "SIGTERM: clean exit" grep -q "SIGTERM: exiting" "$T/log"
rm -f "$T/reader.sleep"

# A fresh launcher: the cover helper (hanging) restarts for the books without
# a result; SIGTERM kills it and the launcher exits.
start_launcher "$T/log2"
check "second launcher: a cover helper runs" wait_for 5 grep -q "covers: start .* pid " "$T/log2"
hpid=$(sed -n 's/.*covers: start .* pid \([0-9]*\)$/\1/p' "$T/log2" | tail -n 1)
kill -TERM "$LPID"
check "SIGTERM ends the second launcher" wait_for 3 sh -c "! kill -0 $LPID 2>/dev/null"
LPID=
check "SIGTERM stops the cover helper" \
	sh -c "grep -q 'covers: stopped' '$T/log2' && grep -q 'SIGTERM: exiting' '$T/log2' && ! kill -0 $hpid 2>/dev/null"
if [ $fail -ne 0 ]; then
	echo "--- launcher log"; cat "$T/log"
	[ -e "$T/log2" ] && { echo "--- second launcher log"; cat "$T/log2"; }
	echo "test_loop: FAILED"; exit 1
fi
echo "test_loop: all checks passed"
