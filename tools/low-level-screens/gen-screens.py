#!/usr/bin/env python3
"""Render the Code Kindling low level screens (the stock p1's
/opt/amazon/low_level_screens/<name>.png) from assets/low-level-screens/*.txt.

Each .txt is a strict text grid drawn with the boot splash's own 12x24
bitmap font (src/kindling-splash/font.h: DejaVu Sans Mono Bold, 1 bit),
black on white, at the splash's position (x=31, y=92: the box lines up with
the boot splash's box). Output: the stock screens' exact format, a
758x1024 8-bit grayscale non-interlaced PNG (IHDR, IDAT, IEND only), so the
stock eips -g / f_display draws it unchanged.

Python 3 standard library only (no PIL, no figlet). The PNGs are committed
next to their .txt; regenerate after editing a .txt:
    python3 tools/low-level-screens/gen-screens.py
    python3 tools/low-level-screens/gen-screens.py --check   # exit 1 if stale
--check compares pixels (not bytes), so another zlib version does not
count as a difference. --preview NAME prints the grid as the tool sees it.
"""
import os
import re
import struct
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, '..', '..'))
FONT_H_FILE = os.path.join(ROOT, 'src', 'kindling-splash', 'font.h')
ASSETS = os.path.join(ROOT, 'assets', 'low-level-screens')

SCREEN_W, SCREEN_H = 758, 1024
ORIGIN_X, ORIGIN_Y = 31, 92        # as the boot splash (src/kindling-splash/README.md)
MAX_COLS, MAX_ROWS = 58, 38        # stays on the panel with that origin
# The screens we replace (splash.png is scripts/install-boot-splash.sh's;
# splash_bar.png is left alone, see docs/EARLY-BOOT.md "Branding").
NAMES = ['critbatt', 'reboot', 'repair',
         'update_initial', 'update_success', 'update_failure']


def load_font():
    src = open(FONT_H_FILE).read()
    w = int(re.search(r'#define FONT_W (\d+)', src).group(1))
    h = int(re.search(r'#define FONT_H (\d+)', src).group(1))
    first = int(re.search(r'#define FONT_FIRST (0x[0-9a-f]+)', src).group(1), 16)
    glyphs = {}
    for m in re.finditer(r'/\* 0x([0-9a-f]{2}) [^*]*\*/ \{([^}]*)\}', src):
        rows = [int(x, 16) for x in m.group(2).split(',')]
        assert len(rows) == h, m.group(1)
        glyphs[chr(int(m.group(1), 16))] = rows
    assert len(glyphs) == 95 and chr(first) in glyphs, 'font.h: unexpected layout'
    return w, h, glyphs


def read_grid(name):
    path = os.path.join(ASSETS, name + '.txt')
    lines = open(path, encoding='ascii').read().split('\n')
    if lines and lines[-1] == '':
        lines.pop()
    if len(lines) > MAX_ROWS:
        sys.exit('%s: %d rows, at most %d fit' % (path, len(lines), MAX_ROWS))
    for i, l in enumerate(lines, 1):
        if len(l) > MAX_COLS:
            sys.exit('%s:%d: %d columns, at most %d fit' % (path, i, len(l), MAX_COLS))
        bad = [c for c in l if not ' ' <= c <= '~']
        if bad:
            sys.exit('%s:%d: not printable ASCII: %r' % (path, i, bad[0]))
    return lines


def render(lines, font):
    fw, fh, glyphs = font
    px = bytearray(b'\xff' * (SCREEN_W * SCREEN_H))
    for r, line in enumerate(lines):
        for c, ch in enumerate(line):
            if ch == ' ':
                continue
            g = glyphs[ch]
            x0, y0 = ORIGIN_X + c * fw, ORIGIN_Y + r * fh
            for gy in range(fh):
                bits = g[gy]
                if not bits:
                    continue
                base = (y0 + gy) * SCREEN_W + x0
                for gx in range(fw):
                    if bits & (0x800 >> gx):
                        px[base + gx] = 0
    return bytes(px)


def chunk(kind, data):
    return (struct.pack('>I', len(data)) + kind + data +
            struct.pack('>I', zlib.crc32(kind + data) & 0xffffffff))


def png_bytes(px):
    raw = b''.join(b'\x00' + px[y * SCREEN_W:(y + 1) * SCREEN_W] for y in range(SCREEN_H))
    ihdr = struct.pack('>IIBBBBB', SCREEN_W, SCREEN_H, 8, 0, 0, 0, 0)
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', ihdr) +
            chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b''))


def png_pixels(path):
    """Pixels of a PNG written by png_bytes (8-bit gray, filter 0 rows)."""
    data = open(path, 'rb').read()
    if data[:8] != b'\x89PNG\r\n\x1a\n':
        return None
    pos, idat, ihdr = 8, b'', None
    while pos < len(data):
        n, kind = struct.unpack('>I4s', data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + n]
        if kind == b'IHDR':
            ihdr = struct.unpack('>IIBBBBB', body)
        elif kind == b'IDAT':
            idat += body
        pos += 12 + n
    if ihdr != (SCREEN_W, SCREEN_H, 8, 0, 0, 0, 0):
        return None
    raw = zlib.decompress(idat)
    stride = SCREEN_W + 1
    if len(raw) != stride * SCREEN_H or any(raw[y * stride] for y in range(SCREEN_H)):
        return None
    return b''.join(raw[y * stride + 1:(y + 1) * stride] for y in range(SCREEN_H))


def main(argv):
    font = load_font()
    if argv[:1] == ['--preview']:
        for l in read_grid(argv[1]):
            print(l)
        return 0
    check = argv[:1] == ['--check']
    stale = 0
    for name in NAMES:
        px = render(read_grid(name), font)
        out = os.path.join(ASSETS, name + '.png')
        if check:
            if not os.path.exists(out) or png_pixels(out) != px:
                print('stale: %s (run tools/low-level-screens/gen-screens.py)' % out)
                stale += 1
            continue
        with open(out + '.tmp', 'wb') as f:
            f.write(png_bytes(px))
        os.replace(out + '.tmp', out)
        print('wrote', os.path.relpath(out, ROOT))
    return 1 if stale else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
