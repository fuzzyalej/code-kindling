"""Image helpers for tests/splash/run.sh (kindling-splash render test).

    check.py fill OUT.pgm white|noise|IMAGE    a 758x1024 framebuffer file
    check.py same A B                          pixel-identical? (PGM/PNG)
    check.py rows A B                          print the rows that differ: "first last"
    check.py ocr IMAGE FONT_H COLS ROWS        decode the text grid, cell by cell
    check.py bilevel IMAGE                     only black and white pixels?
    check.py bars IMAGE FONT_H COLS ROWS       the frame's '|' columns line up?

ocr knows the glyphs from src/kindling-splash/font.h and only accepts a cell
that is exactly one glyph, so it fails on anything off the monospace grid.
"""
import os
import random
import re
import struct
import sys
import zlib

W, H = 758, 1024
HERE = os.path.dirname(os.path.abspath(__file__))
FONT_H_FILE = os.path.join(HERE, '..', '..', 'src', 'kindling-splash', 'font.h')


def load(path):
    d = open(path, 'rb').read()
    if d[:2] == b'P5':
        head = d.split(b'\n', 3)
        w, h = map(int, head[1].split())
        assert head[2] == b'255', head[2]
        px = head[3]
        assert len(px) == w * h, (len(px), w, h)
        return w, h, px
    assert d[:8] == b'\x89PNG\r\n\x1a\n', 'not a PGM or PNG: ' + path
    pos, idat, ihdr = 8, b'', None
    while pos < len(d):
        n, = struct.unpack('>I', d[pos:pos + 4])
        t, body = d[pos + 4:pos + 8], d[pos + 8:pos + 8 + n]
        if t == b'IHDR':
            ihdr = struct.unpack('>IIBBBBB', body)
        elif t == b'IDAT':
            idat += body
        pos += 12 + n
    w, h, depth, ctype = ihdr[:4]
    assert (depth, ctype) == (8, 0), ihdr
    raw = zlib.decompress(idat)
    rows = []
    for y in range(h):
        row = raw[y * (w + 1):(y + 1) * (w + 1)]
        assert row[0] == 0, 'filter type %d' % row[0]
        rows.append(row[1:])
    return w, h, b''.join(rows)


def save_pgm(path, w, h, px):
    with open(path, 'wb') as f:
        f.write(b'P5\n%d %d\n255\n' % (w, h) + bytes(px))


def glyphs():
    src = open(FONT_H_FILE).read()
    out = {}
    for m in re.finditer(r'/\* 0x([0-9a-f]{2}) .*? \*/ \{([^}]*)\}', src):
        rows = tuple(int(v, 16) for v in m.group(2).split(','))
        ch = chr(int(m.group(1), 16))
        assert rows not in out, 'glyphs %r and %r look the same' % (out.get(rows), ch)
        out[rows] = ch
    assert len(out) == 95, len(out)
    return out


def grid(w, h, fh, cols, rows):
    fw = 12
    return fw, max(0, (w - cols * fw) // 2), max(0, (h - rows * fh) // 2)


def cell_rows(px, w, x, y, fw, fh):
    out = []
    for gy in range(fh):
        bits = 0
        line = px[(y + gy) * w + x:(y + gy) * w + x + fw]
        for gx, v in enumerate(line):
            if v == 0:
                bits |= (1 << (fw - 1)) >> gx
        out.append(bits)
    return tuple(out)


def main():
    cmd, args = sys.argv[1], sys.argv[2:]
    if cmd == 'fill':
        out, what = args
        if what == 'white':
            save_pgm(out, W, H, b'\xff' * (W * H))
        elif what == 'noise':   # "the stock UI": anything but our splash
            r = random.Random(42)
            save_pgm(out, W, H, bytes(r.choice((0x00, 0x55, 0xaa, 0xff)) for _ in range(W * H)))
        else:
            w, h, px = load(what)
            save_pgm(out, w, h, px)
    elif cmd == 'same':
        a, b = load(args[0]), load(args[1])
        if a != b:
            sys.exit('%s and %s differ' % (args[0], args[1]))
    elif cmd == 'rows':
        (w, h, a), (_, _, b) = load(args[0]), load(args[1])
        diff = [y for y in range(h) if a[y * w:(y + 1) * w] != b[y * w:(y + 1) * w]]
        print('%d %d' % (diff[0], diff[-1]) if diff else 'none')
    elif cmd == 'bilevel':
        _, _, px = load(args[0])
        other = set(px) - {0, 255}
        if other:
            sys.exit('gray levels %s in %s' % (sorted(other), args[0]))
    elif cmd == 'ocr':
        path, fh, cols, rows = args[0], int(args[1]), int(args[2]), int(args[3])
        w, h, px = load(path)
        fw, x0, y0 = grid(w, h, fh, cols, rows)
        table = glyphs()
        # Nothing outside the grid.
        for y in range(h):
            line = px[y * w:(y + 1) * w]
            inside = y0 <= y < y0 + rows * fh
            if (line if not inside else line[:x0] + line[x0 + cols * fw:]) != b'\xff' * (
                    w if not inside else w - cols * fw):
                sys.exit('ink outside the text grid at row %d' % y)
        for r in range(rows):
            text = ''
            for c in range(cols):
                key = cell_rows(px, w, x0 + c * fw, y0 + r * fh, fw, fh)
                if key not in table:
                    sys.exit('cell (%d,%d) is not exactly one glyph' % (r, c))
                text += table[key]
            print(text.rstrip())
    elif cmd == 'bars':
        path, fh, cols, rows = args[0], int(args[1]), int(args[2]), int(args[3])
        w, h, px = load(path)
        fw, x0, y0 = grid(w, h, fh, cols, rows)
        # Rows 1..13 of the art are "|...|": the ink columns of the first
        # and last cell must be the same pixel columns on every one of them.
        seen = set()
        for r in range(1, 14):
            ys = range(y0 + r * fh, y0 + (r + 1) * fh)
            cols_ink = tuple(x for x in range(w) if any(px[y * w + x] == 0 for y in ys)
                             and (x < x0 + fw or x >= x0 + (cols - 1) * fw))
            seen.add(cols_ink)
        if len(seen) != 1:
            sys.exit('frame bars at different x: %s' % sorted(seen))
        xs = seen.pop()
        left, right = xs[0], w - 1 - xs[-1]
        print('bars at x=%s; margins %d/%d px' % (list(xs), left, right))
        if abs(left - right) > 12:
            sys.exit('not centred: %d vs %d' % (left, right))
    else:
        sys.exit('unknown command ' + cmd)


if __name__ == '__main__':
    main()
