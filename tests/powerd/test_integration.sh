#!/bin/sh
# Integration test for kindling-powerd against a fake sysfs tree.
#
# usage: test_integration.sh path/to/kindling-powerd
#
# Phase A (power key, /sys/power/state is a FIFO so "suspend" blocks like the
#          real kernel write does):
#   - status file reports battery/charging/charger values
#   - writing 50 to the control file sets brightness along the perceptual
#     curve (50% -> 513 of max 4095) and saves 50 to KINDLING_FL_SAVE
#   - battery changes are picked up on the next poll
#   - KEY_POWER press alone does not suspend; the release does:
#     state=suspending, frontlight 0, bl_power 4, both LEDs manual_mode 1 +
#     brightness 0 (old values in KINDLING_DARK_STATE, saved level kept),
#     "mem" written, then frontlight, bl_power and LEDs restored, state
#     file removed, state=awake, "wake" on the events FIFO
#   - the release of the wake press (pressed while suspended) does not
#     re-suspend
#   - a second press within the debounce window is ignored
#   - a hold longer than 3 s does not suspend
# Phase B (idle, /sys/power/state is a regular file):
#   - touching the activity file postpones idle suspend
#   - idle timeout writes "mem" only after KINDLING_SUSPEND_DELAY_MS,
#     restores frontlight, emits "wake"
#   - SIGTERM exits 0 and leaves the frontlight at the remembered level
# Phase C (charger online, /sys/power/state is a regular file):
#   - no idle suspend while charger_online=1 (power key suspend while plugged
#     in is covered in phase A, where the charger is online)
#   - unplugging restarts the idle timer, then idle suspend happens
#   - KINDLING_IDLE_WHEN_PLUGGED=1 idle-suspends while plugged in
# Phase D (suspend guard, KINDLING_NOSUSPEND flag file present):
#   - neither the power key nor the idle timeout suspends; logged
#   - removing the flag lets the next power key press suspend
# Phase E (persistence, no control file at startup):
#   - the level saved in KINDLING_FL_SAVE is restored at startup
#   - a dark state left by a powerd that died asleep is undone at startup
#   - a new level is saved; an empty KINDLING_FL_SAVE saves nothing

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
blpow() { cat "$BL/bl_power" 2>/dev/null; }
led() { # led <n>: "<manual_mode> <brightness>"
	echo "$(cat "$T/sys/devices/platform/imx-i2c.0/i2c-0/0-003c/max77696-leds.$1/manual_mode") $(cat "$T/sys/devices/platform/imx-i2c.0/i2c-0/0-003c/max77696-leds.$1/leds/max77696-leds.$1/brightness")"
}

# Emit KEY_POWER <value> + SYN_REPORT (native struct input_event layout) to
# the fake power-key FIFO.
power_ev() {
	python3 -c 'import struct,sys; v=int(sys.argv[1]); sys.stdout.buffer.write(struct.pack("@llHHi",0,0,1,116,v) + struct.pack("@llHHi",0,0,0,0,0))' \
		"$1" > "$T/powerkey"
}
power_down() { power_ev 1; }
power_up() { power_ev 0; }
power_press() { power_down; sleep 0.1; power_up; }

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
LED0=$T/sys/devices/platform/imx-i2c.0/i2c-0/0-003c/max77696-leds.0
LED1=$T/sys/devices/platform/imx-i2c.0/i2c-0/0-003c/max77696-leds.1
mkdir -p "$BAT" "$CHG" "$BL" "$T/sys/power" "$T/run" "$T/input" \
	"$LED0/leds/max77696-leds.0" "$LED1/leds/max77696-leds.1"
