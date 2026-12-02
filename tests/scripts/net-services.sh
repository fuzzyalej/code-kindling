#!/bin/sh
# shellcheck shell=sh
#
# Host tests for the Network settings in the rootfs overlay (Settings >
# Network, docs/plans/2026-12-01-settings.md, stream N):
#   /etc/sv/dropbear/run              KINDLING_SSH=0 keeps dropbear down
#   /etc/sv/{wpa_supplicant,wpa_actions,udhcpc}/run
#                                     KINDLING_AIRPLANE=1 keeps them down
#   /usr/sbin/kindling-airplane on|off
#   /usr/sbin/kindling-usbinet apply  default route + DNS over usb0 (WiFi wins)
#   /etc/sv/usb/run (network mode)    runs kindling-usbinet apply every pass;
#                                     g_ether gets the device name as iProduct
#   /usr/sbin/kindling-devname        device name (Settings > Device): the
#                                     cases in tests/devname-cases.txt
#   /etc/runit/1 (# --- hostname)     hostname from the device name
# The settings file is a sandbox file (KINDLING_SETTINGS) read through the
# real /usr/sbin/kindling-setting; every other command is a stub that logs
# its call to $LOG. Absolute paths in the scripts are rewritten into the
# sandbox.
#
# Usage: tests/scripts/net-services.sh   (TEST_SH=dash to pick the shell)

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
SB="$(mktemp -d "${TMPDIR:-/tmp}/kindling-net.XXXXXX")" || exit 1
trap 'rm -rf "$SB"' EXIT
LOG="$SB/calls"
export KINDLING_SETTINGS="$SB/settings.conf"
# the usb service's state file and events FIFO stay in the sandbox
export KINDLING_USB_STATE="$SB/usb-state" KINDLING_EVENTS="$SB/events"

mkdir -p "$SB/bin" "$SB/sys/class/net" "$SB/storage/kindling" "$SB/etc/dropbear" "$SB/varrun"
stub() { # stub <name> [body]
    printf '#!/bin/sh\necho "%s $*" >> "%s"\n%s\n' "$1" "$LOG" "${2:-}" > "$SB/bin/$1"
    chmod +x "$SB/bin/$1"
}
# the real settings reader, run with the shell under test
printf '#!/bin/sh\nexec %s "%s" "$@"\n' "$TEST_SH" "$OVL/usr/sbin/kindling-setting" > "$SB/bin/kindling-setting"
chmod +x "$SB/bin/kindling-setting"
for s in sv sleep dropbear dropbearkey kindling-firewall sync modprobe insmod rmmod ifconfig ip \
    wpa_supplicant udhcpc mountpoint dmesg hostname; do stub $s; done
stub wpa_cli 'case "$*" in *status*) echo "wpa_state=COMPLETED";; esac'

# sandboxed copy of an overlay script
prep() {
    sed -e "s#/usr/sbin/kindling-setting#$SB/bin/kindling-setting#g" \
        -e "s#/sys/class/net#$SB/sys/class/net#g" \
        -e "s#/etc/dropbear#$SB/etc/dropbear#g" -e "s#/var/run/dropbear#$SB/varrun/dropbear#g" \
        -e "s#/mnt/storage#$SB/storage#g" \
        -e "s#/usr/sbin/kindling-usbinet#$SB/bin/kindling-usbinet#g" \
        -e "s#/usr/sbin/kindling-devname#$SB/bin/kindling-devname#g" \
        "$OVL/$1" > "$SB/script"
}
run() { : > "$LOG"; PATH="$SB/bin:$PATH" $TEST_SH "$SB/script" "$@" > "$SB/out" 2>&1; }
ok()   { PASS=$((PASS + 1)); echo "  ok   - $1"; }
bad()  { FAIL=$((FAIL + 1)); echo "  FAIL - $1"; sed 's/^/         /' "$LOG"; }
called()     { if grep -q "$2" "$LOG"; then ok "$1"; else bad "$1"; fi; }
not_called() { if grep -q "$2" "$LOG"; then bad "$1"; else ok "$1"; fi; }
in_order() { # in_order <desc> <pattern>... : each pattern matches a later line than the previous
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

echo "dropbear/run"
export KINDLING_AUTH_KEYS="$SB/authorized_keys" KINDLING_SSH_MODEFILE="$SB/varrun/ssh-mode"
prep etc/sv/dropbear/run
settings KINDLING_SSH=0
run
in_order "SSH off: sv down . and no dropbear" '^sv down \.$' '^sleep 600$'
not_called "SSH off: dropbear not started" '^dropbear '
not_called "SSH off: kindling-firewall not called" '^kindling-firewall'
not_called "SSH off: no host keys made" '^dropbearkey'
rm -f "$KINDLING_SETTINGS"
run
called "SSH default on: dropbear -F -E -R" '^dropbear -F -E -R '
not_called "SSH default on: no sv down" '^sv down'
settings KINDLING_SSH=1
run
called "SSH on: dropbear started" '^dropbear -F -E -R '
settings "KINDLING_SSH='\$(touch $SB/pwn)'"
run
called "SSH garbage value: default (on)" '^dropbear -F -E -R '
if [ ! -e "$SB/pwn" ]; then ok "SSH garbage value: never executed"; else bad "SSH garbage value: never executed"; fi

echo "airplane mode: WiFi run scripts"
mkdir -p "$SB/sys/class/net/wlan0"
for svc in wpa_supplicant wpa_actions udhcpc; do
    prep etc/sv/$svc/run
    settings KINDLING_AIRPLANE=1
    run
    in_order "airplane: $svc: sv down . then sleep" '^sv down \.$' '^sleep 600$'
    not_called "airplane: $svc: no modprobe" '^modprobe'
    not_called "airplane: $svc: no wpa_supplicant" '^wpa_supplicant'
    not_called "airplane: $svc: no udhcpc" '^udhcpc'
    not_called "airplane: $svc: no wpa_cli -a" '^wpa_cli .* -a '
    settings KINDLING_AIRPLANE=0
    run
    not_called "airplane off: $svc: no sv down" '^sv down'
    case $svc in
    wpa_supplicant) called "airplane off: wpa_supplicant runs" '^wpa_supplicant -i wlan0' ;;
    wpa_actions) called "airplane off: wpa_actions runs wpa_cli -a" '^wpa_cli .* -a ' ;;
    udhcpc) called "airplane off: udhcpc runs" '^udhcpc -f' ;;
    esac
