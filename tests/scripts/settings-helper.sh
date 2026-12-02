#!/bin/sh
# shellcheck shell=sh
#
# Host tests for /usr/sbin/kindling-setting NAME [DEFAULT], the only way run
# scripts read <storage>/kindling/settings.conf (Review Focus 3: owner text
# must never reach a shell). The settings file is a sandbox file given in
# KINDLING_SETTINGS.
#
# Usage: tests/scripts/settings-helper.sh   (TEST_SH=dash to pick the shell)

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
HELPER="$ROOT/board/kindle/pw2/rootfs-overlay/usr/sbin/kindling-setting"

if [ -z "${TEST_SH:-}" ]; then
    if command -v busybox >/dev/null 2>&1; then TEST_SH="busybox sh"
    elif command -v dash >/dev/null 2>&1; then TEST_SH="dash"
    else TEST_SH="sh"; fi
fi

PASS=0
FAIL=0
SB="$(mktemp -d "${TMPDIR:-/tmp}/kindling-setting.XXXXXX")" || exit 1
trap 'rm -rf "$SB"' EXIT

check() { # check <desc> <shell condition>
    if eval "$2"; then PASS=$((PASS + 1)); echo "  ok   $1"
    else FAIL=$((FAIL + 1)); echo "  FAIL $1"; fi
}
kindling_setting() { $TEST_SH "$HELPER" "$@"; }

echo "settings-helper ($TEST_SH)"
check "helper exists and is executable" '[ -x "$HELPER" ]'

export KINDLING_SETTINGS="$SB/s.conf"
printf "KINDLING_SSH=0\nKINDLING_TZ='CET-1CEST,M3.5.0,M10.5.0/3'\nKINDLING_OWNER_NAME='\$(touch %s/pwn)'\nKINDLING_X='a'\\\\''b'\n" "$SB" > "$SB/s.conf"
cat >> "$SB/s.conf" <<'CONF'
KINDLING_SSH=1
KINDLING_TZ2='<+04>-4'
KINDLING_BQ=`touch pwn2`
KINDLING_SEMI=a;b
KINDLING_EMPTY=
KINDLING_SPACE='a b'
export KINDLING_EXP=7
KINDLING_CR=5
CONF
printf 'KINDLING_CRLF=6\r\n' >> "$SB/s.conf"

check "word value" '[ "$(kindling_setting KINDLING_SSH 1)" = 0 ]'
check "quoted TZ" '[ "$(kindling_setting KINDLING_TZ UTC0)" = "CET-1CEST,M3.5.0,M10.5.0/3" ]'
check "quoted TZ with <>" '[ "$(kindling_setting KINDLING_TZ2 UTC0)" = "<+04>-4" ]'
check "command substitution never runs" \
    '[ "$(kindling_setting KINDLING_OWNER_NAME x)" = x ] && [ ! -e "$SB/pwn" ]'
check "backquotes never run" '[ "$(cd "$SB" && kindling_setting KINDLING_BQ x)" = x ] && [ ! -e "$SB/pwn2" ]'
check "missing -> default" '[ "$(kindling_setting KINDLING_MISSING dflt)" = dflt ]'
check "missing, no default -> empty" '[ -z "$(kindling_setting KINDLING_MISSING)" ]'
check "' in value -> default (not in the safe set)" '[ "$(kindling_setting KINDLING_X d)" = d ]'
check "; in value -> default" '[ "$(kindling_setting KINDLING_SEMI d)" = d ]'
check "space in value -> default" '[ "$(kindling_setting KINDLING_SPACE d)" = d ]'
check "empty value is a value" '[ -z "$(kindling_setting KINDLING_EMPTY d)" ]'
check "first assignment wins" '[ "$(kindling_setting KINDLING_SSH 9)" = 0 ]'
check "export prefix" '[ "$(kindling_setting KINDLING_EXP 1)" = 7 ]'
check "CRLF line" '[ "$(kindling_setting KINDLING_CRLF 1)" = 6 ]'
check "a bad name -> default" '[ "$(kindling_setting "KINDLING_SSH|x" d)" = d ] && [ "$(kindling_setting ".*" d)" = d ]'
check "a name prefix does not match" '[ "$(kindling_setting KINDLING_SS d)" = d ]'
check "always exit 0" 'kindling_setting KINDLING_MISSING >/dev/null && kindling_setting >/dev/null'
KINDLING_SETTINGS=$SB/none
check "no file -> default" '[ "$(kindling_setting KINDLING_SSH 1)" = 1 ]'
unset KINDLING_SETTINGS

echo "settings-helper: $PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]
