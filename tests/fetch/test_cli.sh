#!/bin/sh
# kindling-fetch CLI tests on the NET=file build: sh test_cli.sh <kindling-fetch>
#
# Never the network: answers come from $KINDLING_FETCH_URLMAP (net_file.c),
# books are made by fixtures/books/mkbooks.py. The search/browse/resolve/mirror
# cases need the real adapters (streams A and B): they learn the URLs an
# adapter asks for from $KINDLING_FETCH_LOG, map them to the saved answers in
# fixtures/ by host, and run again. While an adapter is still a placeholder
# (it asks nothing) the case prints "skip (adapter placeholder)".
set -u

BIN=$1
case $BIN in /*) ;; *) BIN=$(pwd)/$BIN ;; esac
HERE=$(cd "$(dirname "$0")" && pwd)
FIX=$HERE/fixtures
T=$(mktemp -d /tmp/fk-cli-XXXXXX)
trap 'chmod -R u+w "$T" 2>/dev/null; rm -rf "$T"' EXIT
FAILS=0
N=0

echo "test_cli:"
ok()   { printf '  %-48s ok\n' "$1"; }
bad()  { printf '  %-48s FAIL %s\n' "$1" "$2"; FAILS=$((FAILS + 1)); }
skip() { printf '  %-48s skip (%s)\n' "$1" "$2"; }

python3 -I "$FIX/books/mkbooks.py" "$T/books" || { echo "test_cli: mkbooks.py failed"; exit 1; }
B=$T/books
TAB=$(printf '\t')

# fetch ARGS...: runs the binary with a fresh log ($LOG); stdout in $T/out,
# stderr in $T/err, exit code in $RC.
fetch() {
    N=$((N + 1))
    LOG=$T/log.$N
    : >"$LOG"
    KINDLING_FETCH_LOG=$LOG KINDLING_FETCH_URLMAP=$T/map "$BIN" "$@" >"$T/out" 2>"$T/err"
    RC=$?
}
map() { printf '%s\n' "$@" >"$T/map"; }
newdir() { rm -rf "$T/$1"; mkdir "$T/$1"; D=$T/$1; }
empty() { [ -z "$(ls -A "$1")" ]; }
urls() { cut -f1 "$1"; }
host() { printf '%s\n' "$1" | sed 's#^[a-z]*://##; s#[/?\#].*##; s#:.*##'; }

# The saved answer for a host (and a word in the file name, e.g. search, meta).
fixture_for() {
    case $1 in
    gutendex.com | *gutenberg*) p=gutendex ;;
    *.wikisource.org) p=wikisource ;;
    *.wikipedia.org) p=wikipedia ;;
    archive.org | *.archive.org) p=archive ;;
    *elejandria*) p=elejandria ;;
    standardebooks.org | *.standardebooks.org) p=standardebooks ;;
    unglue.it | *.unglue.it) p=unglueit ;;
    *arxiv.org) p=arxiv ;;
    *) return 1 ;;
    esac
    # the exact <source>-<word> file first, then the word anywhere; a search
    # answer may be a sitemap (Elejandría)
    for f in "$FIX/$p-$2".* "$FIX"/"$p"*"$2"* "$FIX"/"$p"*search* "$FIX"/"$p"*sitemap* "$FIX"/"$p"*; do
        case $f in *.md) continue ;; esac
        [ -f "$f" ] && { echo "$f"; return 0; }
    done
    return 1
}

# map_learned LOG WORD [GARBAGE_HOST [SLOW_HOST]]: a map for every URL in LOG.
map_learned() {
    : >"$T/map"
    for u in $(urls "$1"); do
        h=$(host "$u")
        if [ "$h" = "${3:-}" ]; then
            printf '%s\t%s\n' "$u" "$T/garbage.txt" >>"$T/map"
        elif f=$(fixture_for "$h" "$2"); then
            if [ "$h" = "${4:-}" ]; then
                printf '%s\t%s\t200\t25000\n' "$u" "$f" >>"$T/map"
            else
                printf '%s\t%s\n' "$u" "$f" >>"$T/map"
            fi
        fi
    done
}
printf 'GARBAGE <<< {"not": json' >"$T/garbage.txt"

# Every non-# line of $T/out has exactly 8 fields; prints the count of them.
check_fields() {
    awk -F'\t' '!/^#/ { n++; if (NF != 8) bad = 1 } END { if (bad) exit 1; print n + 0 }' "$T/out"
}

SRC=$T/sources.txt
printf '# test\n' >"$SRC"
# Searches also ask arXiv (off by default) so that at least two real
# adapters answer: the garbage and slow cases need one source left over.
SRCX=$T/sources-arxiv.txt
printf 'arxiv on\n' >"$SRCX"

# ---- usage ----
c="usage"; r=""
fetch; [ $RC -eq 2 ] || r="$r no-args=$RC"
fetch bogus; [ $RC -eq 2 ] || r="$r unknown=$RC"
fetch --lang xx search "$SRCX" galdos; [ $RC -eq 2 ] || r="$r lang-xx=$RC"
fetch --lang search "$SRCX" galdos; [ $RC -eq 2 ] || r="$r lang-missing=$RC"
fetch search "$SRC"; [ $RC -eq 2 ] || r="$r search-1arg=$RC"
fetch search "$SRC" ""; [ $RC -eq 2 ] || r="$r empty-query=$RC"
fetch browse "$SRC" nosuch new; [ $RC -eq 2 ] || r="$r browse-unknown=$RC"
fetch browse "$SRC" standardebooks new 0; [ $RC -eq 2 ] || r="$r browse-page0=$RC"
fetch get https://x.test/a.epub "$T"; [ $RC -eq 2 ] || r="$r get-2args=$RC"
fetch get http://x.test/a.epub "$T" T A; [ $RC -eq 2 ] || r="$r get-http=$RC"
fetch get kf:nosuch:abc "$T" T A; [ $RC -eq 2 ] || r="$r kf-unknown=$RC"
fetch --version; { [ $RC -eq 0 ] && grep -q '^kindling-fetch ' "$T/out"; } || r="$r version=$RC"
[ -z "$r" ] && ok "$c" || bad "$c" "$r"

# ---- get ----
c="get epub"
newdir d1
map "https://books.test/emma.epub${TAB}$B/epub.epub"
fetch get https://books.test/emma.epub "$D" Emma "Jane Austen"
if [ $RC -eq 0 ] && [ "$(cat "$T/out")" = "$D/Jane Austen - Emma.epub" ] &&
    [ "$(ls -A "$D")" = "Jane Austen - Emma.epub" ] && cmp -s "$D/Jane Austen - Emma.epub" "$B/epub.epub"; then
    ok "$c"
else
    bad "$c" "rc=$RC out=$(cat "$T/out") ls=$(ls -A "$D" | tr '\n' '|')"
fi

c="get again: (2), the first untouched"
fetch get https://books.test/emma.epub "$D/" emma "jane austen"
if [ $RC -eq 0 ] && [ "$(cat "$T/out")" = "$D/jane austen - emma (2).epub" ] && [ "$(ls -A "$D" | wc -l)" -eq 2 ]; then
    ok "$c"
else
    bad "$c" "rc=$RC out=$(cat "$T/out")"
fi

c="get: extension from the real type"
newdir d1b
map "https://books.test/x.epub${TAB}$B/book.pdf" "https://books.test/y${TAB}$B/book.fb2"
fetch get https://books.test/x.epub "$D" "A/B: c?" ""
r1=$RC o1=$(cat "$T/out")
fetch get https://books.test/y "$D" "" ""
if [ $r1 -eq 0 ] && [ "$o1" = "$D/A B c.pdf" ] && [ $RC -eq 0 ] && [ "$(cat "$T/out")" = "$D/Book.fb2" ]; then
    ok "$c"
else
    bad "$c" "rc=$r1/$RC out=$o1 $(cat "$T/out")"
fi

c="200 with HTML -> exit 13, dir empty"
newdir d2
map "https://books.test/login.epub${TAB}$B/html.epub" "https://books.test/login.pdf${TAB}$B/html.pdf"
fetch get https://books.test/login.epub "$D" Emma "Jane Austen"; r1=$RC
fetch get https://books.test/login.pdf "$D" Emma "Jane Austen"
[ $r1 -eq 13 ] && [ $RC -eq 13 ] && empty "$D" && ok "$c" || bad "$c" "rc=$r1/$RC ls=$(ls -A "$D")"

c="connection drops mid-file -> no .part"
newdir d3
map "https://books.test/emma.epub${TAB}$B/epub.epub${TAB}drop"
fetch get https://books.test/emma.epub "$D" Emma "Jane Austen"
[ $RC -eq 10 ] && empty "$D" && ok "$c" || bad "$c" "rc=$RC ls=$(ls -A "$D")"

c="server errors -> 12/11/15/18, dir empty"
newdir d3b
map "https://books.test/a${TAB}$B/epub.epub${TAB}404" "https://books.test/b${TAB}$B/epub.epub${TAB}tls" \
    "https://books.test/c${TAB}$B/epub.epub${TAB}timeout" "https://books.test/d${TAB}$B/epub.epub${TAB}cert"
fetch get https://books.test/a "$D" T A; r1=$RC
fetch get https://books.test/b "$D" T A; r2=$RC
fetch get https://books.test/c "$D" T A; r3=$RC
fetch get https://books.test/unmapped "$D" T A; r4=$RC
fetch get https://books.test/d "$D" T A; r5=$RC
[ "$r1 $r2 $r3 $r4 $r5" = "12 11 15 10 18" ] && empty "$D" && ok "$c" || bad "$c" "rc=$r1 $r2 $r3 $r4 $r5"

c="SIGTERM during a download -> no .part"
newdir d4
map "https://books.test/slow.epub${TAB}$B/epub.epub${TAB}200${TAB}10000"
KINDLING_FETCH_URLMAP=$T/map "$BIN" get https://books.test/slow.epub "$D" Emma "Jane Austen" >/dev/null 2>&1 &
pid=$!
i=0
while [ $i -lt 50 ] && empty "$D"; do sleep 0.1; i=$((i + 1)); done
seen=$(ls -A "$D")
kill -TERM $pid
wait $pid 2>/dev/null
RC=$?
case $seen in .part-*) p=1 ;; *) p=0 ;; esac
[ $p -eq 1 ] && [ $RC -ne 0 ] && empty "$D" && ok "$c" || bad "$c" "rc=$RC seen=$seen ls=$(ls -A "$D")"

c="dest missing -> 14"
map "https://books.test/emma.epub${TAB}$B/epub.epub"
fetch get https://books.test/emma.epub "$T/nonexistent" Emma "Jane Austen"; r1=$RC
: >"$T/plainfile"
fetch get https://books.test/emma.epub "$T/plainfile" Emma "Jane Austen"
[ $r1 -eq 14 ] && [ $RC -eq 14 ] && [ ! -e "$T/nonexistent" ] && ok "$c" || bad "$c" "rc=$r1/$RC"

c="dest read-only -> 14 and nothing written"
if [ "$(id -u)" -eq 0 ]; then
    skip "$c" "running as root"
else
    newdir d5
    chmod 555 "$D"
    fetch get https://books.test/emma.epub "$D" Emma "Jane Austen"
    chmod 755 "$D"
    [ $RC -eq 14 ] && empty "$D" && [ ! -s "$LOG" ] && ok "$c" || bad "$c" "rc=$RC ls=$(ls -A "$D")"
fi

# ---- search and browse (real adapters) ----
c="search prints 8-field lines"
: >"$T/map"
fetch --lang en,es search "$SRCX" galdos
cp "$LOG" "$T/search.urls"
if [ ! -s "$T/search.urls" ]; then
    skip "$c" "adapter placeholder"
    SEARCH=0
else
    SEARCH=1
    map_learned "$T/search.urls" search
    fetch --lang en,es search "$SRCX" galdos
    n=$(check_fields)
    if [ $? -eq 0 ] && [ "${n:-0}" -gt 0 ] && [ $RC -eq 0 ] && grep -q "^#done$TAB" "$T/out"; then
        ok "$c"
    else
        bad "$c" "rc=$RC results=${n:-bad}"
    fi
fi

NHOSTS=0
[ $SEARCH -eq 1 ] && NHOSTS=$(for u in $(urls "$T/search.urls"); do host "$u"; done | sort -u | wc -l)
c="one source garbage, others shown"
if [ $SEARCH -eq 0 ] || [ "$NHOSTS" -lt 2 ]; then
    skip "$c" "adapter placeholder"
else
    gh=$(host "$(head -n1 "$T/search.urls" | cut -f1)")
    map_learned "$T/search.urls" search "$gh"
    fetch --lang en,es search "$SRCX" galdos
    n=$(check_fields)
    if [ $RC -eq 0 ] && grep -q "^#fail$TAB[a-z]*${TAB}16\$" "$T/out" && [ "${n:-0}" -gt 0 ]; then
        ok "$c"
    else
        bad "$c" "rc=$RC garbage host=$gh results=${n:-bad}"
    fi
fi

c="slow source cut at the total limit"
if [ $SEARCH -eq 0 ] || [ "$NHOSTS" -lt 2 ]; then
    skip "$c" "adapter placeholder"
else
    sh_=$(host "$(head -n1 "$T/search.urls" | cut -f1)")
    map_learned "$T/search.urls" search "" "$sh_"
    t0=$(date +%s)
    fetch --lang en,es search "$SRCX" galdos
    t1=$(date +%s)
    n=$(check_fields)
    if [ $((t1 - t0)) -lt 22 ] && grep -q "^#fail$TAB[a-z]*${TAB}15\$" "$T/out" && [ "${n:-0}" -gt 0 ] && [ $RC -eq 0 ]; then
        ok "$c"
    else
        bad "$c" "rc=$RC took $((t1 - t0)) s results=${n:-bad}"
    fi
fi

for spec in "gutenberg popular" "standardebooks new" "unglueit free"; do
    set -- $spec
    c="browse $1 $2"
    : >"$T/map"
    fetch --lang en,es browse "$SRC" "$1" "$2"
    if [ ! -s "$LOG" ]; then
        skip "$c" "adapter placeholder"
        continue
    fi
    cp "$LOG" "$T/browse.urls"
    map_learned "$T/browse.urls" "$2"
    fetch --lang en,es browse "$SRC" "$1" "$2"
    n=$(check_fields)
    if [ $RC -eq 0 ] && [ "${n:-0}" -gt 0 ] && grep -q "^#done$TAB$1$TAB" "$T/out"; then
        ok "$c"
    else
        bad "$c" "rc=$RC results=${n:-bad}"
    fi
done

# ---- get through an adapter ----
c="gutenberg mirror"
newdir d6
G=https://www.gutenberg.org/cache/epub/158/pg158.epub
map "$G${TAB}$B/epub.epub${TAB}503"
fetch get "$G" "$D" Emma "Jane Austen"
if [ "$(wc -l <"$LOG")" -lt 2 ]; then
    skip "$c" "adapter placeholder"
else
    M=$(sed -n 2p "$LOG" | cut -f1)
    map "$G${TAB}$B/epub.epub${TAB}503" "$M${TAB}$B/epub.epub"
    fetch get "$G" "$D" Emma "Jane Austen"
    if [ $RC -eq 0 ] && [ "$(urls "$LOG" | tr '\n' ' ')" = "$G $M " ] && [ "$(host "$M")" != www.gutenberg.org ] &&
        [ "$(ls -A "$D")" = "Jane Austen - Emma.epub" ]; then
        ok "$c"
    else
        bad "$c" "rc=$RC mirror=$M log=$(urls "$LOG" | tr '\n' ' ')"
    fi
fi

# A certificate failure on www.gutenberg.org (11 or 18) also tries the
# mirror: its own certificate is verified as always. Both failing: the
# mirror's code.
for st in tls cert; do
    c="gutenberg mirror after $st"
    newdir d6$st
    if [ -z "${M:-}" ]; then
        skip "$c" "adapter placeholder"
        continue
    fi
    map "$G${TAB}$B/epub.epub${TAB}$st" "$M${TAB}$B/epub.epub"
    fetch get "$G" "$D" Emma "Jane Austen"
    r1=$RC l1=$(urls "$LOG" | tr '\n' ' ') f1=$(ls -A "$D")
    rm -f "$D"/*
    map "$G${TAB}$B/epub.epub${TAB}$st" "$M${TAB}$B/epub.epub${TAB}cert"
    fetch get "$G" "$D" Emma "Jane Austen"
    if [ $r1 -eq 0 ] && [ "$l1" = "$G $M " ] && [ "$f1" = "Jane Austen - Emma.epub" ] &&
        [ $RC -eq 18 ] && empty "$D"; then
        ok "$c"
    else
        bad "$c" "rc=$r1/$RC log=$l1 ls=$f1"
    fi
done

c="no mirror for other hosts after 18"
newdir d6x
map "https://books.test/x.epub${TAB}$B/epub.epub${TAB}cert"
fetch get https://books.test/x.epub "$D" T A
[ $RC -eq 18 ] && [ "$(wc -l <"$LOG")" -eq 1 ] && empty "$D" && ok "$c" || bad "$c" "rc=$RC log=$(urls "$LOG" | tr '\n' ' ')"

# kf:<source>:<ref> -> the adapter's page (a saved answer) -> the file URL.
for spec in "archive metadata abc" "elejandria book /libro/marianela/benito-perez-galdos/538"; do
    set -- $spec
    c="kf: resolve $1"
    K=kf:$1:$3
    newdir d7
    : >"$T/map"
    fetch get "$K" "$D" Emma "Jane Austen"
    if [ $RC -eq 2 ] || [ ! -s "$LOG" ]; then
        skip "$c" "adapter placeholder"
        continue
    fi
    U1=$(head -n1 "$LOG" | cut -f1)
    if ! PAGE=$(fixture_for "$(host "$U1")" "$2"); then
        bad "$c" "no fixture for $U1"
        continue
    fi
    map "$U1${TAB}$PAGE"
    fetch get "$K" "$D" Emma "Jane Austen"
    U2=$(sed -n 2p "$LOG" | cut -f1)
    if [ -z "$U2" ]; then
        bad "$c" "no file URL resolved from $PAGE (rc=$RC)"
        continue
    fi
    map "$U1${TAB}$PAGE" "$U2${TAB}$B/epub.epub"
    fetch get "$K" "$D" Emma "Jane Austen"
    [ $RC -eq 0 ] && [ "$(ls -A "$D")" = "Jane Austen - Emma.epub" ] && ok "$c" || bad "$c" "rc=$RC url=$U2"
done

# ---- what went out ----
c="user agent"
cat "$T"/log.* >"$T/all.log"
me=$(id -un 2>/dev/null || echo "${USER:-}")
nm=$(uname -n)
r=""
[ -s "$T/all.log" ] || r="nothing logged"
awk -F'\t' 'NF != 2 || $2 !~ /^CodeKindling\/[^ ]+ \(\+https:\/\/github\.com\/fuzzyalej\/code-kindling\)$/ { exit 1 }' \
    "$T/all.log" || r="$r bad UA line"
# The project URL holds the maintainer's GitHub name; leave it out of the check.
sed 's#(+https://github.com/fuzzyalej/code-kindling)##' "$T/all.log" >"$T/all.stripped"
[ -n "$me" ] && grep -qiF -- "$me" "$T/all.stripped" && r="$r user name sent"
[ -n "$nm" ] && grep -qiF -- "$nm" "$T/all.stripped" && r="$r host name sent"
[ -z "$r" ] && ok "$c" || bad "$c" "$r"

if [ $FAILS -ne 0 ]; then
    echo "test_cli: $FAILS failed"
    exit 1
fi
echo "test_cli: all checks passed"