echo 0 > "$BL/bl_power"
echo 0 > "$LED0/manual_mode"; echo 255 > "$LED0/leds/max77696-leds.0/brightness"
echo 0 > "$LED1/manual_mode"; echo 0 > "$LED1/leds/max77696-leds.1/brightness"
echo 73 > "$BAT/capacity"
echo Discharging > "$BAT/status"
echo 0 > "$CHG/online"
echo 4095 > "$BL/max_brightness"
echo 5 > "$BL/brightness"
mkdir -p "$T/storage"
mkfifo "$T/powerkey"

export KINDLING_SYSROOT="$T"
export KINDLING_STATUS="$T/run/status"
export KINDLING_FRONTLIGHT="$T/run/frontlight"
export KINDLING_FL_SAVE="$T/storage/frontlight"
export KINDLING_EVENTS="$T/run/events"
export KINDLING_DARK_STATE="$T/run/dark"
export KINDLING_ACTIVITY="$T/run/activity"
export KINDLING_INPUT_DIR="$T/input"
export KINDLING_POWER_DEV="$T/powerkey"
export KINDLING_POLL_INTERVAL=0.2
export KINDLING_SUSPEND_DELAY_MS=0

command -v python3 >/dev/null || { echo "python3 required"; exit 1; }

# ---- phase A -----------------------------------------------------------------
echo "phase A: status, frontlight, power key"
mkfifo "$T/sys/power/state"
KINDLING_IDLE_TIMEOUT=0 "$BIN" -v 2> "$T/powerd-a.log" &
PID=$!

check "status file reports battery=73" 3 'status_has battery=73'
check "status reports charging=0 charger_online=0" 1 \
	'status_has charging=0 && status_has charger_online=0'
check "adopts hardware frontlight level (5/4095 -> 10%)" 1 'status_has frontlight=10'
if [ ! -e "$T/storage/frontlight" ]; then pass "adopted level is not saved"
else fail "adopted level was saved"; fi
check "status state=awake" 1 'status_has state=awake'
check "events FIFO created" 1 '[ -p "$T/run/events" ]'

echo 50 > "$T/run/frontlight"
check "control 50 -> brightness 513 of max 4095" 3 '[ "$(bright)" = 513 ]'
check "level 50 saved" 2 '[ "$(cat "$T/storage/frontlight" 2>/dev/null)" = 50 ]'
check "status frontlight=50" 2 'status_has frontlight=50'

echo 64 > "$BAT/capacity"; echo Charging > "$BAT/status"; echo 1 > "$CHG/online"
check "battery refresh picks up 64 / charging" 3 \
	'status_has battery=64 && status_has charging=1 && status_has charger_online=1'

start_reader
power_down
sleep 0.6
if status_has state=awake; then pass "power key press alone does not suspend"
else fail "suspended on press (before release)"; fi
power_up
check "power key release -> state=suspending" 3 'status_has state=suspending'
check "frontlight off while suspending" 1 '[ "$(bright)" = 0 ]'
check "backlight powered down while suspending (bl_power 4)" 1 '[ "$(blpow)" = 4 ]'
check "LEDs manual + off while suspending" 1 \
	'[ "$(led 0)" = "1 0" ] && [ "$(led 1)" = "1 0" ]'
check "dark state kept in KINDLING_DARK_STATE" 1 \
	'grep -qx "led0=0 255" "$T/run/dark" && grep -qx bl_power=0 "$T/run/dark"'
if [ "$(cat "$T/storage/frontlight")" = 50 ]; then pass "saved level untouched by sleep"
else fail "saved level changed by sleep: $(cat "$T/storage/frontlight")"; fi
power_down    # the wake press, while the suspend write is still blocked
STATE=$(timeout 3 cat "$T/sys/power/state")
if [ "$STATE" = mem ]; then pass "wrote 'mem' to power/state"; else fail "power/state got '$STATE'"; fi
check "'suspend' then 'wake' on events FIFO" 3 \
	'grep -qx suspend "$T/events.out" && grep -qx wake "$T/events.out"'
