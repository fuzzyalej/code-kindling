#!/bin/sh
# render.sh — render every launcher screen on the host for visual review.
#
#   tests/launcher/render.sh <kindling-launcher binary> <outdir>
#
# Builds a fixture storage tree, fake sysfs/procfs and stub wpa_cli / sv
# commands in a temp dir, runs `kindling-launcher --render-screens`, and
# converts the PGMs to PNG when ImageMagick (convert) or pnmtopng exist.
# Shots include Home (All, page 2, the "One Piece" shelf, a search with no
# match, typing "one" (keyboard up, strip of matches) and its Done result,
# more shelf tabs than fit, on tab page 2; three books have cached cover images), the dialogs for
# a book format the reader can't open yet (unsupported-format), a missing
# reader (reader-missing) and a failed kindling-reader (reader-open-failed), and
# Organize (the shelves, the Comics shelf, Select mode with two rows checked,
# the Select -> Delete confirmation with the first names, the delete-shelf
# confirmation), Settings (the main screen, the Boot to stock dialog, each
# group screen, WiFi, USB file transfer, System information) and the paged
# text view (first and last page), Get Books. render.d/*.sh add fixtures per group.
# Needs a font: $KINDLING_FONT, else tests/fonts/DejaVuSans.ttf.
set -eu

BIN=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
OUT=$2
HERE=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
rm -f "$OUT"/*.pgm "$OUT"/*.png

T=$(mktemp -d "${TMPDIR:-/tmp}/kl-render.XXXXXX")
trap 'rm -rf "$T"' EXIT INT TERM

S=$T/storage
mkdir -p "$S/documents/Science Fiction" "$S/documents/Comics" "$S/documents/One Piece" "$S/kindling" \
	"$S/Downloads"
for f in "Alice's Adventures in Wonderland.epub" "Pride and Prejudice.epub" \
	"Moby Dick; or, The Whale.azw3" "War and Peace.fb2" \
	"Ulysses.txt" "Dracula.epub" "Meditations.pdf" \
	"A Tale of Two Cities.epub" "The Republic.djvu" "Leaves of Grass.epub"; do
	head -c $(( ${#f} * 7919 )) /dev/zero > "$S/documents/$f"
done
head -c 734003 /dev/zero > "$S/documents/Science Fiction/The War of the Worlds.epub"
head -c 160000 /dev/zero > "$S/documents/Science Fiction/The Time Machine.mobi"
head -c 450000 /dev/zero > "$S/documents/Science Fiction/Frankenstein.pdf"
head -c 52428800 /dev/zero > "$S/documents/Comics/Little Nemo in Slumberland, Volume 1 (1905-1907) - The Complete Sunday Pages, Restored Edition.cbz"
head -c 20000000 /dev/zero > "$S/documents/Comics/Krazy Kat 1922.cbr"
for n in 2 10 1; do
	head -c $(( 1000000 + n )) /dev/zero > "$S/documents/One Piece/One Piece $n.cbz"
done
printf 'x' > "$S/notes-$(printf '\351')t$(printf '\351').txt"   # non-UTF-8 name (Latin-1)
printf 'x' > "$S/Downloads/readme.md"
# Cover cache: three EPUBs on page 1 get a cover image (one also a title and
# author from its metadata); every other book draws a typographic cover. A
# Comics book has a title but no cover image (Organize's two-line row).
mkdir -p "$S/kindling/covers"
python3 -I - "$S" "documents/A Tale of Two Cities.epub" "documents/Dracula.epub" \
	"documents/Alice's Adventures in Wonderland.epub" <<'EOF'
import os, sys
root = sys.argv[1]
meta = {"documents/Alice's Adventures in Wonderland.epub": ("Alice in Wonderland", "Lewis Carroll")}
lines = ["kindling-covers 1\n"]
def key_of(path):
    st = os.stat(path)
    with open(path, "rb") as f:
        data = b"%d:" % st.st_size + f.read(65536)
    h = 0xcbf29ce484222325
    for c in data:
        h = ((h ^ c) * 0x100000001b3) & 0xFFFFFFFFFFFFFFFF
    return "%016x" % h, st
for i, rel in enumerate(sys.argv[2:]):
    path = os.path.join(root, rel)
    key, st = key_of(path)
    w, hh = 150, 200
    px = bytes(((x + y + 60 * i) * 255 // (w + hh + 120)) % 256
               for y in range(hh) for x in range(w))
    with open(os.path.join(root, "kindling/covers", key + ".pgm"), "wb") as f:
        f.write(b"P5\n%d %d\n255\n" % (w, hh) + px)
    title, author = meta.get(rel, ('""', '""'))
    lines.append("%s\tc\t%d\t%d\t%s\t%s\t%s\n" % (key, st.st_size, int(st.st_mtime), title, author, rel))
rel = "documents/Comics/Krazy Kat 1922.cbr"
key, st = key_of(os.path.join(root, rel))
lines.append("%s\tn\t%d\t%d\t%s\t%s\t%s\n" % (key, st.st_size, int(st.st_mtime),
             "Krazy Kat: The Complete Sunday Pages, 1922", "George Herriman", rel))
with open(os.path.join(root, "kindling/covers/index"), "w") as f:
    f.write("".join(lines))
EOF
: > "$S/kindling/boot.flag"

SYS=$T/sys
mkdir -p "$SYS/sys/class/net/wlan0" "$SYS/proc/net" "$SYS/sys/class/power_supply/max77696-battery"
echo up > "$SYS/sys/class/net/wlan0/operstate"
echo "93784.12 80000.00" > "$SYS/proc/uptime"
printf 'Inter-| sta-|   Quality        |\n face | tus | link level noise |\n  wlan0: 0000   54.  -62.  -256\n' \
	> "$SYS/proc/net/wireless"
echo 64 > "$SYS/sys/class/power_supply/max77696-battery/capacity"
printf 'battery=87\ncharging=1\ncharger_online=1\nfrontlight=40\nstate=awake\nupdated=%s\n' \
	"$(date +%s)" > "$T/status"

FONT=${KINDLING_FONT:-$HERE/../fonts/DejaVuSans.ttf}

# Get Books runs $KINDLING_FETCH only on Search/Browse/Get, never in render
# mode: the stub is set so nothing real could ever run.
export KINDLING_FETCH="$HERE/stubs/kindling-fetch"

# Settings and Get Books fixtures and env, one fragment per group stream (they
# may use $S, $T, $SYS and must `export` what the binary needs).
for f in "$HERE"/render.d/*.sh; do
	[ -e "$f" ] || continue
	. "$f"
done

env KINDLING_STORAGE="$S" KINDLING_SYSROOT="$SYS" KINDLING_STATUS="$T/status" \
	KINDLING_FRONTLIGHT="$T/frontlight" KINDLING_FONT="$FONT" \
	KINDLING_WPA_CLI="$HERE/stubs/wpa_cli" KINDLING_SV="$HERE/stubs/sv" \
	KINDLING_HOSTNAME_CMD="$HERE/stubs/hostname" \
	KINDLING_WPA_CONF="$T/wpa_supplicant.conf" KINDLING_READER="$T/no-reader" \
	"$BIN" --render-screens "$OUT"

if command -v convert >/dev/null 2>&1; then
	for p in "$OUT"/*.pgm; do convert "$p" "${p%.pgm}.png"; done
elif command -v pnmtopng >/dev/null 2>&1; then
	for p in "$OUT"/*.pgm; do pnmtopng "$p" > "${p%.pgm}.png"; done
fi
echo "rendered into $OUT"
