# loop.d/60-getbooks.sh — Get Books (stream L; sourced by test_loop.sh). Starts
# and ends on the Settings main screen. kindling-fetch is the stub
# tests/launcher/stubs/kindling-fetch; its answers live in $KL_FETCH_DIR
# ($T/fetch).

# Settings > Reading > Book languages and Sources: saved at once, presets
# written on first open; Settings never runs kindling-fetch.
: > "$T/stub.log"
cmd tap $(set_xy 2)                                   # Reading
cmd tap $(set_xy 6)                                   # Book languages
check "book languages preset saved on first open" grep -q "^KINDLING_BOOK_LANGUAGES='en,es'$" "$S/kindling/settings.conf"
cmd tap $(set_xy 1)                                   # Spanish off (rows start under the header: row 0 English)
check "Spanish off is saved" grep -q "^KINDLING_BOOK_LANGUAGES='en'$" "$S/kindling/settings.conf"
check "the language change is logged" grep -q "settings: reading: languages en$" "$T/log"
cmd tap $(set_xy 0)                                   # English off: refused
check "the last language can't be turned off" grep -q "^KINDLING_BOOK_LANGUAGES='en'$" "$S/kindling/settings.conf"
check "the refusal is logged" grep -q "settings: reading: languages: keep at least one" "$T/log"
cmd tap $MSG_OK                                       # dismiss the message
cmd tap $(set_xy 1)                                   # Spanish back on
check "Spanish back on is saved" grep -q "^KINDLING_BOOK_LANGUAGES='en,es'$" "$S/kindling/settings.conf"
cmd tap $SET_BACK
cmd tap $(set_xy 7)                                   # Sources
check "sources.txt preset written" grep -q "^arxiv *off$" "$S/kindling/sources.txt"
cmd tap $(set_xy 2)                                   # Elejandría (fk_sources[2]) off
check "Elejandría off is saved" grep -q "^elejandria *off$" "$S/kindling/sources.txt"
check "the source change is logged" grep -q "settings: reading: source elejandria off" "$T/log"
cmd tap $(set_xy 2)
check "Elejandría back on" grep -q "^elejandria *on$" "$S/kindling/sources.txt"
n=$(grep -c "settings: main" "$T/log")
cmd tap $SET_BACK; cmd tap $SET_BACK
check "back from Reading to the main screen" \
	wait_for 3 sh -c "[ \$(grep -c 'settings: main' '$T/log') -gt $n ]"
check "Settings never ran kindling-fetch" sh -c "! grep -q '^kindling-fetch' '$T/stub.log'"

# The Get Books tab (Task L4). Coordinates follow kl_gb_layout on 758 x 1024:
# the field (300, 72); row i's button centre (642, 156 + 104*i); Searching…'s
# Cancel at the list centre (379, 560). The field opens ui_text_entry
# (prefilled with the last query), driven with KEY_A/KEY_L/KEY_X/KEY_DONE.
mkdir -p "$T/sys/proc/net"
printf 'Iface\tDestination\tGateway \tFlags\tRefCnt\tUse\tMetric\tMask\t\tMTU\tWindow\tIRTT\nusb0\t00000000\t01F0A8C0\t0003\t0\t0\t0\t00000000\t0\t0\t0\n' \
	> "$T/sys/proc/net/route"
printf 'gutenberg\tEmma\tJane Austen\ten\tepub\thttps://example.org/158.epub\tA novel.\t158\n' > "$T/fetch/search.out"
printf 'wikisource\tEmma (es)\tJane Austen\tes\tepub\thttps://example.org/emma-es.epub\t\temma-es\n' >> "$T/fetch/search.out"
printf 'archive\tEmma, Volume I\tJane Austen\ten\tepub\tkf:archive:emma1\t\temma1\n' >> "$T/fetch/search.out"
printf '#done\tgutenberg\t1\n#fail\tarchive\t15\n' >> "$T/fetch/search.out"
echo "PK fake epub" > "$T/fetch/book.epub"
GB_FIELD="300 72"; GB_CANCEL="379 560"
gb_btn() { echo "642 $((156 + 104 * $1))"; }

: > "$T/stub.log"
cmd tap $GB_NAV
check "opening Get Books runs nothing" sh -c "! grep -q '^kindling-fetch' '$T/stub.log'"
check "opening Get Books checks the network" grep -q "getbooks: net ok" "$T/log"
cmd tap $GB_FIELD; cmd tap $KEY_A; cmd tap $KEY_L; cmd tap $KEY_DONE   # ui_text_entry: "al", OK
check "search runs kindling-fetch with the languages" \
	wait_for 5 grep -q "^kindling-fetch|--lang|en,es|search|$S/kindling/sources.txt|al$" "$T/stub.log"
check "results are shown" wait_for 5 grep -q "getbooks: results 3 (1 failed)" "$T/log"
cmd tap $(gb_btn 0)
check "Get downloads into Downloaded" wait_for 5 sh -c "ls '$S/documents/Downloaded/' | grep -q 'Emma.epub'"
check "get runs kindling-fetch get with title and author" \
	grep -q "^kindling-fetch|get|https://example.org/158.epub|$S/documents/Downloaded|Emma|Jane Austen$" "$T/stub.log"
