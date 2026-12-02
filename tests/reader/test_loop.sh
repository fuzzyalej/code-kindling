#!/bin/sh
# test_loop.sh — end-to-end test of kindling-reader's real event loop.
#
#   tests/reader/test_loop.sh <reader-mock> <fixtures dir> <reader fonts dir>
#
# reader-mock is the reader linked against libkindle-eink built with
# -DKINDLE_FB_MOCK (memory framebuffer). Touch input comes from a FIFO
# carrying struct input_event (KINDLE_TOUCH_DEV), written by python3
# (commands "tap X Y", "long X Y", "swipe X1 Y1 X2 Y2", and "burst X1 Y1
# X2 Y2 ...": taps written in one go, as if queued while the reader was
# busy); powerd events go
# through the events FIFO. Every step waits for the reader's debug log
# (KINDLING_DEBUG=1: "event: ...", "page: C/P", "refresh: ...") with a
# timeout instead of sleeping. LOOP_TIMEOUT (s, default 15) bounds each wait.
set -u
BIN=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
FIX=$(cd "$2" && pwd)
FONTS=$(cd "$3" && pwd)
HERE=$(cd "$(dirname "$0")" && pwd)
TMO=${LOOP_TIMEOUT:-15}
command -v python3 >/dev/null || { echo "test_loop: python3 missing, skipped"; exit 0; }

T=$(mktemp -d "${TMPDIR:-/tmp}/rd-loop.XXXXXX")
WPID=
cleanup() {
	[ -n "${RPID:-}" ] && kill "$RPID" 2>/dev/null
	[ -n "$WPID" ] && kill "$WPID" 2>/dev/null
	[ -n "${HPID:-}" ] && kill "$HPID" 2>/dev/null
	chmod -R u+w "$T" 2>/dev/null
	rm -rf "$T"
}
trap cleanup EXIT INT TERM

fail=0
check() { # check <desc> <command...>
	d=$1; shift
	if "$@"; then echo "  ok   $d"; else echo "  FAIL $d"; fail=1; fi
}
wait_for() { # wait_for <seconds> <command...>
	n=$(( $1 * 20 )); shift
	while [ $n -gt 0 ]; do "$@" && return 0; sleep 0.05; n=$((n - 1)); done
	return 1
}

mkfifo "$T/touch" "$T/events" "$T/cmd"

# Writer: keeps the touch FIFO open (O_RDWR: the reader never sees a hangup
# between instances) and turns commands from $T/cmd into input_event structs.
python3 -I - "$T/touch" "$T/cmd" <<'EOF' &
import os, struct, sys, time
fd = os.open(sys.argv[1], os.O_RDWR)
fmt = "llHHi"  # struct input_event: timeval + type + code + value
def ev(t, c, v):
    s, us = divmod(int(time.time() * 1e6), 1000000)
    os.write(fd, struct.pack(fmt, s, us, t, c, v))
def pos(x, y):
    ev(3, 0, x); ev(3, 1, y)
def down(x, y):
    pos(x, y); ev(1, 330, 1); ev(0, 0, 0)
def up():
    ev(1, 330, 0); ev(0, 0, 0)
