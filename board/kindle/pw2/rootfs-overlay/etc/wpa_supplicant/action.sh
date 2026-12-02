#!/bin/sh
# wpa_cli action script (run by the wpa_actions service: wpa_cli -a).
# $1 = interface, $2 = CONNECTED | DISCONNECTED.
# Restart udhcpc on either event: its run script starts DHCP only when
# wpa_state=COMPLETED and otherwise sleeps (see /etc/sv/udhcpc/run). Then
# re-apply Internet over USB (kindling-usbinet: the usb0 default route only
# while wlan0 has no address; the usbnet service re-checks every 30 s, which
# covers the DHCP lease arriving after CONNECTED).
case "$2" in
CONNECTED|DISCONNECTED)
	echo "wpa_actions: $1 $2, restarting udhcpc"
	sv restart /etc/sv/udhcpc >/dev/null 2>&1
	/usr/sbin/kindling-usbinet apply >/dev/null 2>&1
	;;
esac
exit 0
