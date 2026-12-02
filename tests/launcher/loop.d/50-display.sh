# loop.d/50-display.sh — Display, Reading and Owner checks (stream R; sourced by
# test_loop.sh). Starts and ends on the Settings main screen.

# Opening a book records it as the last book (Settings > Display > Sleep
# screen: Book cover). Leaves Settings for Home and comes back.
cmd tap 126 990
n=$(grep -c "kindling-reader exited" "$T/log")
cmd tap 126 289
check "opening a book: the reader ran" \
	wait_for 5 sh -c "[ \$(grep -c 'kindling-reader exited' '$T/log') -gt $n ]"
check "last-book recorded" grep -q "Alpha.epub" "$S/kindling/last-book"
check "last-book has the book's key" sh -c "sed -n 2p '$S/kindling/last-book' | grep -qx '[0-9a-f]\{16\}'"
n=$(grep -c "settings: main" "$T/log")
cmd tap $SET_NAV
check "back on the Settings main screen" \
	wait_for 3 sh -c "[ \$(grep -c 'settings: main' '$T/log') -gt $n ]"

# Display: the Sleep screen row cycles Graffiti -> Book cover -> Blank.
cmd tap $(set_xy 1)
check "Settings → Display opens" wait_for 3 sh -c "[ \$(grep -c 'settings: group Display' '$T/log') -ge 2 ]"
cmd tap $(set_xy 1)
check "Sleep screen: Book cover saved" \
	wait_for 3 grep -qx "KINDLING_SLEEP_SCREEN=cover" "$S/kindling/settings.conf"
cmd tap $SET_BACK
# Reading: + on the size row (kl_step_plus of row 0), then Full refresh.
cmd tap $(set_xy 2)
check "Settings → Reading opens" wait_for 3 sh -c "[ \$(grep -c 'settings: group Reading' '$T/log') -ge 2 ]"
cmd tap 706 144
check "Reading: + writes SIZE=3" wait_for 3 grep -qx "SIZE=3" "$S/kindling/reader/settings.conf"
cmd tap $(set_xy 5)
check "Reading: Full refresh 6 -> 10 pages" \
	wait_for 3 grep -qx "FULL_EVERY=10" "$S/kindling/reader/settings.conf"
check "Reading: SIZE kept by the FULL_EVERY write" grep -qx "SIZE=3" "$S/kindling/reader/settings.conf"
n=$(grep -c "settings: main" "$T/log")
cmd tap $SET_BACK
check "back from Reading" wait_for 3 sh -c "[ \$(grep -c 'settings: main' '$T/log') -gt $n ]"

# Owner: Name -> the text entry; type "Al" (one-shot shift: the keyboard's
# left key on the zxcvbnm row, half-key units 0..3 of 20), OK -> saved
# quoted (KL_VAL_TEXT).
KEY_SHIFT="55 878"
cmd tap $(set_xy 4)
check "Settings → Owner opens" wait_for 3 sh -c "[ \$(grep -c 'settings: group Owner' '$T/log') -ge 2 ]"
cmd tap $(set_xy 0)
cmd tap $KEY_SHIFT
cmd tap $KEY_A
cmd tap $KEY_L
cmd tap $KEY_DONE
check "owner name saved" wait_for 3 grep -q "^KINDLING_OWNER_NAME='Al'$" "$S/kindling/settings.conf"
check "the owner summary shows the name" sh -c "grep -q 'settings: owner: name set' '$T/log'"
n=$(grep -c "settings: main" "$T/log")
cmd tap $SET_BACK
check "back from Owner" wait_for 3 sh -c "[ \$(grep -c 'settings: main' '$T/log') -gt $n ]"
