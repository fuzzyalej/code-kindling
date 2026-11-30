#!/bin/sh
# Integration test for kindling-powerd against a fake sysfs tree.
#
# usage: test_integration.sh path/to/kindling-powerd
#
# Phase A (power key, /sys/power/state is a FIFO so "suspend" blocks like the
#          real kernel write does):
#   - status file reports battery/charging/charger values
#   - writing 50 to the control file sets brightness to 50% of max_brightness
#   - battery changes are picked up on the next poll
#   - KEY_POWER press: state=suspending, frontlight 0, "mem" written,
#     then frontlight restored, state=awake, "wake" on the events FIFO
#   - a second press within the debounce window is ignored
# Phase B (idle, /sys/power/state is a regular file):
#   - touching the activity file postpones idle suspend
#   - idle timeout writes "mem", restores frontlight, emits "wake"
#   - SIGTERM exits 0 and leaves the frontlight at the remembered level
# Phase C (charger online, /sys/power/state is a regular file):
#   - no idle suspend while charger_online=1 (power key suspend while plugged
#     in is covered in phase A, where the charger is online)
#   - unplugging restarts the idle timer, then idle suspend happens
#   - KINDLING_IDLE_WHEN_PLUGGED=1 idle-suspends while plugged in

set -u

BIN=${1:?usage: $0 path/to/kindling-powerd}
case $BIN in /*) ;; *) BIN=$(pwd)/$BIN ;; esac

T=$(mktemp -d "${TMPDIR:-/tmp}/powerd-test.XXXXXX")
PID=
READER=
FAILS=0

cleanup() {
	[ -n "$READER" ] && kill "$READER" 2>/dev/null
	if [ -n "$PID" ] && kill -0 "$PID" 2>/dev/null; then
		# unblock a pending FIFO suspend write, then stop
		[ -p "$T/sys/power/state" ] && timeout 1 cat "$T/sys/power/state" >/dev/null 2>&1
		kill -KILL "$PID" 2>/dev/null
	fi
	rm -rf "$T"
}
trap cleanup EXIT INT TERM

pass() { echo "  ok   - $1"; }
fail() { echo "  FAIL - $1"; FAILS=$((FAILS + 1)); }

# wait_for <seconds> <shell condition>
wait_for() {
	_n=$(awk "BEGIN { print int($1 * 10) }")
	shift
	while [ "$_n" -gt 0 ]; do
		if eval "$*"; then return 0; fi
		sleep 0.1
		_n=$((_n - 1))
	done
	eval "$*"
}

check() { # check <description> <seconds> <condition>
	_d=$1; shift
	if wait_for "$@"; then pass "$_d"; else fail "$_d"; fi
}

status_has() { grep -qx "$1" "$T/run/status" 2>/dev/null; }
bright() { cat "$BL/brightness" 2>/dev/null; }

# Emit one struct input_event (native layout) to the fake power-key FIFO.
power_press() {
	python3 -c 'import struct,sys; sys.stdout.buffer.write(struct.pack("@llHHi",0,0,1,116,1) + struct.pack("@llHHi",0,0,0,0,0))' \
		> "$T/powerkey"
}

# Start a reader on the events FIFO that appends each line to $T/events.out.
start_reader() {
	: > "$T/events.out"
	( exec 3<>"$T/run/events"
	  while IFS= read -r line <&3; do echo "$line" >> "$T/events.out"; done ) &
	READER=$!
	sleep 0.2
}
stop_reader() { kill "$READER" 2>/dev/null; wait "$READER" 2>/dev/null; READER=; }

# ---- fake tree ---------------------------------------------------------------
BAT=$T/sys/class/power_supply/max77696-battery
CHG=$T/sys/class/power_supply/max77696-charger
BL=$T/sys/devices/platform/imx-i2c.0/i2c-0/0-003c/max77696-bl.0/backlight/max77696-bl
mkdir -p "$BAT" "$CHG" "$BL" "$T/sys/power" "$T/run" "$T/input"
echo 73 > "$BAT/capacity"
echo Discharging > "$BAT/status"
echo 0 > "$CHG/online"
echo 200 > "$BL/max_brightness"
echo 20 > "$BL/brightness"
mkfifo "$T/powerkey"

export KINDLING_SYSROOT="$T"
export KINDLING_STATUS="$T/run/status"
export KINDLING_FRONTLIGHT="$T/run/frontlight"
export KINDLING_EVENTS="$T/run/events"
export KINDLING_ACTIVITY="$T/run/activity"
export KINDLING_INPUT_DIR="$T/input"
export KINDLING_POWER_DEV="$T/powerkey"
export KINDLING_POLL_INTERVAL=0.2

command -v python3 >/dev/null || { echo "python3 required"; exit 1; }

# ---- phase A -----------------------------------------------------------------
echo "phase A: status, frontlight, power key"
mkfifo "$T/sys/power/state"
KINDLING_IDLE_TIMEOUT=0 "$BIN" -v 2> "$T/powerd-a.log" &
PID=$!

check "status file reports battery=73" 3 'status_has battery=73'
check "status reports charging=0 charger_online=0" 1 \
	'status_has charging=0 && status_has charger_online=0'
check "adopts hardware frontlight level (20/200 -> 10%)" 1 'status_has frontlight=10'
check "status state=awake" 1 'status_has state=awake'
check "events FIFO created" 1 '[ -p "$T/run/events" ]'

echo 50 > "$T/run/frontlight"
check "control 50 -> brightness 100 of max 200" 3 '[ "$(bright)" = 100 ]'
check "status frontlight=50" 2 'status_has frontlight=50'

echo 64 > "$BAT/capacity"; echo Charging > "$BAT/status"; echo 1 > "$CHG/online"
check "battery refresh picks up 64 / charging" 3 \
	'status_has battery=64 && status_has charging=1 && status_has charger_online=1'

start_reader
power_press
check "power key -> state=suspending" 3 'status_has state=suspending'
check "frontlight off while suspending" 1 '[ "$(bright)" = 0 ]'
STATE=$(timeout 3 cat "$T/sys/power/state")
if [ "$STATE" = mem ]; then pass "wrote 'mem' to power/state"; else fail "power/state got '$STATE'"; fi
check "'suspend' then 'wake' on events FIFO" 3 \
	'grep -qx suspend "$T/events.out" && grep -qx wake "$T/events.out"'
check "frontlight restored to 100 after resume" 1 '[ "$(bright)" = 100 ]'
check "state=awake after resume" 1 'status_has state=awake'

power_press   # within the 2 s debounce window: must be ignored
sleep 0.6
if status_has state=awake; then pass "power key debounced after resume"; else fail "debounce"; fi

sleep 2
power_press
check "power key works again after debounce" 3 'status_has state=suspending'
timeout 3 cat "$T/sys/power/state" > /dev/null
check "second wake" 3 '[ "$(grep -cx wake "$T/events.out")" -ge 2 ]'
stop_reader

kill -TERM "$PID"; wait "$PID"; RC=$?; PID=
if [ "$RC" = 0 ]; then pass "SIGTERM exits 0 (phase A)"; else fail "phase A exit code $RC"; fi

# ---- phase B -----------------------------------------------------------------
echo "phase B: idle timeout, activity file, SIGTERM"
rm -f "$T/sys/power/state" "$T/run/status"
: > "$T/sys/power/state"
echo Discharging > "$BAT/status"; echo 0 > "$CHG/online"   # on battery
echo 30 > "$T/run/frontlight"
touch "$T/run/activity"

KINDLING_IDLE_TIMEOUT=1.5 "$BIN" -v 2> "$T/powerd-b.log" &
PID=$!
check "control file applied at startup (30% -> 60)" 3 '[ "$(bright)" = 60 ]'

# keep the activity file fresh for ~3 s (> 1.5 s idle timeout)
i=0
while [ $i -lt 10 ]; do touch "$T/run/activity"; sleep 0.3; i=$((i + 1)); done
if [ ! -s "$T/sys/power/state" ]; then pass "activity file postpones idle suspend"
else fail "suspended despite activity"; fi

start_reader
check "idle timeout writes 'mem' to power/state" 4 'grep -qx mem "$T/sys/power/state"'
check "'wake' arrives on events FIFO" 3 'grep -qx wake "$T/events.out"'
check "frontlight restored after idle resume" 1 '[ "$(bright)" = 60 ]'
stop_reader
grep -q "suspending (idle timeout)" "$T/powerd-b.log" && pass "log mentions idle timeout" \
	|| fail "log mentions idle timeout"

kill -TERM "$PID"; wait "$PID"; RC=$?; PID=
if [ "$RC" = 0 ]; then pass "SIGTERM exits 0"; else fail "exit code $RC"; fi
if [ "$(bright)" = 60 ]; then pass "frontlight at remembered level after exit"
else fail "frontlight after exit is $(bright)"; fi

# ---- phase C -----------------------------------------------------------------
echo "phase C: no idle suspend while plugged in"
rm -f "$T/sys/power/state" "$T/run/status"
: > "$T/sys/power/state"
echo Charging > "$BAT/status"; echo 1 > "$CHG/online"

KINDLING_IDLE_TIMEOUT=0.8 "$BIN" -v 2> "$T/powerd-c.log" &
PID=$!
check "status charger_online=1" 3 'status_has charger_online=1'
sleep 2.5
if [ ! -s "$T/sys/power/state" ]; then pass "no idle suspend while charger_online=1"
else fail "idle-suspended while plugged in"; fi

echo Discharging > "$BAT/status"; echo 0 > "$CHG/online"
check "unplug noticed (charger_online=0)" 2 'status_has charger_online=0'
check "idle suspend after unplug + idle timeout" 4 'grep -qx mem "$T/sys/power/state"'
grep -q "charger disconnected" "$T/powerd-c.log" && pass "log mentions charger disconnected" \
	|| fail "log mentions charger disconnected"
kill -TERM "$PID"; wait "$PID"; RC=$?; PID=
if [ "$RC" = 0 ]; then pass "SIGTERM exits 0 (phase C)"; else fail "phase C exit code $RC"; fi

echo "phase C2: KINDLING_IDLE_WHEN_PLUGGED=1"
rm -f "$T/sys/power/state" "$T/run/status"
: > "$T/sys/power/state"
echo Charging > "$BAT/status"; echo 1 > "$CHG/online"
KINDLING_IDLE_WHEN_PLUGGED=1 KINDLING_IDLE_TIMEOUT=0.8 "$BIN" -v 2> "$T/powerd-c2.log" &
PID=$!
check "KINDLING_IDLE_WHEN_PLUGGED=1: idle suspend while plugged in" 4 \
	'grep -qx mem "$T/sys/power/state"'
kill -TERM "$PID"; wait "$PID"; RC=$?; PID=
if [ "$RC" = 0 ]; then pass "SIGTERM exits 0 (phase C2)"; else fail "phase C2 exit code $RC"; fi

if [ "$FAILS" -ne 0 ]; then
	echo "integration: $FAILS check(s) FAILED"
	echo "--- powerd log (A) ---"; cat "$T/powerd-a.log" 2>/dev/null
	echo "--- powerd log (B) ---"; cat "$T/powerd-b.log" 2>/dev/null
	echo "--- powerd log (C) ---"; cat "$T/powerd-c.log" 2>/dev/null
	echo "--- powerd log (C2) ---"; cat "$T/powerd-c2.log" 2>/dev/null
	exit 1
fi
echo "integration: all checks passed"