check "the download is recorded" wait_for 5 grep -q "^gutenberg	158	" "$S/kindling/downloads"
check "the library is rescanned" wait_for 5 grep -q "getbooks: saved documents/Downloaded/" "$T/log"
check "the new book is in the library" \
	wait_for 5 sh -c "sed -n '/getbooks: saved .*Emma.epub/,\$p' '$T/log' | grep -q 'library: '"

# Review Focus 4: a hung search keeps the launcher usable; Cancel kills the helper
touch "$T/fetch/hang"
cmd tap $GB_FIELD; cmd tap $KEY_X; cmd tap $KEY_DONE
check "the hung search started" wait_for 3 test -s "$T/fetch/pid"
cmd tap $HOME_NAV
nr=$(nreads)
cmd tap 126 289
check "Home responds during a hung search (a book opens)" wait_for 5 sh -c "[ \$(wc -l < '$T/reader.log') -gt $nr ]"
wait_for 3 sh -c "tail -n 3 '$T/log' | grep -q 'kindling-reader exited'"
cmd tap $GB_NAV; cmd tap $GB_CANCEL
check "Cancel kills kindling-fetch" wait_for 3 sh -c "! kill -0 \$(cat '$T/fetch/pid') 2>/dev/null"
check "Cancel is logged" grep -q "getbooks: cancel" "$T/log"
rm "$T/fetch/hang" "$T/fetch/pid"

# Review Focus 1: Stop during a download leaves no .part
touch "$T/fetch/get.hang"; cmd tap $(gb_btn 1); sleep 1
check "the second download runs (a .part file)" sh -c "ls -A '$S/documents/Downloaded/' | grep -q '^\.part-'"
cmd tap $(gb_btn 1); cmd tap $DLG_OK            # "Stop this download?" -> Stop
check "Stop during a download leaves no .part" \
	wait_for 3 sh -c "! ls -A '$S/documents/Downloaded/' | grep -q '^\.part'"
check "Stop kills kindling-fetch" wait_for 3 sh -c "! kill -0 \$(cat '$T/fetch/pid') 2>/dev/null"
check "Stop is logged" grep -q "getbooks: stop wikisource emma-es" "$T/log"
rm "$T/fetch/get.hang"

# a failed download shows Failed; a tap retries
echo 13 > "$T/fetch/get.rc"
cmd tap $(gb_btn 1)
check "a failed download is logged with its code" wait_for 5 grep -q "getbooks: failed wikisource emma-es 13" "$T/log"
# the Failed row's details tell why, every time (not only the once-a-session popup)
cmd tap 200 $((156 + 104 * 1))                        # the row's text: details
check "a Failed row's details show the reason" \
	wait_for 3 grep -q "getbooks: details failed wikisource emma-es 13" "$T/log"
cmd tap 220 698                                       # Close
cmd tap 200 $((156 + 104 * 1))
check "and again on the next open" \
	wait_for 3 sh -c "[ \$(grep -c 'getbooks: details failed wikisource emma-es 13' '$T/log') -ge 2 ]"
cmd tap 220 698
rm "$T/fetch/get.rc"
cmd tap $(gb_btn 1)
check "Failed: a tap retries" wait_for 5 sh -c "[ \$(grep -c 'getbooks: saved' '$T/log') -ge 2 ]"

# leaving the tab keeps a download going
echo 2 > "$T/fetch/get.slow"
cmd tap $(gb_btn 2); cmd tap $HOME_NAV
check "the download is still running when Home shows" sh -c "[ \$(grep -c 'getbooks: saved' '$T/log') -eq 2 ]"
check "download finishes while on Home and the book appears" \
	wait_for 5 sh -c "[ \$(grep -c 'getbooks: saved' '$T/log') -ge 3 ] && ls '$S/documents/Downloaded/' | grep -q 'Emma, Volume I.epub'"
check "Home rescans for the downloaded book" \
	wait_for 3 sh -c "sed -n '/getbooks: saved .*Volume I.epub/,\$p' '$T/log' | grep -q 'library: '"
rm "$T/fetch/get.slow"

# no network: nothing is attempted
: > "$T/sys/proc/net/route"; : > "$T/stub.log"
cmd tap $GB_NAV; cmd tap $GB_FIELD; cmd tap $KEY_A; cmd tap $KEY_DONE
check "no route: nothing runs" sh -c "! grep -q '^kindling-fetch' '$T/stub.log'"
check "no route: the network state is shown" sh -c "[ \$(grep -c 'getbooks: net not-connected' '$T/log') -ge 2 ]"
cmd tap $SET_NAV
# The checks after loop.d expect Home's books as before: drop the downloads
# and rescan (a wake does).
rm -r "$S/documents/Downloaded"
printf 'wake\n' > "$T/events"
check "the downloads are gone from the library again" \
	wait_for 5 sh -c "tail -n 5 '$T/log' | grep -q 'library: 4 books'"
