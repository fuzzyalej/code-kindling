# render.d/50-display.sh — Display, Reading and Owner fixtures (stream R; sourced
# by render.sh): owner details, the reading defaults, a last book with a saved
# full-screen sleep cover (758x1024 PGM) for the sleep screen shots.
KL_R_KEY=0123456789abcdef
printf '%s\n%s\n' "$S/documents/Dracula.epub" "$KL_R_KEY" > "$S/kindling/last-book"
python3 -I - "$S/kindling/covers/$KL_R_KEY-sleep.pgm" <<'PY'
import sys
W, H = 758, 1024
# A fake cover fitted to the panel: 600x900 picture, white letterbox.
cw, ch = 600, 900
x0, y0 = (W - cw) // 2, (H - ch) // 2
rows = []
for y in range(H):
    row = bytearray(b"\xff" * W)
    if y0 <= y < y0 + ch:
        for x in range(x0, x0 + cw):
            v = 40 + ((x - x0) * 3 + (y - y0)) % 180
            if y0 + 120 <= y < y0 + 260 and x0 + 60 <= x < x0 + cw - 60:
                v = 245  # title plate
            row[x] = v
    rows.append(bytes(row))
with open(sys.argv[1], "wb") as f:
    f.write(b"P5\n%d %d\n255\n" % (W, H) + b"".join(rows))
PY
cat >> "$S/kindling/settings.conf" <<'CONF'
KINDLING_SLEEP_SCREEN=cover
KINDLING_OWNER_NAME='Alej'
KINDLING_OWNER_PHONE='+45 12 34 56 78'
KINDLING_OWNER_EMAIL='alej@example.com'
CONF
mkdir -p "$S/kindling/reader"
printf 'SIZE=2\nFACE=literata\nFULL_EVERY=10\n' > "$S/kindling/reader/settings.conf"
# The Reading sample's fonts: DejaVu Sans standing in for the reader's faces
# (as in tests/reader).
mkdir -p "$T/reader-fonts"
for f in Literata Inter; do ln -sf "$HERE/../fonts/DejaVuSans.ttf" "$T/reader-fonts/$f-Regular.ttf"; done
export KINDLING_READER_FONTS="$T/reader-fonts"
