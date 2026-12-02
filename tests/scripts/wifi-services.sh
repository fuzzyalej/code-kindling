#!/bin/sh
# shellcheck shell=sh
#
# Host tests for the WiFi runit services in the rootfs overlay:
#   /etc/sv/udhcpc/run              DHCP only while wpa_state=COMPLETED
#   /etc/sv/wpa_actions/run         wpa_cli -a wrapper
#   /etc/wpa_supplicant/action.sh   CONNECTED/DISCONNECTED -> sv restart udhcpc,
#                                   kindling-usbinet apply
#   /etc/sv/wpa_supplicant/run      config on storage (rootfs fallback)
#   /etc/runit/1 (WiFi block)       persistent config: create / migrate once
# Absolute paths in the scripts are rewritten into a sandbox; wpa_cli, sv,
# udhcpc, sleep, hostname and default.script are stubs that log their calls.
#
# Usage: tests/scripts/wifi-services.sh   (TEST_SH=dash to pick the shell)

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
SB="$(mktemp -d "${TMPDIR:-/tmp}/kindling-wifi.XXXXXX")" || exit 1
trap 'rm -rf "$SB"' EXIT
LOG="$SB/calls"

mkdir -p "$SB/bin" "$SB/sys/class/net" "$SB/share/udhcpc"
stub() { # stub <name> <body...>
    printf '#!/bin/sh\necho "%s $*" >> "%s"\n%s\n' "$1" "$LOG" "$2" > "$SB/bin/$1"
    chmod +x "$SB/bin/$1"
}
stub wpa_cli 'case "$*" in *status*) [ -n "${WPA_STATE:-}" ] || exit 255; echo "ssid=x"; echo "wpa_state=$WPA_STATE";; esac'
stub sv ''
stub udhcpc ''
stub sleep ''
stub hostname 'echo kindling'
stub kindling-usbinet ''
printf '#!/bin/sh\necho "default.script $* interface=$interface" >> "%s"\n' "$LOG" > "$SB/share/udhcpc/default.script"
chmod +x "$SB/share/udhcpc/default.script"

# sandboxed copy of an overlay script
prep() {
    sed -e "s#/sys/class/net#$SB/sys/class/net#g" \
        -e "s#/usr/share/udhcpc/default.script#$SB/share/udhcpc/default.script#g" \
        -e "s#/usr/sbin/kindling-usbinet#$SB/bin/kindling-usbinet#g" \
        "$OVL/$1" > "$SB/script"
}
run() { : > "$LOG"; PATH="$SB/bin:$PATH" $TEST_SH "$SB/script" "$@" > "$SB/out" 2>&1; }
ok()   { PASS=$((PASS + 1)); echo "  ok   - $1"; }
bad()  { FAIL=$((FAIL + 1)); echo "  FAIL - $1"; sed 's/^/         /' "$LOG"; }
called()     { if grep -q "$2" "$LOG"; then ok "$1"; else bad "$1"; fi; }
not_called() { if grep -q "$2" "$LOG"; then bad "$1"; else ok "$1"; fi; }

echo "udhcpc/run"
prep etc/sv/udhcpc/run
run
called "no wlan0: sleeps" '^sleep 30$'
not_called "no wlan0: no udhcpc" '^udhcpc'

mkdir -p "$SB/sys/class/net/wlan0"
WPA_STATE= run
called "wpa_supplicant down: deconfig" '^default.script deconfig interface=wlan0$'
called "wpa_supplicant down: long sleep" '^sleep 600$'
not_called "wpa_supplicant down: no udhcpc" '^udhcpc'

for s in DISCONNECTED SCANNING ASSOCIATING 4WAY_HANDSHAKE INACTIVE; do
    WPA_STATE=$s run
    not_called "wpa_state=$s: no udhcpc" '^udhcpc'
done
called "wpa_state=INACTIVE: sleeps" '^sleep 600$'

WPA_STATE=COMPLETED run
called "wpa_state=COMPLETED: udhcpc -f on wlan0" '^udhcpc -f -i wlan0 .*-A 30 .*hostname:kindling'
not_called "wpa_state=COMPLETED: no deconfig" '^default.script'
not_called "wpa_state=COMPLETED: no sleep" '^sleep'

echo "wpa_supplicant/action.sh"
prep etc/wpa_supplicant/action.sh
for e in CONNECTED DISCONNECTED; do
    run wlan0 $e
    called "$e: restarts udhcpc" '^sv restart /etc/sv/udhcpc$'
    called "$e: re-applies Internet over USB" '^kindling-usbinet apply$'