while True:
    with open(sys.argv[2]) as f:
        for line in f:
            p = line.split()
            if not p:
                continue
            a = [int(v) for v in p[1:]]
            if p[0] == "burst":
                evs = []
                for i in range(0, len(a) - 1, 2):
                    s_, us = divmod(int(time.time() * 1e6), 1000000)
                    for t, c, v in ((3, 0, a[i]), (3, 1, a[i + 1]), (1, 330, 1), (0, 0, 0),
                                    (1, 330, 0), (0, 0, 0)):
                        evs.append(struct.pack(fmt, s_, us, t, c, v))
                os.write(fd, b"".join(evs))
                continue
            down(a[0], a[1])
            if p[0] == "swipe":
                for i in range(1, 6):
                    time.sleep(0.02)
                    pos(a[0] + (a[2] - a[0]) * i // 5, a[1] + (a[3] - a[1]) * i // 5)
                    ev(0, 0, 0)
            else:
                time.sleep(0.05 if p[0] == "tap" else 0.8)
            up()
EOF
WPID=$!

# ---- one reader instance at a time ----------------------------------------
# start <storage> <book>: runs the reader in the background; LOG, RPID and
# RC (file receiving the exit code) describe it. Waits for "open at" or exit.
# TOUCH / EVENTS: the touch device and events FIFO of the next start; XENV:
# extra VAR=value words for its environment (split on spaces).
N=0
TOUCH=$T/touch
EVENTS=$T/events
start() {
	N=$((N + 1))
	LOG=$T/log.$N
	RC=$T/rc.$N
	: > "$LOG"
	M=0
	rm -f "$T/pid"
	(
		env KINDLING_DEBUG=1 KINDLING_STORAGE="$1" KINDLING_EVENTS="$EVENTS" ${XENV:-} \
			KINDLING_ACTIVITY="$T/activity" KINDLING_FONT="$HERE/../fonts/DejaVuSans.ttf" \
			KINDLING_READER_FONTS="$FONTS" KINDLE_TOUCH_DEV="$TOUCH" \
			KINDLING_TOUCH_RANGE=0,757,0,1023 \
			sh -c 'echo $$ > "$0"; exec "$@"' "$T/pid" "$BIN" "$2" > "$LOG" 2>&1
		echo $? > "$RC"
	) &
	wait_for "$TMO" test -s "$T/pid"
	RPID=$(cat "$T/pid")
	wait_for "$TMO" sh -c "grep -q '^open at ' '$LOG' || test -s '$RC'"
}
finished() { # wait for the instance to exit; its code in $CODE
	CODE=
	wait_for "$TMO" test -s "$RC" || return 1
	CODE=$(cat "$RC")
	RPID=
}
exits_with() { finished && test "$CODE" = "$1"; }
M=0
mark() { M=$(wc -l < "$LOG"); }
since() { tail -n +"$((M + 1))" "$LOG"; } # log lines after the mark
seen() { since | grep -q "$1"; }
count() { since | grep -c "$1"; }
wait_log() { wait_for "$TMO" seen "$1"; } # wait_log <regex>: after the mark
# gesture <cmd...>: mark, send, wait until the reader logged the event.
gesture() {
	mark
	echo "$*" > "$T/cmd"
	wait_for "$TMO" seen "^event: $1"
}
pos_file() { ls "$1"/kindling/reader/*.pos 2>/dev/null | head -n 1; }
pages_file() { ls "$1"/kindling/reader/*.pages 2>/dev/null | head -n 1; }
# The reader's page-count helper (the sleep-cover helper may run once the
# page counter is done), "" if none.
helper_pid() { ps -o pid=,args= --ppid "$RPID" 2>/dev/null | awk '/ --paginate /{ print $1; exit }'; }
no_zombie() { ! ps -o stat= --ppid "$RPID" 2>/dev/null | grep -q Z; }
gone() { ! kill -0 "$1" 2>/dev/null; }
# CPU ticks (utime + stime) of the reader so far.
cpu_ticks() { awk '{ print $14 + $15 }' "/proc/$RPID/stat"; }
# Wait for a helper and put its pid in HP.
catch_helper() { wait_for "$TMO" sh -c "ps -o args= --ppid $RPID | grep -q -e ' --paginate '" && HP=$(helper_pid) && test -n "$HP"; }

echo "test_loop"
S=$T/s1
mkdir -p "$S"
start "$S" "$FIX/small.epub"
check "open at 0/0 logged" grep -q '^open at 0/0$' "$LOG"

# 1-2: next page
gesture tap 700 512
check "activity file touched on the first tap" test -e "$T/activity"
touch -d @946684800 "$T/activity"
check "tap right -> page: 0/1" wait_log '^page: 0/1$'
check ".pos has PAGE=1" wait_for "$TMO" grep -q '^PAGE=1$' "$(pos_file "$S")"

# 3: previous; again on the first page: nothing refreshed (proven by the
# next turn's refresh being the only one after the no-op tap)
gesture tap 100 512
check "tap left -> page: 0/0" wait_log '^page: 0/0$'
check "every gesture bumps the activity mtime" test "$(stat -c %Y "$T/activity")" -gt 946684800
gesture tap 100 512
echo "tap 700 512" > "$T/cmd"
wait_log '^page: 0/1$'
check "prev on page 1 submits no refresh" test "$(count '^refresh:')" -eq 1
gesture tap 100 512
wait_log '^page: 0/0$'

# 4: swipe left = next
gesture swipe 600 500 200 500
check "swipe left -> page: 0/1" wait_log '^page: 0/1$'

# 6: menu, A+ (size 2 -> 3), close
gesture tap 379 512
check "centre tap -> menu: open" wait_log '^menu: open$'
gesture tap 300 856
check "A+ writes SIZE=3" wait_for "$TMO" grep -q '^SIZE=3$' "$S/kindling/reader/settings.conf"
gesture tap 379 500
check "tap outside the menu -> menu: close" wait_log '^menu: close$'

# 7: suspend with the menu open; wake redraws the page
gesture tap 379 512
wait_log '^menu: open$'
mark
printf 'suspend\n' > "$T/events"
check "suspend line -> powerd: suspend" wait_log '^powerd: suspend$'
mark
printf 'wake\n' > "$T/events"
check "wake line -> powerd: wake" wait_log '^powerd: wake$'
check "wake: full GC16 redraw" wait_log '^refresh: GC16 full=1$'
gesture tap 700 512
check "suspend with the menu open -> wake redraws the page (taps turn)" wait_log '^page: '

# 8: Library
gesture tap 379 512
wait_log '^menu: open$'
gesture tap 100 36
check "Library -> exit: 0 logged" wait_log '^exit: 0$'
check "Library -> process exits 0" exits_with 0
last_page=$(grep '^page: ' "$LOG" | tail -n 1 | cut -d' ' -f2)

# 9 + 13: restart where we left off; SIGTERM saves and exits 0
start "$S" "$FIX/small.epub"
check "restart opens at the last page ($last_page)" grep -q "^open at $last_page\$" "$LOG"
gesture tap 700 512
wait_log '^page: '
p=$(grep '^page: ' "$LOG" | tail -n 1 | cut -d/ -f2)
pf=$(pos_file "$S")
rm -f "$pf"
kill -TERM "$RPID"
check "SIGTERM -> exit 0" exits_with 0
check "SIGTERM -> exit: 0 logged" grep -q '^exit: 0$' "$LOG"
check "SIGTERM -> .pos written (PAGE=$p)" grep -q "^PAGE=$p\$" "$pf"

# 5: six turns in long.epub's first chapter: five turn refreshes, then GC16
S=$T/s2
mkdir -p "$S"
start "$S" "$FIX/long.epub"
mark
for i in 1 2 3 4 5 6; do
	echo "tap 700 512" > "$T/cmd"
	wait_for "$TMO" test "$(count '^refresh:')" -ge "$i"
done
check "six turns stay in chapter 0" test "$(count '^page: 0/')" -eq 6
check "turns 1-5 use the turn mode (GL16 partial)" \
	test "$(since | grep '^refresh:' | head -n 5 | grep -c '^refresh: GL16 full=0$')" -eq 5
check "the sixth turn is GC16" \
	test "$(since | grep '^refresh:' | sed -n 6p)" = "refresh: GC16 full=1"
kill -TERM "$RPID"
finished

# 5b: fast taps (queued while the panel is busy) are netted into one turn:
# only the final page is rendered and refreshed; a non-turn gesture in the
# queue ends the netting and is handled right after.
S=$T/s2b
mkdir -p "$S"
start "$S" "$FIX/long.epub"
gesture tap 700 512
wait_log '^page: 0/1$'
mark
echo "burst 700 512 700 512 700 512 700 512" > "$T/cmd"
check "burst of 4 next taps -> page: 0/5" wait_log '^page: 0/5$'
check "burst of 4 -> logged as one turn" wait_log '^turn: 4 gestures -> +4$'
check "burst of 4 -> one page shown, one refresh" \
	sh -c "test \"\$(tail -n +$((M + 1)) '$LOG' | grep -c '^page: ')\" -eq 1 && \
		test \"\$(tail -n +$((M + 1)) '$LOG' | grep -c '^refresh: ')\" -eq 1"
mark
echo "burst 700 512 700 512 100 512 700 512" > "$T/cmd"
check "next, next, prev, next -> +2 (page: 0/7)" wait_log '^page: 0/7$'
check "mixed burst -> turn: 4 gestures -> +2" wait_log '^turn: 4 gestures -> +2$'
check "mixed burst -> no intermediate page" test "$(count '^page: ')" -eq 1
mark
echo "burst 700 512 700 512 379 512" > "$T/cmd"
check "next, next, centre -> page: 0/9" wait_log '^page: 0/9$'
check "... then the menu opens" wait_log '^menu: open$'
check "... the centre tap ended the netting (2 gestures)" wait_log '^turn: 2 gestures -> +2$'
gesture tap 379 300
wait_log '^menu: close$'
mark
echo "burst 700 512 100 512" > "$T/cmd"
check "next, prev -> nets to 0: logged" wait_log '^turn: 2 gestures -> +0$'
sleep 0.3
check "next, prev -> nothing shown" test "$(count '^page: ')" -eq 0
kill -TERM "$RPID"
finished

# 5c: the book's own contents page: a tap on its link (in the "previous
# page" zone) jumps like a Contents entry; a tap beside it still turns.
# links.epub at the default size: "The deep part" spans ~(78,244)-(333,281).
S=$T/s2c
mkdir -p "$S"
start "$S" "$FIX/links.epub"
# "The missing note, wide link" (~(78,395)-(571,432)) points at a #fragment
# that does not exist: a tap on its right end (right third) turns the page,
# also when netted with a following next tap (turn_dir sees the fallback).
gesture tap 560 413
check "tap on an unresolvable link -> link: ... unresolved" wait_log '^link: .*#no-such-note unresolved$'
check "tap on an unresolvable link -> the page turns" wait_log '^page: 0/1$'
gesture tap 100 512
wait_log '^page: 0/0$'
mark
echo "burst 560 413 700 512" > "$T/cmd"
check "unresolvable link + next, netted -> turn: 2 gestures -> +2" wait_log '^turn: 2 gestures -> +2$'
check "unresolvable link + next, netted -> page: 0/2" wait_log '^page: 0/2$'
echo "burst 100 512 100 512" > "$T/cmd"
wait_log '^page: 0/0$'
mark
gesture tap 150 262
check "tap on an in-book link -> link: ...#deep -> 2/N" wait_log '^link: .*ch3.xhtml#deep -> 2/[1-9][0-9]*$'
check "in-book link -> GC16 full" wait_log '^refresh: GC16 full=1$'
target=$(since | grep '^page: ' | tail -n 1 | cut -d' ' -f2)
check "in-book link -> .pos at the target ($target)" \
	wait_for "$TMO" grep -q "^PAGE=${target#*/}\$" "$(pos_file "$S")"
gesture tap 700 800
check "a tap elsewhere still turns the page" wait_log "^page: 2/$(( ${target#*/} + 1 ))\$"
kill -TERM "$RPID"
finished

# 10: read-only state dir: turns still work, one save failure per turn
if [ "$(id -u)" = 0 ]; then
	echo "  skip read-only state dir (root)"
else
	S=$T/s3
	mkdir -p "$S/kindling/reader"
	chmod 0555 "$S/kindling/reader"
	start "$S" "$FIX/small.epub"
	wait_for "$TMO" grep -q '^save failed:' "$LOG" # the opening page's save
	mark
	echo "tap 700 512" > "$T/cmd"
	wait_log '^page: 0/1$'
	echo "tap 100 512" > "$T/cmd"
	wait_log '^page: 0/0$'
	wait_for "$TMO" test "$(count '^save failed:')" -ge 2
	check "read-only state dir: turns still work" test "$(count '^page: ')" -eq 2
	check "read-only state dir: one save failed: per turn" test "$(count '^save failed:')" -eq 2
	kill -TERM "$RPID"
	finished
	chmod 0755 "$S/kindling/reader"
fi

# 11: garbage .pos
S=$T/s4
mkdir -p "$S"
start "$S" "$FIX/small.epub"
gesture tap 700 512
wait_log '^page: 0/1$'
kill -TERM "$RPID"
finished
printf 'CHAPTER=zz\nPAGE=-3\n' > "$(pos_file "$S")"
start "$S" "$FIX/small.epub"
check "garbage .pos opens at the start" grep -q '^open at 0/0$' "$LOG"
mark
printf 'suspend\n' > "$T/events"
wait_log '^powerd: suspend$'
kill -TERM "$RPID"
check "SIGTERM while suspended -> exit 0" exits_with 0

# KINDLING_EVENTS is a regular file: no powerd events, reading goes on
: > "$T/notfifo"
EVENTS=$T/notfifo
start "$S" "$FIX/small.epub"
EVENTS=$T/events
check "events path not a FIFO: logged" grep -q 'is not a FIFO' "$LOG"
gesture tap 700 512
check "events path not a FIFO: turns still work" wait_log '^page: '
kill -TERM "$RPID"
check "events path not a FIFO: SIGTERM -> exit 0" exits_with 0

# 12: a broken book
start "$S" "$FIX/broken.epub"
check "broken.epub -> exit 2" exits_with 2
check "broken.epub -> nothing refreshed" sh -c "! grep -q '^refresh:' '$LOG'"

# 14: the touchscreen disappears while suspended: the wake drain fails, one
# reopen attempt fails too -> exit 3 (position saved), not a reader without
# input. The FIFO's only writer is a `sleep` holding it open.
S=$T/s5
mkdir -p "$S"
mkfifo "$T/touch2"
sleep 600 <> "$T/touch2" &
HPID=$!
TOUCH=$T/touch2
start "$S" "$FIX/small.epub"
TOUCH=$T/touch
mark
printf 'suspend\n' > "$T/events"
wait_log '^powerd: suspend$'
rm -f "$T/touch2" "$(pos_file "$S")"
kill "$HPID"
printf 'wake\n' > "$T/events"
check "touchscreen gone at wake -> exit 3" exits_with 3
check "touchscreen gone at wake -> logged" grep -q '^error: touchscreen lost (cannot reopen)$' "$LOG"
check "touchscreen gone at wake -> a single reopen attempt" \
	test "$(grep -c '^touch: read error' "$LOG")" -eq 1
check "touchscreen gone at wake -> position saved" test -n "$(pos_file "$S")"

# 15: reads keep failing although the device reopens (a directory: open
# works, read fails): bounded retries with backoff, then exit 3.
mkdir -p "$T/touchdir"
TOUCH=$T/touchdir
t0=$(date +%s)
start "$S" "$FIX/small.epub"
TOUCH=$T/touch
check "touch reads keep failing -> exit 3" exits_with 3
t1=$(date +%s)
check "touch reads keep failing -> 2 reopens, then lost" \
	test "$(grep -c '^touch: read error' "$LOG")" -eq 2
check "touch reads keep failing -> logged" grep -q '^error: touchscreen lost (repeated read errors)$' "$LOG"
check "touch reads keep failing -> exit within $TMO s (backoff, no spin)" test $((t1 - t0)) -le "$TMO"

# 16: the page-count helper: within 30 s of opening long.epub the counts are
# cached and the menu shows exact page numbers; the helper is reaped.
S=$T/s6
mkdir -p "$S"
start "$S" "$FIX/long.epub"
check "helper: pages: started after the first page" wait_log '^pages: started$'
check "helper: pages: total N within 30 s" wait_for 30 seen '^pages: total '
total=$(grep '^pages: total ' "$LOG" | head -n 1 | cut -d' ' -f3)
check "helper: N > 100 ($total)" test "${total:-0}" -gt 100
check "helper: <key>.pages written" test -n "$(pages_file "$S")"
# (the sleep-cover helper may start once the page counter is done)
check "helper: reaped (no zombie, no page counter)" \
	wait_for 3 sh -c "! ps -o stat=,args= --ppid $RPID | grep -q -e '^Z' -e ' --paginate '"
gesture tap 379 512
check "helper: menu shows page 1 of $total" \
	wait_log "^position: Chapter 1 · 0% · page 1 of $total\$"
gesture tap 100 36
check "helper: Library -> exit 0" exits_with 0
# reopened with the cache: no helper, exact label at once
start "$S" "$FIX/long.epub"
gesture tap 379 512
check "helper: cached counts -> page X of $total without a helper" \
	wait_log "^position: Chapter 1 · 0% · page 1 of $total\$"
check "helper: cached counts -> no pages: started" sh -c "! grep -q '^pages: started' '$LOG'"
kill -TERM "$RPID"
finished

# 16b: the menu is open when the helper finishes: its position text switches
# to "page X of Y" at once (DU on the position rect only).
S=$T/s6b
mkdir -p "$S"
XENV=KINDLING_READER_PAGINATE_DELAY_MS=2500
start "$S" "$FIX/long.epub"
XENV=
wait_log '^pages: started$'
gesture tap 379 512
check "open menu before the counts: percentage label" wait_log '^position: Chapter 1 · [0-9]*%$'
mark
check "open menu: pages: total N arrives" wait_for 30 seen '^pages: total '
check "open menu: position switches to page 1 of $total" \
	wait_log "^position: Chapter 1 · 0% · page 1 of $total\$"
check "open menu: one DU partial for it" \
	wait_for "$TMO" sh -c "tail -n +$((M + 1)) '$LOG' | sed -n '/^position: /,\$p' | grep -q '^refresh: DU full=0\$'"
kill -TERM "$RPID"
finished

# 16c: the helper finishes while suspended with the menu open: reaped on the
# suspend wait's 30 s tick without drawing (only the sleep screen's refresh
# between suspend and wake); after wake the numbers are exact.
S=$T/s6c
mkdir -p "$S"
XENV=KINDLING_READER_PAGINATE_DELAY_MS=1500
start "$S" "$FIX/long.epub"
XENV=
wait_log '^pages: started$'
gesture tap 379 512
wait_log '^menu: open$'
mark
printf 'suspend\n' > "$T/events"
wait_log '^powerd: suspend$'
check "suspended: helper reaped on the 30 s tick" wait_for 45 seen '^pages: total '
printf 'wake\n' > "$T/events"
wait_log '^powerd: wake$'
asleep=$(since | sed -n '/^powerd: suspend$/,/^powerd: wake$/p')
check "suspended: only the sleep screen refreshed" \
	test "$(echo "$asleep" | grep -c '^refresh:')" -eq 1
check "suspended: no menu redraw (no position: line)" \
	sh -c "! echo \"\$1\" | grep -q '^position:'" sh "$asleep"
gesture tap 379 512
check "after wake: menu shows page 1 of $total" \
	wait_log "^position: Chapter 1 · 0% · page 1 of $total\$"
kill -TERM "$RPID"
finished

# 17: a size change while the helper runs: cancelled, then restarted for the
# new size; no zombie; the reader idles meanwhile (no busy loop).
S=$T/s7
mkdir -p "$S"
XENV=KINDLING_READER_PAGINATE_DELAY_MS=20000
start "$S" "$FIX/long.epub"
wait_log '^pages: started$'
catch_helper
h1=$HP
c0=$(cpu_ticks)
sleep 2
c1=$(cpu_ticks)
check "helper running: reader idle for 2 s uses < 0.2 s CPU ($((c1 - c0)) ticks)" \
	test $((c1 - c0)) -lt 20
gesture tap 379 512
wait_log '^menu: open$'
gesture tap 300 856
check "size change -> pages: cancelled" wait_log '^pages: cancelled$'
check "size change -> pages: started again (after the cancel)" \
	wait_for "$TMO" sh -c "tail -n +$((M + 1)) '$LOG' | sed -n '/^pages: cancelled\$/,\$p' | grep -q '^pages: started\$'"
check "size change -> old helper gone" gone "$h1"
check "size change -> no zombie" no_zombie
catch_helper
check "size change -> a new helper runs" test "$HP" != "$h1"

# 18: exit while the helper runs (Library, SIGTERM, touch loss, failed
# restyle): no helper process left.
gesture tap 100 36
check "Library with the helper running -> exit 0" exits_with 0
check "Library with the helper running -> helper gone" gone "$HP"
start "$S" "$FIX/long.epub"
catch_helper
kill -TERM "$RPID"
check "SIGTERM with the helper running -> exit 0" exits_with 0
check "SIGTERM with the helper running -> helper gone" gone "$HP"
TOUCH=$T/touchdir
start "$S" "$FIX/long.epub"
TOUCH=$T/touch
catch_helper
check "touch lost with the helper running -> exit 3" exits_with 3
check "touch lost with the helper running -> helper gone" gone "$HP"
cp "$FIX/long.epub" "$T/vanish.epub"
start "$S" "$T/vanish.epub"
catch_helper
gesture tap 379 512
wait_log '^menu: open$'
rm -f "$T/vanish.epub"
gesture tap 300 856
check "failed restyle with the helper running -> exit 2" exits_with 2
check "failed restyle with the helper running -> helper gone" gone "$HP"
XENV=

# 19: the sleep screen chosen in Settings (settings.conf, shared with the
# launcher): Blank is all white; with an owner name, a band at the bottom.
# reader-mock writes the framebuffer after drawing it to
# $KINDLING_READER_SLEEP_DUMP (mock builds only).
sleep_dump_ok() { # sleep_dump_ok <pgm> <band 0|1>
	python3 -I - "$1" "$2" <<'PY'
import sys
data = open(sys.argv[1], "rb").read()
head = b"P5\n758 1024\n255\n"
assert data.startswith(head), "bad header"
px = data[len(head):]
W, H, BAND = 758, 1024, 72
assert len(px) == W * H, "size"
top = px[: W * (H - BAND)]
assert all(b == 0xFF for b in top), "above the band: not all white"
bottom = px[W * (H - BAND):]
if sys.argv[2] == "1":
    assert all(b == 0 for b in bottom[: 2 * W]), "no black rule"
    assert sum(1 for b in bottom if b < 0x80) > 100, "no band text"
else:
    assert all(b == 0xFF for b in bottom), "band without an owner"
PY
}
for band in 0 1; do
	S2=$T/sleep$band
	mkdir -p "$S2/kindling"
	printf 'KINDLING_SLEEP_SCREEN=blank\n' > "$S2/kindling/settings.conf"
	[ $band = 1 ] && printf "KINDLING_OWNER_NAME='O'\\\\''Brien'\n" >> "$S2/kindling/settings.conf"
	rm -f "$T/sleep.pgm"
	XENV="KINDLING_READER_SLEEP_DUMP=$T/sleep.pgm"
	start "$S2" "$FIX/small.epub"
	XENV=
	if [ $band = 0 ]; then
		check "the sleep-cover helper starts after the page counter" \
			wait_for "$TMO" sh -c "sed -n '/^pages: total /,\$p' '$LOG' | grep -q '^sleep-cover: started\$'"
		check "the sleep-cover helper finishes" wait_log '^sleep-cover: done$'
		check "sleep cover saved for the opened book" \
			sh -c "ls '$S2/kindling/covers/'*-sleep.pgm >/dev/null 2>&1"
	fi
	mark
	printf 'suspend\n' > "$T/events"
	wait_log '^powerd: suspend$'
	check "suspend, sleep screen blank (owner $band): logged" wait_log '^sleep: blank'
	check "suspend, sleep screen blank (owner $band): framebuffer" wait_for "$TMO" test -s "$T/sleep.pgm"
	check "blank sleep screen is white, band only with an owner ($band)" sleep_dump_ok "$T/sleep.pgm" $band
	printf 'wake\n' > "$T/events"
	wait_log '^powerd: wake$'
	kill -TERM "$RPID"
	exits_with 0
done
if [ $fail -ne 0 ]; then
	for f in "$T"/log.*; do echo "--- $f"; cat "$f"; done
	echo "test_loop: FAILED"; exit 1
fi
echo "test_loop: all checks passed"
