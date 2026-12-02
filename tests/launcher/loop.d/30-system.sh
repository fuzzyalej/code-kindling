# loop.d/30-system.sh — Settings > System (stream S); sourced by test_loop.sh,
# starts and ends on the Settings main screen.
#
# ui_pick rows are 64 px from y 104: row i centre = (379, 136 + 64*i). The
# text view's Back is the group screens' Back (SET_BACK). The confirm button
# of a two-button dialog is DLG_OK (538, 698).
SYS_ROW=5
PICK0="379 136"; PICK1="379 200"

# Run a script: one that exits 4, then one that hangs with a child; a tap on
# the "Running…" screen stops it and its whole process group.
mkdir -p "$S/kindling/scripts"
printf 'echo hello-from-script\nexit 4\n' > "$S/kindling/scripts/hello.sh"
printf 'sleep 300 &\necho $! > %s/slow.child\nsleep 300\n' "$T" > "$S/kindling/scripts/slow.sh"
cmd tap $(set_xy $SYS_ROW)
check "System opens" wait_for 3 grep -q "settings: group System" "$T/log"
cmd tap $(set_xy 1)
cmd tap $PICK0
cmd tap $DLG_OK
check "script ran" wait_for 5 grep -q "settings: system: script hello.sh exit 4" "$T/log"
check "its output is shown" wait_for 3 grep -q "textview: hello.sh page 1/1" "$T/log"
cmd tap $SET_BACK
cmd tap $(set_xy 1)
cmd tap $PICK1
cmd tap $DLG_OK
wait_for 3 test -s "$T/slow.child"
sleep 1
cmd tap 379 500
check "stopping a script kills its child" \
	wait_for 3 sh -c "! kill -0 \$(cat $T/slow.child) 2>/dev/null"
check "the stop is logged" wait_for 3 grep -q "settings: system: script slow.sh stopped" "$T/log"
cmd tap $SET_BACK

# Logs: the boot log opens on its newest (last) page; Credits on page 1.
i=1
while [ $i -le 200 ]; do echo "boot line $i"; i=$((i + 1)); done > "$T/boot.log"
cmd tap $(set_xy 2)
cmd tap $PICK0
check "logs open at the newest page" \
	wait_for 3 grep -Eq 'textview: Boot log page ([0-9]+)/\1$' "$T/log"
check "the boot log has more than one page" \
	sh -c "! grep -q 'textview: Boot log page 1/1\$' '$T/log'"
cmd tap $SET_BACK
cmd tap $(set_xy 2)
cmd tap 379 264  # ui_pick row 2: System log
check "System log runs logread" wait_for 3 grep -q '^logread|' "$T/stub.log"
check "System log is shown" wait_for 3 grep -q 'textview: System log page ' "$T/log"
cmd tap $SET_BACK
cmd tap $(set_xy 4)
check "Credits open on page 1" wait_for 3 grep -q 'textview: Credits page 1/' "$T/log"
cmd tap $SET_BACK
n=$(grep -c "settings: main" "$T/log")
cmd tap $SET_BACK
check "Back from System returns to the main screen" \
	wait_for 3 sh -c "[ \$(grep -c 'settings: main' '$T/log') -gt $n ]"