done
prep etc/sv/wpa_supplicant/run
rm -f "$KINDLING_SETTINGS"
run
called "airplane default off: wpa_supplicant runs" '^wpa_supplicant -i wlan0'

echo "kindling-airplane"
prep usr/sbin/kindling-airplane
run on
in_order "on: services down, wlan0 down, driver unloaded (in order)" \
    '^sv down /etc/sv/udhcpc$' '^sv down /etc/sv/wpa_actions$' '^sv down /etc/sv/wpa_supplicant$' \
    '^ifconfig wlan0 down$' '^rmmod ath6kl_sdio$'
run off
in_order "off: wpa_supplicant, wpa_actions, udhcpc up (in order)" \
    '^sv up /etc/sv/wpa_supplicant$' '^sv up /etc/sv/wpa_actions$' '^sv up /etc/sv/udhcpc$'
not_called "off: no rmmod" '^rmmod'
run bogus
if [ "$(grep -c . "$LOG")" -eq 0 ] && grep -q usage "$SB/out"; then ok "bad argument: usage, nothing done"
else bad "bad argument: usage, nothing done"; fi

echo "kindling-usbinet apply"
# ifconfig stub: usb0 has an address when /sys/class/net/usb0 exists, wlan0
# when $WLAN_ADDR is set; route -n lists our default route when $HAVE_ROUTE.
stub ifconfig 'case "$1" in
usb0) [ -d "'"$SB"'/sys/class/net/usb0" ] && printf "usb0 Link encap:Ethernet\n inet addr:192.168.15.244  Bcast:192.168.15.255\n" ;;
wlan0) [ -n "${WLAN_ADDR:-}" ] && printf "wlan0 Link encap:Ethernet\n inet addr:%s  Bcast:x\n" "$WLAN_ADDR" ;;
esac
exit 0'
stub route '[ "$1" = -n ] && [ -n "${HAVE_ROUTE:-}" ] && printf "0.0.0.0         192.168.15.201  0.0.0.0         UG    0      0        0 usb0\n"; exit 0'
export KINDLING_RESOLV="$SB/resolv.conf"
OURS='# kindling-usbinet
nameserver 192.168.15.201
nameserver 1.1.1.1'
resolv_is() { [ "$(cat "$KINDLING_RESOLV" 2>/dev/null)" = "$1" ]; }
check() { if eval "$2"; then ok "$1"; else bad "$1"; fi; }
prep usr/sbin/kindling-usbinet
mkdir -p "$SB/sys/class/net/usb0"

settings KINDLING_USB_INET=1
rm -f "$KINDLING_RESOLV"
run apply
called "usbinet on, no WiFi: route + DNS" '^route add default gw 192.168.15.201 dev usb0$'
check "usbinet on, no WiFi: resolv.conf is ours" 'resolv_is "$OURS"'
HAVE_ROUTE=1 run apply
not_called "usbinet on, route already there: not added twice" '^route add'
check "usbinet on, again: resolv.conf still ours" 'resolv_is "$OURS"'

