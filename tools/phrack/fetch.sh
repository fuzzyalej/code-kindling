#!/bin/sh
# Download the official Phrack issue archives (phrackN.tar.gz) from
# archives.phrack.org, one at a time with a polite delay.
#
#   tools/phrack/fetch.sh [DEST_DIR] [FIRST] [LAST]
#
# DEST_DIR defaults to /tmp/phrack/dl (keep it OUTSIDE the repo: the archives
# are untrusted data). LAST defaults to the newest issue listed in the archive
# index. Already-downloaded files are skipped. Nothing is extracted or run here.
set -eu

DEST=${1:-/tmp/phrack/dl}
FIRST=${2:-1}
LAST=${3:-}
BASE=https://archives.phrack.org/tgz
UA="Mozilla/5.0 (compatible; archive-reader)"
DELAY=${PHRACK_DELAY:-2}

mkdir -p "$DEST"

if [ -z "$LAST" ]; then
    LAST=$(curl -fsS -A "$UA" "$BASE/" \
        | grep -o 'phrack[0-9]*\.tar\.gz' | sed 's/[^0-9]//g' | sort -n | tail -1)
    [ -n "$LAST" ] || { echo "fetch.sh: cannot read archive index" >&2; exit 1; }
    echo "fetch.sh: newest issue in index: $LAST"
fi

fail=0
n=$FIRST
while [ "$n" -le "$LAST" ]; do
    f="$DEST/phrack$n.tar.gz"
    if [ -s "$f" ]; then
        n=$((n + 1)); continue
    fi
    echo "fetch.sh: phrack$n.tar.gz"
    if curl -fsS -A "$UA" -o "$f.part" "$BASE/phrack$n.tar.gz"; then
        mv "$f.part" "$f"
    else
        echo "fetch.sh: FAILED issue $n" >&2
        rm -f "$f.part"; fail=$((fail + 1))
    fi
    sleep "$DELAY"
    n=$((n + 1))
done
[ "$fail" -eq 0 ] || { echo "fetch.sh: $fail download(s) failed" >&2; exit 1; }
