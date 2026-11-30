#!/bin/sh
# wpa_cli action script (run by the wpa_actions service: wpa_cli -a).
# $1 = interface, $2 = CONNECTED | DISCONNECTED.
# Restart udhcpc on either event: its run script starts DHCP only when
# wpa_state=COMPLETED and otherwise sleeps (see /etc/sv/udhcpc/run).
case "$2" in
CONNECTED|DISCONNECTED)
	echo "wpa_actions: $1 $2, restarting udhcpc"
	sv restart /etc/sv/udhcpc >/dev/null 2>&1
	;;
esac
exit 0