echo "nameserver 10.0.0.1" > "$KINDLING_RESOLV"
WLAN_ADDR=10.0.0.23 HAVE_ROUTE=1 run apply
called "usbinet on, WiFi has an address: WiFi wins" '^route del default gw 192.168.15.201 dev usb0$'
not_called "usbinet on, WiFi has an address: no route add" '^route add'
check "usbinet on, WiFi has an address: udhcpc's DNS unchanged" 'resolv_is "nameserver 10.0.0.1"'

printf '%s\n' "$OURS" > "$KINDLING_RESOLV"
WLAN_ADDR=10.0.0.23 run apply
check "usbinet on, WiFi came up: our DNS removed" '[ ! -e "$KINDLING_RESOLV" ]'

settings KINDLING_USB_INET=0
printf '%s\n' "$OURS" > "$KINDLING_RESOLV"
HAVE_ROUTE=1 run apply
called "usbinet off: route removed" '^route del default gw 192.168.15.201 dev usb0$'
check "usbinet off: our DNS removed" '[ ! -e "$KINDLING_RESOLV" ]'
echo "nameserver 10.0.0.1" > "$KINDLING_RESOLV"
run apply
check "usbinet off: foreign DNS kept" 'resolv_is "nameserver 10.0.0.1"'
rm -f "$KINDLING_SETTINGS"
run apply
not_called "usbinet default off: no route add" '^route add'

settings KINDLING_USB_INET=1
rm -f "$KINDLING_RESOLV"
rmdir "$SB/sys/class/net/usb0"
run apply
not_called "usbinet on, usb0 missing: no route add" '^route add'
check "usbinet on, usb0 missing: no DNS written" '[ ! -e "$KINDLING_RESOLV" ]'
echo "kindling-usbinet: USB usage other than network"
mkdir -p "$SB/sys/class/net/usb0"
for m in files none; do
    settings KINDLING_USB_INET=1 KINDLING_USB_MODE=$m
    rm -f "$KINDLING_RESOLV"
    HAVE_ROUTE=1 run apply
    not_called "usbinet off outside network ($m): no route add" '^route add'
    called "usbinet off outside network ($m): route removed" '^route del default gw 192.168.15.201 dev usb0$'
    check "usbinet off outside network ($m): no DNS written" '[ ! -e "$KINDLING_RESOLV" ]'
done
settings KINDLING_USB_INET=1 KINDLING_USB_MODE=network
run apply
called "usbinet on, USB usage network: route + DNS" '^route add default gw 192.168.15.201 dev usb0$'
rmdir "$SB/sys/class/net/usb0"
settings KINDLING_USB_INET=1 KINDLING_USB_MODE=files
run apply
not_called "usbinet, Files mode, usb0 missing: nothing names usb0" 'usb0'
settings KINDLING_USB_INET=1
run bogus
check "bad argument: usage" 'grep -q usage "$SB/out"'

echo "usb/run (network mode)"
# usb0 is there; the sleep stub ends the loop by removing it.
stub kindling-usbinet
stub grep 'exit 0'
stub sleep 'rmdir "'"$SB"'/sys/class/net/usb0" 2>/dev/null; exit 0'
mkdir -p "$SB/sys/class/net/usb0"
prep etc/sv/usb/run
run
called "usb network: kindling-usbinet apply on each pass" '^kindling-usbinet apply$'
rm -f "$SB/bin/grep"

echo "kindling-devname"
# the real helper, run with the shell under test, its paths in the sandbox
mkdir -p "$SB/etc"
sed -e "s#/usr/sbin/kindling-setting#$SB/bin/kindling-setting#g" -e "s#/etc/hostname#$SB/etc/hostname#g" \
    "$OVL/usr/sbin/kindling-devname" > "$SB/devname"
