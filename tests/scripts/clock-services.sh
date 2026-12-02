#!/bin/sh
# shellcheck shell=sh
#
# Host tests for the clock in the rootfs overlay:
#   /usr/sbin/kindling-ntp-sync   ntpd -q (30 s timeout) -> RTC + stamp
#   /etc/sv/ntp/run               KINDLING_NTP=0 keeps it down; waits for a
#                                 default route; hourly sync, retry in 2 min
#   /etc/runit/2                  TZ from settings.conf for every service
#   /etc/runit/1 (# --- clock)    RTC -> system clock only on an unset clock
#   busybox.fragment              NTPD and TIMEOUT applets
# ntpd, hwclock, timeout, route, sv, sleep, date and env are stubs that log
# their calls; kindling-setting is the real helper on a sandbox settings file.
#
# Usage: tests/scripts/clock-services.sh   (TEST_SH=dash to pick the shell)

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
BOARD="$ROOT/board/kindle/pw2"
OVL="$BOARD/rootfs-overlay"

if [ -z "${TEST_SH:-}" ]; then
    if command -v busybox >/dev/null 2>&1; then TEST_SH="busybox sh"
    elif command -v dash >/dev/null 2>&1; then TEST_SH="dash"
    else TEST_SH="sh"; fi
fi

PASS=0
FAIL=0
SB="$(mktemp -d "${TMPDIR:-/tmp}/kindling-clock.XXXXXX")" || exit 1
trap 'rm -rf "$SB"' EXIT
LOG="$SB/calls"

mkdir -p "$SB/bin" "$SB/storage/kindling" "$SB/run"
stub() { # stub <name> <body...>
    printf '#!/bin/sh\necho "%s $*" >> "%s"\n%s\n' "$1" "$LOG" "$2" > "$SB/bin/$1"
    chmod +x "$SB/bin/$1"
}
stub ntpd 'exit ${NTPD_RC:-0}'
stub hwclock ''
stub timeout 'shift; exec "$@"'
stub route 'echo "Kernel IP routing table"
echo "Destination     Gateway         Genmask         Flags Metric Ref    Use Iface"
[ -n "${DEFAULT_ROUTE:-}" ] && echo "0.0.0.0         192.168.1.1     0.0.0.0         UG    0      0        0 wlan0"
echo "192.168.15.0    0.0.0.0         255.255.255.0   U     0      0        0 usb0"'
stub sv ''
stub sleep ''
stub date 'case "$1" in +%s) echo 1796150000 ;; +%Y) echo "${STUB_YEAR:-2026}" ;; *) echo "Tue Dec  1 19:00:00 UTC 2026" ;; esac'
stub env ''
cp "$OVL/usr/sbin/kindling-setting" "$SB/bin/kindling-setting"
chmod +x "$SB/bin/kindling-setting"
for f in usr/sbin/kindling-ntp-sync etc/sv/ntp/run; do
    [ -f "$OVL/$f" ] && sed '/^PATH=/d' "$OVL/$f" > "$SB/bin/${f##*/}" && chmod +x "$SB/bin/${f##*/}"
done

export KINDLING_SETTINGS="$SB/storage/kindling/settings.conf"
export KINDLING_STORAGE="$SB/storage"

run() { # run <script> [args]: stubs first on PATH
    : > "$LOG"
    s=$1; shift
    PATH="$SB/bin:$PATH" $TEST_SH "$s" "$@" > "$SB/out" 2>&1
    RC=$?
}
ok()   { PASS=$((PASS + 1)); echo "  ok   - $1"; }
bad()  { FAIL=$((FAIL + 1)); echo "  FAIL - $1"; sed 's/^/         log: /' "$LOG"; sed 's/^/         out: /' "$SB/out"; }
check() { if eval "$2"; then ok "$1"; else bad "$1"; fi; }
called()     { check "$1" "grep -q -- '$2' '$LOG'"; }
not_called() { check "$1" "! grep -q -- '$2' '$LOG'"; }
before() { # before <desc> <first re> <second re>
    a=$(grep -n -- "$2" "$LOG" | head -n 1 | cut -d: -f1)
    b=$(grep -n -- "$3" "$LOG" | head -n 1 | cut -d: -f1)
    check "$1" "[ -n '$a' ] && [ -n '$b' ] && [ '$a' -lt '$b' ]"
}

echo "clock-services ($TEST_SH)"
check "kindling-ntp-sync exists and is executable" '[ -x "$OVL/usr/sbin/kindling-ntp-sync" ]'
check "ntp/run exists and is executable" '[ -x "$OVL/etc/sv/ntp/run" ]'

echo "kindling-ntp-sync"
rm -f "$SB/storage/kindling/ntp-synced"
run "$SB/bin/kindling-ntp-sync"
called "timeout 30 around ntpd" '^timeout 30 ntpd -n -q -p pool.ntp.org$'
called "ntpd -n -q -p pool.ntp.org" '^ntpd -n -q -p pool.ntp.org$'
before "then the RTC (UTC)" '^ntpd ' '^hwclock -w -u$'
check "exit 0" '[ "$RC" = 0 ]'
check "stamp holds the epoch" '[ "$(cat "$SB/storage/kindling/ntp-synced" 2>/dev/null)" = 1796150000 ]'
rm -f "$SB/storage/kindling/ntp-synced"
NTPD_RC=1 run "$SB/bin/kindling-ntp-sync"
not_called "ntpd failure: no RTC write" '^hwclock'
check "ntpd failure: exit 1" '[ "$RC" = 1 ]'
check "ntpd failure: no stamp" '[ ! -e "$SB/storage/kindling/ntp-synced" ]'
mv "$SB/storage/kindling" "$SB/storage/k.away"
run "$SB/bin/kindling-ntp-sync"
check "no kindling/ on storage: still ok, no stamp dir created" '[ "$RC" = 0 ] && [ ! -e "$SB/storage/kindling" ]'
mv "$SB/storage/k.away" "$SB/storage/kindling"

