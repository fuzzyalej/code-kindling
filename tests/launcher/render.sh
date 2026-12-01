#!/bin/sh
# render.sh — render every launcher screen on the host for visual review.
#
#   tests/launcher/render.sh <kindling-launcher binary> <outdir>
#
# Builds a fixture storage tree, fake sysfs/procfs and stub wpa_cli / sv
# commands in a temp dir, runs `kindling-launcher --render-screens`, and
# converts the PGMs to PNG when ImageMagick (convert) or pnmtopng exist.
# Shots include the dialogs for a missing/failed KOReader and a failed kindling-reader
# (reader-open-failed).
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
mkdir -p "$S/documents/Science Fiction" "$S/documents/Comics" "$S/kindling" "$S/Downloads" \
	"$S/documents/Old.sdr"
for f in "Alice's Adventures in Wonderland.epub" "Pride and Prejudice.epub" \
	"The Time Machine.mobi" "Moby Dick; or, The Whale.azw3" "War and Peace.fb2" \
	"Frankenstein.pdf" "Ulysses.txt" "Dracula.epub" "Meditations.pdf" \
	"A Tale of Two Cities.epub" "The Republic.djvu" "Leaves of Grass.epub"; do
	head -c $(( ${#f} * 7919 )) /dev/zero > "$S/documents/$f"
done
head -c 734003 /dev/zero > "$S/documents/Science Fiction/The War of the Worlds.epub"
head -c 52428800 /dev/zero > "$S/documents/Comics/Little Nemo in Slumberland, Volume 1 (1905-1907) - The Complete Sunday Pages, Restored Edition.cbz"
head -c 20000000 /dev/zero > "$S/documents/Comics/Krazy Kat 1922.cbr"
printf 'x' > "$S/notes-$(printf '\351')t\351.txt"   # non-UTF-8 name (Latin-1)
printf 'x' > "$S/Downloads/readme.md"
printf 'x' > "$S/documents/Old.sdr/metadata.epub.lua"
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

env KINDLING_STORAGE="$S" KINDLING_SYSROOT="$SYS" KINDLING_STATUS="$T/status" \
	KINDLING_FRONTLIGHT="$T/frontlight" KINDLING_FONT="$FONT" \
	KINDLING_WPA_CLI="$HERE/stubs/wpa_cli" KINDLING_SV="$HERE/stubs/sv" \
	KINDLING_WPA_CONF="$T/wpa_supplicant.conf" KINDLING_KOREADER="$T/no-koreader" KINDLING_READER="$T/no-reader" \
	"$BIN" --render-screens "$OUT"

if command -v convert >/dev/null 2>&1; then
	for p in "$OUT"/*.pgm; do convert "$p" "${p%.pgm}.png"; done
elif command -v pnmtopng >/dev/null 2>&1; then
	for p in "$OUT"/*.pgm; do pnmtopng "$p" > "${p%.pgm}.png"; done
fi
echo "rendered into $OUT"
