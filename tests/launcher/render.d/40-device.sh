# render.d/40-device.sh — Device render fixtures/env (stream D,
# docs/plans/2026-12-01-settings.md): battery sysfs values for device-battery
# (units as the sysfs ABI documents them), a time zone and a sync stamp for
# settings-device.
B=$SYS/sys/class/power_supply/max77696-battery
mkdir -p "$B"
echo 82 > "$B/capacity"
echo Discharging > "$B/status"
echo 3921000 > "$B/voltage_now"
echo -120000 > "$B/current_now"
echo 275 > "$B/temp"
echo 42 > "$B/cycle_count"
echo 1330000 > "$B/charge_full"
echo 1420000 > "$B/charge_full_design"
mkdir -p "$S/kindling"
echo "KINDLING_TZ='CET-1CEST,M3.5.0,M10.5.0/3'" >> "$S/kindling/settings.conf"
date +%s > "$S/kindling/ntp-synced"
export TZ='CET-1CEST,M3.5.0,M10.5.0/3'
