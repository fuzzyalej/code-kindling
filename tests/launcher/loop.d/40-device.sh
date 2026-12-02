# loop.d/40-device.sh — Settings > Device (stream D,
# docs/plans/2026-12-01-settings.md): time zone picker (paged with ▶),
# Network time off, Sync now. Starts and ends on the Settings main screen.
# Device rows: 0 Battery, 1 Time zone, 2 Network time, 3 Sync now, 4 Sleep after.
cmd tap $(set_xy 3)
check "Device opens" wait_for 3 grep -q "settings: group Device" "$T/log"

# Time zone: the picker opens on page 1 (UTC); ▶ (pager), then row 0 of page 2.
cmd tap $(set_xy 1)
check "Time zone opens the picker" wait_for 3 grep -q "settings: device: time zone" "$T/log"
cmd tap 672 992
cmd tap 379 136
check "TZ saved" wait_for 3 grep -q "^KINDLING_TZ='" "$S/kindling/settings.conf"
check "TZ change logged" wait_for 3 grep -q "settings: device: tz [A-Z<]" "$T/log"
tz=$(sed -n "s/^KINDLING_TZ='\(.*\)'\$/\1/p" "$S/kindling/settings.conf")
check "the logged rule is the saved one" grep -qF "settings: device: tz $tz" "$T/log"
check "a page-2 zone, not UTC" test -n "$tz" -a "$tz" != UTC0

# Network time: on by default; a tap persists 0, then stops the service.
cmd tap $(set_xy 2)
check "Network time off saved" wait_for 3 grep -q "^KINDLING_NTP=0\$" "$S/kindling/settings.conf"
check "Network time off: sv down ntp" wait_for 3 grep -q "^sv|down|.*/ntp\$" "$T/stub.log"
check "Network time off logged" wait_for 3 grep -q "settings: device: network time off" "$T/log"

# Sync now: the stub kindling-ntp-sync exits 0; the message is tapped away
# (below the last row, so nothing else is hit if it already timed out).
cmd tap $(set_xy 3)
check "Sync now: sync ok" wait_for 5 grep -q "settings: device: sync ok" "$T/log"
check "Sync now ran kindling-ntp-sync" grep -q "^kindling-ntp-sync" "$T/stub.log"
cmd tap 379 930
n=$(grep -c "settings: main" "$T/log")
cmd tap $SET_BACK
check "Back from Device returns to the main screen" \
	wait_for 3 sh -c "[ \$(grep -c 'settings: main' '$T/log') -gt $n ]"