check "frontlight restored to 513 after resume" 1 '[ "$(bright)" = 513 ]'
check "bl_power back to 0 after resume" 1 '[ "$(blpow)" = 0 ]'
check "LEDs back to charger mode + old brightness after resume" 1 \
	'[ "$(led 0)" = "0 255" ] && [ "$(led 1)" = "0 0" ]'
check "dark state removed after resume" 1 '[ ! -e "$T/run/dark" ]'
check "state=awake after resume" 1 'status_has state=awake'
power_up      # release of the wake press: must not re-suspend
sleep 0.6
if status_has state=awake; then pass "wake-press release does not re-suspend"
else fail "wake-press release re-suspended"; fi

power_press   # within the 2 s debounce window: must be ignored
sleep 0.6
if status_has state=awake; then pass "power key debounced after resume"; else fail "debounce"; fi

sleep 2
power_down    # long hold (> 3 s): reboot territory, must not suspend
sleep 3.3
power_up
sleep 0.6
if status_has state=awake; then pass "power key held > 3 s does not suspend"
else fail "suspended after a > 3 s hold"; fi
grep -q "power key held .* not suspending" "$T/powerd-a.log" && pass "log mentions long hold" \
	|| fail "log mentions long hold"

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

KINDLING_SUSPEND_DELAY_MS=1000 KINDLING_IDLE_TIMEOUT=1.5 "$BIN" -v 2> "$T/powerd-b.log" &
PID=$!
check "control file applied at startup (30% -> 112)" 3 '[ "$(bright)" = 112 ]'

# keep the activity file fresh for ~3 s (> 1.5 s idle timeout)
i=0
while [ $i -lt 10 ]; do touch "$T/run/activity"; sleep 0.3; i=$((i + 1)); done
if [ ! -s "$T/sys/power/state" ]; then pass "activity file postpones idle suspend"
else fail "suspended despite activity"; fi

start_reader
check "idle timeout -> state=suspending" 4 'status_has state=suspending'
if [ ! -s "$T/sys/power/state" ]; then pass "power/state not written during the settle delay"
else fail "power/state written before KINDLING_SUSPEND_DELAY_MS"; fi
check "idle timeout writes 'mem' to power/state" 4 'grep -qx mem "$T/sys/power/state"'
check "'wake' arrives on events FIFO" 3 'grep -qx wake "$T/events.out"'
check "frontlight restored after idle resume" 1 '[ "$(bright)" = 112 ]'
stop_reader
grep -q "suspending (idle timeout)" "$T/powerd-b.log" && pass "log mentions idle timeout" \
	|| fail "log mentions idle timeout"

kill -TERM "$PID"; wait "$PID"; RC=$?; PID=
if [ "$RC" = 0 ]; then pass "SIGTERM exits 0"; else fail "exit code $RC"; fi
if [ "$(bright)" = 112 ]; then pass "frontlight at remembered level after exit"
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

# ---- phase D -----------------------------------------------------------------
echo "phase D: suspend guard (usb drive attached)"
rm -f "$T/sys/power/state" "$T/run/status"
: > "$T/sys/power/state"
echo Discharging > "$BAT/status"; echo 0 > "$CHG/online"   # idle suspend armed
touch "$T/run/nosuspend"
KINDLING_NOSUSPEND="$T/run/nosuspend" KINDLING_IDLE_TIMEOUT=0.8 "$BIN" -v 2> "$T/powerd-d.log" &
PID=$!
check "status state=awake (phase D)" 3 'status_has state=awake'
sleep 1.5
power_press
sleep 1
if [ ! -s "$T/sys/power/state" ] && status_has state=awake; then
	pass "flag present: no suspend (power key, idle timeout)"
else fail "suspended despite the nosuspend flag"; fi
grep -q "suspend blocked (usb drive attached), power key ignored" "$T/powerd-d.log" &&
	pass "log: suspend blocked (power key)" || fail "log: suspend blocked (power key)"