done
run wlan0 WPS-SUCCESS
not_called "other events: nothing" '^sv'
not_called "other events: no kindling-usbinet" '^kindling-usbinet'

echo "wpa_actions/run"
prep etc/sv/wpa_actions/run
WPA_STATE= run
called "wpa_supplicant down: sleeps" '^sleep 10$'
not_called "wpa_supplicant down: no wpa_cli -a" ' -a '
WPA_STATE=SCANNING run
called "re-syncs udhcpc on start" '^sv restart /etc/sv/udhcpc$'
called "execs wpa_cli -a action.sh" '^wpa_cli .*-i wlan0 .*-a /etc/wpa_supplicant/action.sh$'

echo "wpa_supplicant/run"
stub mountpoint '[ -n "${MOUNTED:-}" ]'
stub wpa_supplicant ''
stub ip ''
stub modprobe ''
mkdir -p "$SB/etc/wpa_supplicant" "$SB/storage"
printf 'ctrl_interface=/var/run/wpa_supplicant\nupdate_config=1\n# template\n' \
    > "$SB/etc/wpa_supplicant/wpa_supplicant.conf"
prep etc/sv/wpa_supplicant/run
sed -i -e "s#/etc/wpa_supplicant#$SB/etc/wpa_supplicant#g" -e "s#/mnt/storage#$SB/storage#g" \
    -e "s#^CTRL=.*#CTRL=$SB/ctrl#" "$SB/script"
MOUNTED=1 run
called "storage mounted: -c storage conf" "^wpa_supplicant -i wlan0 -c $SB/storage/kindling/wpa_supplicant.conf "
if grep -q '# template' "$SB/storage/kindling/wpa_supplicant.conf" 2>/dev/null; then
    ok "missing storage conf: created from the template"
else bad "missing storage conf: created from the template"; fi
printf 'update_config=1\nnetwork={\n\tssid="Kept"\n}\n' > "$SB/storage/kindling/wpa_supplicant.conf"
MOUNTED=1 run
if grep -q Kept "$SB/storage/kindling/wpa_supplicant.conf"; then ok "existing storage conf kept"
else bad "existing storage conf kept"; fi
MOUNTED= run
called "storage not mounted: -c rootfs template path" "^wpa_supplicant -i wlan0 -c $SB/etc/wpa_supplicant/wpa_supplicant.conf "
if grep -q 'not mounted' "$SB/out"; then ok "storage not mounted: logged"; else bad "storage not mounted: logged"; fi

echo "runit/1: persistent WiFi config"
# Run only the WiFi block of stage 1, with is_mounted/log/mount/umount stubbed.
# The mount stub "mounts" an old image by copying $OLD_CONF into the target.
stub mount 'eval "t=\${$#}"; [ -n "${OLD_CONF:-}" ] || exit 1; mkdir -p "$t'"$SB"'/etc/wpa_supplicant"; cp "$OLD_CONF" "$t'"$SB"'/etc/wpa_supplicant/wpa_supplicant.conf"'
stub umount 'eval "t=\${$#}"; rm -rf "$t"/*'
stub sync ''
stage1() {
    {
        echo 'STORAGE='"$SB"'/storage'
        echo 'is_mounted() { [ -n "${MOUNTED:-}" ]; }'
        echo 'log() { echo "LOG $*"; }'
        sed -n '/^# --- WiFi networks (persistent/,/^# --- local hook/p' "$OVL/etc/runit/1" |
            sed -e "s#/etc/wpa_supplicant#$SB/etc/wpa_supplicant#g" -e "s#/run/kindling#$SB/run/kindling#g"
    } > "$SB/script"
    mkdir -p "$SB/run/kindling"
}
reset_storage() { rm -rf "$SB/storage"; mkdir -p "$SB/storage/kindling"; }
P1="$SB/storage/kindling/wpa_supplicant.conf"
stage1
reset_storage
MOUNTED=1 run
if grep -q '# template' "$P1" && [ -e "$SB/storage/kindling/.wpa_supplicant.migrated" ]; then
    ok "fresh: created from template + marker"; else bad "fresh: created from template + marker"; fi
not_called "fresh, no old image: no mount" '^mount'

reset_storage
printf 'update_config=1\nnetwork={\n\tssid="OldNet"\n\tpsk=0123\n}\n' > "$SB/old.conf"
: > "$SB/storage/kindling/rootfs.ext3.old"
OLD_CONF="$SB/old.conf" MOUNTED=1 run
if grep -q OldNet "$P1"; then ok "migrates networks from rootfs.ext3.old"; else bad "migrates networks from rootfs.ext3.old"; fi
called "old image mounted read-only" '^mount -o ro,loop'
called "old image unmounted" '^umount'
if grep -q 'LOG migrated WiFi networks from kindling/rootfs.ext3.old' "$SB/out"; then ok "migration logged"
else bad "migration logged"; fi

