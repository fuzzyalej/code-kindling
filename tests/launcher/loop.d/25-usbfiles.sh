# loop.d/25-usbfiles.sh — USB file transfer: Settings > Network > USB usage
# (saved before `sv restart usb`; Files needs the books image; Internet over
# USB greyed out outside Network), then the Connected to computer screen
# driven by the usb service's state file ($T/usb) and the "usb" line on the
# events FIFO, with the kindling-usbfiles stub (state in $T/usbfiles).
# Starts and ends on the Settings main screen (USB usage Network again).
#
# Coordinates: ui_pick rows of 64 from y 104 (Network 136, Files 200,
# Nothing 264); a one-button message's OK (379, 698); the Connected screen's
# Stop = kl_usb_stop_rect: {269, 652, 220, 80} -> (379, 692); Home's Connect
# button takes the 64 px row above the pager: y 832..896 -> (379, 864).
SETCONF="$S/kindling/settings.conf"
PICK_NETWORK="379 136"; PICK_FILES="379 200"
USB_STOP="379 692"; USB_CONNECT="379 864"; HOME_NAV="126 990"
usb_state() { # usb_state <mode> <link> <medium>: the usb service's file + FIFO line
	printf 'mode=%s\nlink=%s\nmedium=%s\n' "$1" "$2" "$3" > "$T/usb"
	printf 'usb\n' > "$T/events"
}
cnt_of() { grep -c -- "$1" "$2"; }

cmd tap $(set_xy 0)
check "Network opens (USB usage)" wait_for 3 grep -q "settings: group Network" "$T/log"

# Files without the books image: why, nothing saved
printf 'state=folder\nreason=not enough free space\n' > "$T/docimg"
cmd tap $(set_xy 2)
cmd tap $PICK_FILES
check "Files refused when no image" wait_for 3 grep -q "settings: network: usb mode files refused" "$T/log"
check "Files refused: nothing saved" sh -c "! grep -q '^KINDLING_USB_MODE=' '$SETCONF'"
check "Files refused: no usb restart" sh -c "! grep -q 'sv|restart|.*/usb\$' '$T/stub.log'"
cmd tap $MSG_OK

# Files with the image: saved, then sv restart usb
printf 'state=mounted\nsize_mb=2536\nfree_mb=1200\n' > "$T/docimg"
cmd tap $(set_xy 2)
cmd tap $PICK_FILES
check "USB usage Files is saved" wait_for 3 grep -q '^KINDLING_USB_MODE=files$' "$SETCONF"
check "sv restart usb runs" wait_for 3 grep -q 'sv|restart|.*/usb$' "$T/stub.log"
check "USB usage Files logged" grep -q "settings: network: usb mode files" "$T/log"

# Internet over USB is greyed out: a tap changes nothing
inet=$(grep '^KINDLING_USB_INET=' "$SETCONF")
cnt=$(cnt_of '^kindling-usbinet|apply$' "$T/stub.log")
cmd tap $(set_xy 3)
check "Internet over USB disabled in Files" \
	sh -c "[ \"\$(grep '^KINDLING_USB_INET=' '$SETCONF')\" = '$inet' ] && \
		[ \$(grep -c '^kindling-usbinet|apply\$' '$T/stub.log') -eq $cnt ]"

# back to Network
cnt=$(cnt_of 'sv|restart|.*/usb$' "$T/stub.log")
cmd tap $(set_xy 2)
cmd tap $PICK_NETWORK
check "USB usage Network is saved" wait_for 3 grep -q '^KINDLING_USB_MODE=network$' "$SETCONF"
check "back to Network restarts usb" \
	wait_for 3 sh -c "[ \$(grep -c 'sv|restart|.*/usb\$' '$T/stub.log') -gt $cnt ]"
cnt=$(cnt_of "settings: main" "$T/log")
cmd tap $SET_BACK
check "Back from Network (USB usage) to the main screen" \
	wait_for 3 sh -c "[ \$(grep -c 'settings: main' '$T/log') -gt $cnt ]"

# ---- the Connected screen (from Home) ----
cmd tap $HOME_NAV
echo idle > "$T/usbfiles/state"
usb_state files host none
check "host shows Connected (attach)" wait_for 5 grep -q '^kindling-usbfiles|attach$' "$T/stub.log"
check "host shows Connected (screen)" wait_for 3 grep -q "usbfiles: connected" "$T/log"
usb_state files host attached
sleep 0.5
check "the medium showing up keeps the screen" sh -c "! grep -q 'usbfiles: detached' '$T/log'"
# eject on the computer: the service detached, the state says so
echo idle > "$T/usbfiles/state"
usb_state files host none
check "eject returns Home" wait_for 5 grep -q "usbfiles: detached" "$T/log"
check "eject: the library is rescanned" \
	wait_for 3 sh -c "sed -n '/usbfiles: detached/,\$p' '$T/log' | grep -q 'library: '"
