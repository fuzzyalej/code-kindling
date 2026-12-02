# render.d/25-usbfiles.sh — USB file transfer render fixtures: the books
# image is mounted (System information's "Books image" line), the usb
# service is in Network mode. main.c renders the Connected screen, Home with
# the manual Connect button and the busy-attach message; set_network.c the
# USB usage picker, the Network group in Files mode and the refusal.
printf 'state=mounted\nsize_mb=2536\nfree_mb=1200\nimported=0\n' > "$T/docimg"
printf 'mode=network\nlink=none\nmedium=none\n' > "$T/usb"
export KINDLING_DOCIMG_STATE="$T/docimg" KINDLING_USB_STATE="$T/usb"
export KINDLING_USBFILES="$HERE/stubs/kindling-usbfiles"
