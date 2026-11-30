#!/bin/sh
# Host test for src/kindling-splash/pngwrite.c (no FreeType needed): encode
# deterministic gradients, then check signature, IHDR, every chunk CRC, the
# zlib stream (stored blocks, Adler-32) and the decoded pixels with Python.
# Sizes: 758x1024 (the splash, many 64 KiB blocks), 3x2, 1x1, and a width
# whose rows straddle block boundaries.
# Usage: tests/splash/png-test.sh
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
SRC="$HERE/../../src/kindling-splash"
D=$(mktemp -d "${TMPDIR:-/tmp}/kindling-png.XXXXXX")
trap 'rm -rf "$D"' EXIT
fail() { echo "FAIL: $*"; exit 1; }

CC=${CC:-cc}
$CC -std=gnu11 -Wall -Wextra -Werror -O2 -I"$SRC" -o "$D/png-main" "$HERE/png-main.c" "$SRC/pngwrite.c" ||
    fail "compile"
for size in "758 1024" "3 2" "1 1" "65534 3"; do
    # shellcheck disable=SC2086
    set -- $size
    "$D/png-main" "$1" "$2" "$D/out.png" || fail "encoder exited $? for $1x$2"
    python3 -I - "$D/out.png" "$1" "$2" <<'PY' || fail "PNG check for $size"
import sys, struct, zlib
path, w, h = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
d = open(path, 'rb').read()
assert d[:8] == b'\x89PNG\r\n\x1a\n', 'signature'
pos, chunks = 8, []
while pos < len(d):
    n, = struct.unpack('>I', d[pos:pos + 4]); t = d[pos + 4:pos + 8]
    body = d[pos + 8:pos + 8 + n]; crc, = struct.unpack('>I', d[pos + 8 + n:pos + 12 + n])
    assert zlib.crc32(t + body) & 0xffffffff == crc, f'CRC of {t}'
    chunks.append((t, body)); pos += 12 + n
assert [c[0] for c in chunks] == [b'IHDR', b'IDAT', b'IEND'], [c[0] for c in chunks]
iw, ih, depth, ctype, comp, filt, inter = struct.unpack('>IIBBBBB', chunks[0][1])
assert (iw, ih, depth, ctype, comp, filt, inter) == (w, h, 8, 0, 0, 0, 0), chunks[0][1]
raw = zlib.decompress(chunks[1][1])        # checks the zlib header and Adler-32
assert len(raw) == (w + 1) * h, len(raw)
for y in range(h):
    row = raw[y * (w + 1):(y + 1) * (w + 1)]
    assert row[0] == 0, 'filter byte'
    exp = bytes(((x * 7 + y * 13) & 0xff) for x in range(w))
    assert row[1:] == exp, f'row {y}'
try:                                        # independent decoder, if installed
    from PIL import Image
    im = Image.open(path); im.load()
    assert im.mode == 'L' and im.size == (w, h), (im.mode, im.size)
    assert im.getpixel((w - 1, h - 1)) == (((w - 1) * 7 + (h - 1) * 13) & 0xff)
    dec = 'zlib+PIL'
except ImportError:
    dec = 'zlib'
print(f'ok: {w}x{h}, {len(d)} bytes ({dec})')
PY
done
"$D/png-main" 0 5 "$D/bad.png" && fail "zero width accepted"
echo "PASS pngwrite"
