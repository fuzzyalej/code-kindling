#!/bin/sh
# render.sh — render kindling-reader screens on the host for visual review.
#
#   tests/reader/render.sh <reader binary (reader-mock)> <outdir>
#
# Builds the fixtures (make-fixtures.py) and a reader fonts dir in a temp
# dir — the real fonts if $KINDLING_READER_FONTS is set, else DejaVuSans
# stand-ins for every Literata-*/Inter-* file — and a temp KINDLING_STORAGE,
# then runs `<binary> --render <outdir> <book> [shots]` for each book
# (default shots: first,next,last + the menu/contents shots for reflowable
# books, first,next,last for fixed layout). Converts the
# PGMs to PNG when ImageMagick (convert) or pnmtopng exist. Fails if the
# binary exits non-zero or an expected shot is missing.
set -eu

BIN=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
OUT=$2
HERE=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
rm -f "$OUT"/*.pgm "$OUT"/*.png

T=$(mktemp -d "${TMPDIR:-/tmp}/rd-render.XXXXXX")
trap 'rm -rf "$T"' EXIT INT TERM

python3 -I "$HERE/make-fixtures.py" "$T/fixtures" >/dev/null
DEJAVU=$HERE/../fonts/DejaVuSans.ttf
if [ -n "${KINDLING_READER_FONTS:-}" ]; then
	FONTS=$KINDLING_READER_FONTS
else
	FONTS=$T/fonts
	mkdir -p "$FONTS"
	for f in Literata Inter; do
		for s in Regular Bold Italic BoldItalic; do
			ln -s "$DEJAVU" "$FONTS/$f-$s.ttf"
		done
	done
fi
mkdir -p "$T/storage"
# frontlight at 40 % (the reader copies it into its private state dir and
# never writes this file or the real /tmp/kindling-frontlight)
echo 40 > "$T/frontlight"

run() {
	env KINDLING_STORAGE="$T/storage" KINDLING_READER_FONTS="$FONTS" \
		KINDLING_FRONTLIGHT="$T/frontlight" KINDLING_STATUS="$T/no-status" \
		KINDLING_FONT="${KINDLING_FONT:-$DEJAVU}" "$@"
}

for b in small.epub long.epub comic.cbz brokenpage.cbz; do
	run "$BIN" --render "$OUT" "$T/fixtures/$b"
done
# fixed-layout menu over page 1 (Library, Contents, "Page 1 of 3")
run "$BIN" --render "$OUT" "$T/fixtures/doc.pdf" first,menu,next,last
# fixed-layout menu after a tap on the light + (own run: over page 1)
run "$BIN" --render "$OUT" "$T/fixtures/doc.pdf" menu-light
# a book without an outline: the menu has no Contents
run "$BIN" --render "$OUT" "$T/fixtures/notoc.epub" menu
# Gutenberg-style chapters (blank first pages): the walk must skip them.
run env KINDLING_DEBUG=1 "$BIN" --render "$OUT" "$T/fixtures/pagebreak.epub" > "$T/pagebreak.log"
grep -q '^skip blank: 1/0$' "$T/pagebreak.log" || {
	echo "render.sh: no 'skip blank: 1/0' in the pagebreak.epub log" >&2
	exit 1
}

missing=0
for s in small-01-first small-02-next small-03-last doc-01-first comic-01-first \
	brokenpage-02-next pagebreak-01-first small-04-menu small-05-menu-larger \
	small-06-menu-inter small-07-contents long-07-contents long-08-contents-p2 small-09-sleep \
	small-10-menu-light doc-02-menu doc-01-menu-light notoc-01-menu; do
	if [ ! -s "$OUT/$s.pgm" ]; then
		echo "render.sh: missing $s.pgm" >&2
		missing=1
	fi
done
[ "$missing" = 0 ]
grep -qx 40 "$T/frontlight" || {
	echo "render.sh: --render wrote the frontlight control file" >&2
	exit 1
}

# The sleep screen is the launcher's (same function, same fonts): when the
# launcher's render output exists, the two PGMs must be byte-identical.
LSLEEP=$(ls "$HERE"/../launcher/out/*-sleep.pgm 2>/dev/null | head -n 1)
if [ -n "$LSLEEP" ]; then
	cmp -s "$LSLEEP" "$OUT/small-09-sleep.pgm" || {
		echo "render.sh: small-09-sleep.pgm differs from $LSLEEP" >&2
		exit 1
	}
	echo "small-09-sleep.pgm matches the launcher's sleep screen"
else
	echo "render.sh: no launcher render output; sleep screen comparison skipped"
fi

if command -v convert >/dev/null 2>&1; then
	for p in "$OUT"/*.pgm; do convert "$p" "${p%.pgm}.png"; done
elif command -v pnmtopng >/dev/null 2>&1; then
	for p in "$OUT"/*.pgm; do pnmtopng "$p" > "${p%.pgm}.png"; done
fi
echo "rendered into $OUT"