check "eject: no detach needed (the service did it)" sh -c "! grep -q '^kindling-usbfiles|detach' '$T/stub.log'"
check "eject with cable in shows the button, no second attach" \
	wait_for 3 sh -c "grep -q 'usbfiles: connect button shown' '$T/log' && \
		[ \$(grep -c '^kindling-usbfiles|attach\$' '$T/stub.log') -eq 1 ]"

# the button connects again; Stop detaches
cmd tap $USB_CONNECT
check "Connect button attaches" \
	wait_for 5 sh -c "[ \$(grep -c '^kindling-usbfiles|attach\$' '$T/stub.log') -eq 2 ]"
cnt=$(cnt_of "usbfiles: detached" "$T/log")
# the computer holds the drive: detach refused, the screen stays
echo 1 > "$T/usbfiles/detach.rc"
cmd tap $USB_STOP
check "Stop while the computer holds the drive: refused" \
	wait_for 5 grep -q "usbfiles: detach failed (1): the computer is using the drive; eject it there" "$T/log"
cmd tap $MSG_OK # "Can't stop yet"
sleep 0.5
check "Stop refused: still on the Connected screen" \
	sh -c "[ \$(grep -c 'usbfiles: detached' '$T/log') -eq $cnt ] && grep -qx attached '$T/usbfiles/state'"
rm -f "$T/usbfiles/detach.rc"
cmd tap $USB_STOP
check "Stop detaches" wait_for 5 grep -q '^kindling-usbfiles|detach$' "$T/stub.log"
check "Stop returns Home" \
	wait_for 5 sh -c "[ \$(grep -c 'usbfiles: detached' '$T/log') -gt $cnt ]"
usb_state files none none
check "unplugged: the button goes" wait_for 3 grep -q "usbfiles: connect button hidden" "$T/log"

# a busy folder: the message, Home, nothing exported
echo 1 > "$T/usbfiles/attach.rc"
echo "busy: 812 kindling-reader" > "$T/usbfiles/attach.err"
cnt=$(cnt_of "usbfiles: connected" "$T/log")
usb_state files host none
check "busy attach is logged" wait_for 5 grep -q "usbfiles: attach failed (1): 812 kindling-reader" "$T/log"
cmd tap $MSG_OK
check "busy attach stays on Home" \
	sh -c "[ \$(grep -c 'usbfiles: connected' '$T/log') -eq $cnt ] && grep -qx idle '$T/usbfiles/state'"
rm -f "$T/usbfiles/attach.rc" "$T/usbfiles/attach.err"
usb_state files none none
sleep 0.5

# the book closes when a computer comes: re-checked after the reader returns
echo 2 > "$T/reader.sleep"
nr=$(nreads)
cnt=$(cnt_of '^kindling-usbfiles|attach$' "$T/stub.log")
cmd tap 126 289
check "a book opens (USB)" wait_for 5 sh -c "[ \$(wc -l < '$T/reader.log') -gt $nr ]"
printf 'mode=files\nlink=host\nmedium=none\n' > "$T/usb" # no FIFO line: the reader has the screen
check "after the reader returns, a host gets the drive" \
	wait_for 6 sh -c "[ \$(grep -c '^kindling-usbfiles|attach\$' '$T/stub.log') -gt $cnt ]"
rm -f "$T/reader.sleep"
nd=$(cnt_of '^kindling-usbfiles|detach$' "$T/stub.log")
cmd tap $USB_STOP
check "Stop after the book" wait_for 5 sh -c "[ \$(grep -c '^kindling-usbfiles|detach\$' '$T/stub.log') -gt $nd ]"
usb_state files none none

# manual mode (no host detection): only a button, and only on a charger
printf 'battery=80\ncharging=1\ncharger_online=1\nupdated=%s\n' "$(date +%s)" > "$T/status"
cnt=$(cnt_of '^kindling-usbfiles|attach$' "$T/stub.log")
nb=$(cnt_of "usbfiles: connect button shown" "$T/log")
usb_state files unknown none
check "charger shows only the button" \
	wait_for 3 sh -c "[ \$(grep -c 'usbfiles: connect button shown' '$T/log') -gt $nb ]"
sleep 0.5
check "charger: no attach until tapped" \
	sh -c "[ \$(grep -c '^kindling-usbfiles|attach\$' '$T/stub.log') -eq $cnt ]"
cmd tap $USB_CONNECT
check "manual Connect attaches" \
	wait_for 5 sh -c "[ \$(grep -c '^kindling-usbfiles|attach\$' '$T/stub.log') -gt $cnt ]"
nd=$(cnt_of '^kindling-usbfiles|detach$' "$T/stub.log")
cmd tap $USB_STOP
check "manual Stop detaches" wait_for 5 sh -c "[ \$(grep -c '^kindling-usbfiles|detach\$' '$T/stub.log') -gt $nd ]"
rm -f "$T/status"
usb_state network none none
check "Network mode: no button" \
	wait_for 3 sh -c "[ \$(grep -c 'usbfiles: connect button hidden' '$T/log') -ge 2 ]"
cmd tap $SET_NAV # the next fragment starts on the Settings main screen