rm -f "$P1"
OLD_CONF="$SB/old.conf" MOUNTED=1 run
if grep -q '# template' "$P1" && ! grep -q OldNet "$P1"; then ok "deleted conf (reset): no re-migration"
else bad "deleted conf (reset): no re-migration"; fi

reset_storage
cp "$SB/etc/wpa_supplicant/wpa_supplicant.conf" "$SB/tmpl.bak"
cat "$SB/old.conf" > "$SB/etc/wpa_supplicant/wpa_supplicant.conf"
MOUNTED=1 run
if grep -q OldNet "$P1"; then ok "migrates networks from the rootfs conf"; else bad "migrates networks from the rootfs conf"; fi
cp "$SB/tmpl.bak" "$SB/etc/wpa_supplicant/wpa_supplicant.conf"

printf 'network={\n\tssid="Mine"\n}\n' > "$P1"
OLD_CONF="$SB/old.conf" MOUNTED=1 run
if grep -q Mine "$P1" && ! grep -q OldNet "$P1"; then ok "existing storage conf untouched"
else bad "existing storage conf untouched"; fi

reset_storage
MOUNTED= run
if [ ! -e "$P1" ] && grep -q 'LOG WARNING: .*not mounted' "$SB/out"; then ok "storage not mounted: nothing written, logged"
else bad "storage not mounted: nothing written, logged"; fi

echo "wpa_supplicant/run: driver load (stock wifim parameters)"
# wlan0 missing -> modprobe ath6kl_sdio with the stock parameters; the stub
# "loads" the driver by creating wlan0 so the wait loop ends at once.
prep etc/sv/wpa_supplicant/run
sed -i -e "s#/etc/wpa_supplicant#$SB/etc/wpa_supplicant#g" -e "s#/mnt/storage#$SB/storage#g" \
    -e "s#^CTRL=.*#CTRL=$SB/ctrl#" \
    -e "s#^BOARD_DATA=.*#BOARD_DATA=$SB/AR6003_wfo_calfile.bin#" "$SB/script"
# The modprobe stub also "boots the firmware": its banner shows up in dmesg.
stub modprobe "mkdir -p '$SB/sys/class/net/wlan0'; echo 'ath6kl: ar6003 hw 2.1.1 sdio fw 3.4' >> '$SB/dmesg'"
stub dmesg "cat '$SB/dmesg' 2>/dev/null"
stub sleep ''
: > "$SB/dmesg"
rmdir "$SB/sys/class/net/wlan0" 2>/dev/null
: > "$SB/AR6003_wfo_calfile.bin"
MOUNTED=1 run
called "loads ath6kl_sdio with the stock wifim parameters" \
    "^modprobe ath6kl_sdio recovery_enable=1 suspend_mode=1 board_data_file=$SB/AR6003_wfo_calfile.bin\$"
called "waits for the firmware banner (reads dmesg)" '^dmesg'
called "then settles 2 s before wpa_supplicant" '^sleep 2$'
if ! grep -q 'no AR6003 firmware banner' "$SB/out"; then ok "banner seen: no timeout message"
else bad "banner seen: no timeout message"; fi
# Firmware banner never appears: waits 10 x 1 s, says so, still starts.
stub modprobe "mkdir -p '$SB/sys/class/net/wlan0'"
: > "$SB/dmesg"
rmdir "$SB/sys/class/net/wlan0" 2>/dev/null
MOUNTED=1 run
if grep -q 'no AR6003 firmware banner after 10 s; starting anyway' "$SB/out"; then ok "no banner: times out, logs it"
else bad "no banner: times out, logs it"; fi
called "no banner: wpa_supplicant still started" '^wpa_supplicant -i wlan0'
stub modprobe "mkdir -p '$SB/sys/class/net/wlan0'"
rmdir "$SB/sys/class/net/wlan0" 2>/dev/null
rm -f "$SB/AR6003_wfo_calfile.bin"
MOUNTED=1 run
called "calibration file missing: still loads the driver" '^modprobe ath6kl_sdio recovery_enable=1 suspend_mode=1$'
if grep -q 'WARNING: .*AR6003_wfo_calfile.bin missing' "$SB/out"; then ok "calibration file missing: warns"
else bad "calibration file missing: warns"; fi
mkdir -p "$SB/sys/class/net/wlan0"
MOUNTED=1 run
not_called "wlan0 already there (stock wifim loaded it): no modprobe" '^modprobe'

echo "wifi-services: $PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]