printf '#!/bin/sh\nexec %s "%s" "$@"\n' "$TEST_SH" "$SB/devname" > "$SB/bin/kindling-devname"
chmod +x "$SB/bin/kindling-devname"
devname() { "$SB/bin/kindling-devname" "$@"; }
TAB=$(printf '\t')
n=0
while IFS= read -r line; do
    case $line in '#'* | '') continue ;; esac
    in=${line%%"$TAB"*} want=${line#*"$TAB"}
    got=$(devname -s "$in")
    n=$((n + 1))
    if [ "$got" = "$want" ]; then PASS=$((PASS + 1))
    else bad "devname -s '$in': got '$got', expected '$want'"; fi
done < "$ROOT/tests/devname-cases.txt"
check "devname: all $n shared cases ran" '[ "$n" -ge 20 ]'
rm -f "$SB/etc/hostname"
settings KINDLING_SSH=1
check "devname: no setting, no /etc/hostname -> kindling" '[ "$(devname)" = kindling ]'
echo "Kindling_Image" > "$SB/etc/hostname"
check "devname: no setting -> /etc/hostname, sanitised" '[ "$(devname)" = kindling-image ]'
settings KINDLING_DEVICE_NAME=
check "devname: empty setting -> /etc/hostname" '[ "$(devname)" = kindling-image ]'
settings KINDLING_DEVICE_NAME=sams-kindle
check "devname: the setting wins" '[ "$(devname)" = sams-kindle ]'
settings KINDLING_DEVICE_NAME=Hand_Edited.PW2
check "devname: a hand-edited setting is sanitised" '[ "$(devname)" = hand-editedpw2 ]'
settings "KINDLING_DEVICE_NAME='My Kindle'" "KINDLING_X='\$(touch $SB/pwn)'"
check "devname: a value kindling-setting refuses -> /etc/hostname" \
    '[ "$(devname)" = kindling-image ] && [ ! -e "$SB/pwn" ]'

echo "usb/run (network mode): g_ether names"
settings KINDLING_DEVICE_NAME=sams-kindle
rm -rf "$SB/sys/class/net/usb0"
# g_ether not loaded; modprobe "creates" usb0 and logs one line per argument
stub grep 'exit 1'
printf '#!/bin/sh\nfor a; do echo "modprobe-arg $a"; done >> "%s"\nmkdir -p "%s"\n' \
    "$LOG" "$SB/sys/class/net/usb0" > "$SB/bin/modprobe"
chmod +x "$SB/bin/modprobe"
stub sleep 'rmdir "'"$SB"'/sys/class/net/usb0" 2>/dev/null; exit 0'
prep etc/sv/usb/run
run
called "usb network: g_ether loaded" '^modprobe-arg g_ether$'
called "usb network: iManufacturer is one argument" '^modprobe-arg iManufacturer=Code Kindling$'
called "usb network: iProduct is the device name" '^modprobe-arg iProduct=sams-kindle$'
called "usb network: host MAC unchanged" '^modprobe-arg host_addr=02:4b:49:4e:44:48$'
called "usb network: device MAC unchanged" '^modprobe-arg dev_addr=02:4b:49:4e:44:4c$'
# modprobe fails: insmod gets the value quoted for the kernel
printf '#!/bin/sh\nexit 1\n' > "$SB/bin/modprobe"
stub find 'echo /lib/modules/x/g_ether.ko'
printf '#!/bin/sh\nfor a; do echo "insmod-arg $a"; done >> "%s"\nmkdir -p "%s"\n' \
    "$LOG" "$SB/sys/class/net/usb0" > "$SB/bin/insmod"
run
called "usb network: insmod fallback quotes iManufacturer" '^insmod-arg iManufacturer="Code Kindling"$'
called "usb network: insmod fallback iProduct" '^insmod-arg iProduct=sams-kindle$'
rm -f "$SB/bin/grep" "$SB/bin/find"
stub modprobe
stub insmod

echo "runit stage 1 (# --- hostname)"
{
    echo 'log() { echo "log $*" >> "'"$LOG"'"; }'
    sed -n '/^# --- hostname/,/^# --- hostname end/p' "$OVL/etc/runit/1"
} | sed -e "s#/usr/sbin/kindling-devname#$SB/bin/kindling-devname#g" > "$SB/stage1-hostname"
check "stage 1 has a hostname block" 'grep -q kindling-devname "$SB/stage1-hostname"'
settings KINDLING_DEVICE_NAME=sams-kindle
: > "$LOG"; PATH="$SB/bin:$PATH" $TEST_SH "$SB/stage1-hostname" > "$SB/out" 2>&1
called "stage 1 sets the hostname from the setting" '^hostname sams-kindle$'
called "stage 1 logs the hostname" '^log hostname sams-kindle$'
rm -f "$KINDLING_SETTINGS"
: > "$LOG"; PATH="$SB/bin:$PATH" $TEST_SH "$SB/stage1-hostname" > "$SB/out" 2>&1
called "stage 1: no setting -> /etc/hostname" '^hostname kindling-image$'
check "stage 1 hostname block comes after the storage mount" \
    '[ "$(grep -n "^# --- user storage" "$OVL/etc/runit/1" | cut -d: -f1)" -lt "$(grep -n "^# --- hostname" "$OVL/etc/runit/1" | head -n 1 | cut -d: -f1)" ]'
check "stage 1 still sets /etc/hostname before storage" 'grep -q "^hostname -F /etc/hostname" "$OVL/etc/runit/1"'
for f in usr/sbin/kindling-devname etc/runit/1 etc/sv/usb/run etc/sv/usb/finish usr/sbin/kindling-usbinet; do
    check "sh -n $f" "$TEST_SH -n '$OVL/$f'"
done
check "kindling-devname is executable" '[ -x "$OVL/usr/sbin/kindling-devname" ]'

echo "net-services: $PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]
