# render.d/60-getbooks.sh — Get Books render fixtures (stream L; sourced by
# render.sh). The shots build their state from built-in result lines in
# getbooks.c (getbooks_render_shots): one of them is On shelf through an
# in-memory record of documents/Pride and Prejudice.epub, and "Alice in
# Wonderland" matches the library's Alice (cover index metadata) for "you have
# another edition". Nothing runs kindling-fetch in render mode; a default
# route keeps any network check on "ok".
printf 'Iface\tDestination\tGateway \tFlags\tRefCnt\tUse\tMetric\tMask\t\tMTU\tWindow\tIRTT\nwlan0\t00000000\t0101A8C0\t0003\t0\t0\t0\t00000000\t0\t0\t0\n' \
	> "$SYS/proc/net/route"