echo "ntp/run"
echo "KINDLING_NTP=0" > "$KINDLING_SETTINGS"
DEFAULT_ROUTE=1 run "$SB/bin/run"
called "ntp off stays down: sv down ." '^sv down \.$'
called "ntp off stays down: sleeps" '^sleep 600$'
not_called "ntp off stays down: no ntpd" '^ntpd'
echo "KINDLING_NTP=1" > "$KINDLING_SETTINGS"
DEFAULT_ROUTE= run "$SB/bin/run"
not_called "no route: no ntpd" '^ntpd'
called "no route: wait" '^sleep 60$'
not_called "no route: not down" '^sv'
: > "$KINDLING_SETTINGS"
rm -f "$SB/storage/kindling/ntp-synced"
DEFAULT_ROUTE=1 run "$SB/bin/run"
called "sync ok (default on): ntpd -n -q -p pool.ntp.org" '^ntpd -n -q -p pool.ntp.org$'
before "sync ok writes the RTC" '^ntpd ' '^hwclock -w -u$'
check "sync ok writes the stamp" '[ "$(cat "$SB/storage/kindling/ntp-synced" 2>/dev/null)" = 1796150000 ]'
before "sync ok: then an hour" '^hwclock -w -u$' '^sleep 3600$'
NTPD_RC=1 DEFAULT_ROUTE=1 run "$SB/bin/run"
not_called "sync failure: no RTC write" '^hwclock'
called "sync failure: retry in 2 min" '^sleep 120$'
not_called "sync failure: not an hour" '^sleep 3600$'

echo "runit stage 2"
sed -e '/^PATH=/d' -e "s#/run/#$SB/run/#g" "$OVL/etc/runit/2" > "$SB/stage2"
echo "KINDLING_TZ='JST-9'" > "$KINDLING_SETTINGS"
run "$SB/stage2"
called "stage 2 exports TZ from settings.conf" '^env - .*TZ=JST-9 .*runsvdir'
called "stage 2: env clears the environment, keeps PATH" '^env - PATH=[^ ]* '
echo "KINDLING_SSH=1" > "$KINDLING_SETTINGS"
run "$SB/stage2"
called "stage 2: TZ=UTC0 without the key" '^env - .*TZ=UTC0 .*runsvdir'
echo "KINDLING_TZ='a;reboot'" > "$KINDLING_SETTINGS"
run "$SB/stage2"
called "stage 2: TZ=UTC0 for an unsafe value" '^env - .*TZ=UTC0 .*runsvdir'
echo "KINDLING_TZ=" > "$KINDLING_SETTINGS"
run "$SB/stage2"
called "stage 2: TZ=UTC0 for an empty value" '^env - .*TZ=UTC0 .*runsvdir'

echo "runit stage 1 (# --- clock)"
{
    echo 'log() { echo "log $*" >> "'"$LOG"'"; }'
    sed -n '/^# --- clock/,/^# --- clock end/p' "$OVL/etc/runit/1"
} > "$SB/stage1-clock"
check "stage 1 has a clock block" 'grep -q hwclock "$SB/stage1-clock"'
STUB_YEAR=1970 run "$SB/stage1-clock"
called "stage 1 reads the RTC on an unset clock" '^hwclock -s -u$'
STUB_YEAR=2026 run "$SB/stage1-clock"
not_called "stage 1 leaves a set clock alone" '^hwclock'
STUB_YEAR=2024 run "$SB/stage1-clock"
called "stage 1: 2024 counts as unset" '^hwclock -s -u$'
STUB_YEAR= run "$SB/stage1-clock"
not_called "stage 1: unreadable year: no RTC read" '^hwclock'
check "stage 1 clock block: no syntax error" '! grep -qi "syntax\|unexpected" "$SB/out"'
check "stage 1 clock block comes after the storage mount" \
    '[ "$(grep -n "^# --- user storage" "$OVL/etc/runit/1" | cut -d: -f1)" -lt "$(grep -n "^# --- clock" "$OVL/etc/runit/1" | head -n 1 | cut -d: -f1)" ]'

echo "image"
check "busybox fragment: CONFIG_NTPD=y" "grep -q '^CONFIG_NTPD=y\$' '$BOARD/busybox.fragment'"
check "busybox fragment: CONFIG_TIMEOUT=y" "grep -q '^CONFIG_TIMEOUT=y\$' '$BOARD/busybox.fragment'"
check "post-build enables the ntp service" "grep -q '^SERVICES=\".* ntp[ \"]' '$BOARD/post-build.sh'"
for s in "$OVL/usr/sbin/kindling-ntp-sync" "$OVL/etc/sv/ntp/run" "$OVL/etc/runit/1" "$OVL/etc/runit/2"; do
    check "sh -n ${s#"$OVL"/}" "$TEST_SH -n '$s'"
done

echo "clock-services: $PASS passed, $FAIL failed"
[ "$FAIL" = 0 ]
