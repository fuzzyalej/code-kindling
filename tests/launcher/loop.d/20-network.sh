# loop.d/20-network.sh — Settings > Network (stream N): SSH, Internet over
# USB and Airplane mode are saved to settings.conf before they are applied.
# Starts and ends on the Settings main screen. Network rows: 0 WiFi, 1 SSH,
# 2 USB usage (loop.d/25-usbfiles.sh), 3 Internet over USB, 4 host command
# (text), 5 Airplane mode.
# (Counters are "cnt": test_loop.sh's wait_for uses a global "n".)
SETCONF="$S/kindling/settings.conf"
cmd tap $SET_NAV
cmd tap $(set_xy 0)
check "Network opens" wait_for 3 grep -q "settings: group Network" "$T/log"

# SSH: on (stub sv says run) -> confirm -> off, saved, then sv down
cmd tap $(set_xy 1)
cmd tap $DLG_OK
check "SSH off is saved" wait_for 3 grep -q '^KINDLING_SSH=0$' "$SETCONF"
check "SSH off stops dropbear" wait_for 3 grep -q 'sv|down|.*dropbear' "$T/stub.log"
check "SSH off logged" grep -q "settings: network: ssh off" "$T/log"
cmd tap $(set_xy 1)
check "SSH on is saved" wait_for 3 grep -q '^KINDLING_SSH=1$' "$SETCONF"
check "SSH on starts dropbear" wait_for 3 grep -q 'sv|up|.*dropbear' "$T/stub.log"

# Internet over USB: saved, then kindling-usbinet apply (it reads the setting)
cmd tap $(set_xy 3)
check "USB internet on is saved" wait_for 3 grep -q '^KINDLING_USB_INET=1$' "$SETCONF"
check "USB internet on runs kindling-usbinet apply" wait_for 3 grep -q '^kindling-usbinet|apply$' "$T/stub.log"
check "USB internet on logged" grep -q "settings: network: usb internet on" "$T/log"
cnt=$(grep -c '^kindling-usbinet|apply$' "$T/stub.log")
cmd tap $(set_xy 3)
check "USB internet off is saved" wait_for 3 grep -q '^KINDLING_USB_INET=0$' "$SETCONF"
check "USB internet off applies again" \
	wait_for 3 sh -c "[ \$(grep -c '^kindling-usbinet|apply\$' '$T/stub.log') -gt $cnt ]"
cnt=$(grep -c "settings: network" "$T/log")
cmd tap $(set_xy 4)
check "the host command text is not a button" \
	sh -c "[ \$(grep -c 'settings: network' '$T/log') -eq $cnt ]"

# Airplane mode: saved, then kindling-airplane on|off
cmd tap $(set_xy 5)
check "Airplane on is saved" wait_for 3 grep -q '^KINDLING_AIRPLANE=1$' "$SETCONF"
check "Airplane on runs kindling-airplane on" wait_for 3 grep -q '^kindling-airplane|on$' "$T/stub.log"
check "Airplane on logged" grep -q "settings: network: airplane on" "$T/log"
cnt=$(grep -c "settings: network: wifi" "$T/log")
cmd tap $(set_xy 0)
check "Airplane on: the WiFi row does nothing" \
	sh -c "[ \$(grep -c 'settings: network: wifi' '$T/log') -eq $cnt ]"
cmd tap $(set_xy 5)
check "Airplane off is saved" wait_for 3 grep -q '^KINDLING_AIRPLANE=0$' "$SETCONF"
check "Airplane off runs kindling-airplane off" wait_for 3 grep -q '^kindling-airplane|off$' "$T/stub.log"

cnt=$(grep -c "settings: main" "$T/log")
cmd tap $SET_BACK
check "Back from Network to the main screen" \
	wait_for 3 sh -c "[ \$(grep -c 'settings: main' '$T/log') -gt $cnt ]"
