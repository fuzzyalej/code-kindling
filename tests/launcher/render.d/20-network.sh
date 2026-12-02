# render.d/20-network.sh — Settings > Network render fixtures (stream N):
# "usb0" is the loopback interface, so the Internet over USB row shows an
# address, and the ping stub makes the host answer.
export KINDLING_USB_IFACE=lo KINDLING_PING="$HERE/stubs/ping"
