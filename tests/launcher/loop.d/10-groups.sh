# loop.d/10-groups.sh — Settings: the main screen opens each of the six
# groups, and Back returns to it. (Phase 1; sourced by test_loop.sh.)
cmd tap $SET_NAV
check "Settings opens on the main screen" wait_for 3 grep -q "settings: main" "$T/log"
i=0
for g in Network Display Reading Device Owner System; do
	cmd tap $(set_xy $i)
	check "Settings → $g opens" wait_for 3 grep -q "settings: group $g" "$T/log"
	n=$(grep -c "settings: main" "$T/log")
	cmd tap $SET_BACK
	check "Back from $g returns to the main screen" \
		wait_for 3 sh -c "[ \$(grep -c 'settings: main' '$T/log') -gt $n ]"
	i=$((i + 1))
done