grep -q "suspend blocked (usb drive attached), idle timeout ignored" "$T/powerd-d.log" &&
	pass "log: suspend blocked (idle timeout)" || fail "log: suspend blocked (idle timeout)"
rm -f "$T/run/nosuspend"
sleep 2.1   # past the power key debounce
power_press
check "flag removed: power key suspends again" 3 'grep -qx mem "$T/sys/power/state"'
kill -TERM "$PID"; wait "$PID"; RC=$?; PID=
if [ "$RC" = 0 ]; then pass "SIGTERM exits 0 (phase D)"; else fail "phase D exit code $RC"; fi

# ---- phase E -----------------------------------------------------------------
echo "phase E: saved level restored after a reboot"
rm -f "$T/sys/power/state" "$T/run/frontlight" "$T/run/status"
: > "$T/sys/power/state"
echo 0 > "$BL/brightness"
# a powerd that died asleep: dark state left behind, LED/backlight dark
echo 4 > "$BL/bl_power"
echo 1 > "$LED0/manual_mode"; echo 0 > "$LED0/leds/max77696-leds.0/brightness"
printf 'bl_power=0\nled0=0 255\n' > "$T/run/dark"
check "level 30 saved (phase B)" 1 '[ "$(cat "$T/storage/frontlight" 2>/dev/null)" = 30 ]'
KINDLING_IDLE_TIMEOUT=0 "$BIN" -v 2> "$T/powerd-e.log" &
PID=$!
check "saved 30% restored at startup (raw 112)" 3 '[ "$(bright)" = 112 ]'
check "startup undoes a leftover dark state" 1 \
	'[ "$(blpow)" = 0 ] && [ "$(led 0)" = "0 255" ] && [ ! -e "$T/run/dark" ]'
check "status frontlight=30 after restore" 2 'status_has frontlight=30'
echo 45 > "$T/run/frontlight"
check "control 45 -> brightness 374" 3 '[ "$(bright)" = 374 ]'
check "level 45 saved" 2 '[ "$(cat "$T/storage/frontlight" 2>/dev/null)" = 45 ]'
[ ! -e "$T/storage/frontlight.tmp" ] && pass "no temp file left" || fail "temp file left"
kill -TERM "$PID"; wait "$PID"; RC=$?; PID=
rm -f "$T/run/frontlight"
echo 0 > "$BL/brightness"
KINDLING_FL_SAVE= KINDLING_IDLE_TIMEOUT=0 "$BIN" -v 2> "$T/powerd-e2.log" &
PID=$!
check "KINDLING_FL_SAVE empty: adopts hardware (0%)" 3 'status_has frontlight=0'
echo 60 > "$T/run/frontlight"
check "control 60 applied" 3 'status_has frontlight=60'
if [ "$(cat "$T/storage/frontlight")" = 45 ]; then pass "KINDLING_FL_SAVE empty: nothing saved"
else fail "KINDLING_FL_SAVE empty: saved anyway"; fi
kill -TERM "$PID"; wait "$PID"; RC=$?; PID=
if [ "$RC" = 0 ]; then pass "SIGTERM exits 0 (phase E)"; else fail "phase E exit code $RC"; fi

if [ "$FAILS" -ne 0 ]; then
	echo "integration: $FAILS check(s) FAILED"
	echo "--- powerd log (A) ---"; cat "$T/powerd-a.log" 2>/dev/null
	echo "--- powerd log (B) ---"; cat "$T/powerd-b.log" 2>/dev/null
	echo "--- powerd log (C) ---"; cat "$T/powerd-c.log" 2>/dev/null
	echo "--- powerd log (C2) ---"; cat "$T/powerd-c2.log" 2>/dev/null
	echo "--- powerd log (D) ---"; cat "$T/powerd-d.log" 2>/dev/null
	echo "--- powerd log (E) ---"; cat "$T/powerd-e.log" "$T/powerd-e2.log" 2>/dev/null
	exit 1
fi
echo "integration: all checks passed"
