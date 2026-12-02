#!/usr/bin/env python3
"""Convert between the boot splash PNG and the early boot logo file.

The first logo of a boot (~4.4 s) is drawn by recovery-util, the /init of
the kernel's initramfs, from images/splash.raw.gz in the hidden FAT
("waveform partition") at raw eMMC offset 0x1C41000 (docs/DEVICE-FACTS.md,
"Early boot logo"). That file is a gzip of a framebuffer dump:

  786432 bytes = 768 columns x 1024 rows, 1 byte per pixel, 8-bit gray,
  row stride 768, columns 0-757 visible, 758-767 padding; 0xFF = white,
  0x00 = black; the same orientation as the 758x1024 splash PNG.

recovery-util inflates it straight into the 786432-byte framebuffer
mapping, so the decompressed size must be exactly 786432.

  wfm-splash.py to-raw SPLASH.png OUT.raw.gz
      758x1024 8-bit grayscale PNG (kindling-splash -o, the p1 splash) ->
      splash.raw.gz. Padding columns are 0xFF (white). The gzip is
      deterministic: no file name, mtime 0, XFL 2, OS 3 (Unix), as Amazon's
      own files (only the deflate stream may differ between zlib versions).
  wfm-splash.py to-png IN.raw.gz OUT.png [--full]
      the reverse, for checking: what the panel shows (758x1024), or with
      --full all 768 columns.
  wfm-splash.py check IN.raw.gz
      validate the format; prints "ok <md5 of the .gz> <md5 of the raw>".
  wfm-splash.py compare A.png B.png
      exit 0 if both decode to the same pixels (and the same size).

Python 3 standard library only. PNG input: 8-bit grayscale, not interlaced
(the format of the stock splash.png and of kindling-splash -o).
"""
import hashlib
import os
import struct
import sys
import zlib

W, H = 758, 1024            # the panel (and the PNG)
STRIDE = 768                # the framebuffer's row stride
RAW_SIZE = STRIDE * H       # 786432
PAD = 0xFF                  # padding columns: white
MAX_GZ = 4 * 1024 * 1024    # sanity bound for an input .raw.gz
PNG_SIG = b'\x89PNG\r\n\x1a\n'


class FormatError(Exception):
    pass


# ---- PNG ------------------------------------------------------------------
def png_read(path):
    """-> (width, height, rows: list of bytes). 8-bit gray, non-interlaced."""
    data = open(path, 'rb').read()
    if not data.startswith(PNG_SIG):
        raise FormatError('%s: not a PNG' % path)
    pos, ihdr, idat, seen_end = 8, None, [], False
    while pos + 8 <= len(data):
        n, typ = struct.unpack('>I4s', data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + n]
        crc = data[pos + 8 + n:pos + 12 + n]
        if len(body) != n or len(crc) != 4:
            raise FormatError('%s: truncated PNG' % path)
        if struct.unpack('>I', crc)[0] != zlib.crc32(typ + body) & 0xffffffff:
            raise FormatError('%s: bad CRC in chunk %r' % (path, typ))
        if typ == b'IHDR':
            ihdr = struct.unpack('>IIBBBBB', body)
        elif typ == b'IDAT':
            idat.append(body)
        elif typ == b'IEND':
            seen_end = True
            break
        pos += 12 + n
    if ihdr is None or not seen_end:
        raise FormatError('%s: no IHDR or no IEND (truncated?)' % path)
    w, h, depth, ctype, comp, filt, inter = ihdr
    if depth != 8 or ctype != 0 or comp != 0 or filt != 0 or inter != 0:
        raise FormatError('%s: not an 8-bit grayscale, non-interlaced PNG' % path)
    raw = zlib.decompress(b''.join(idat))
    if len(raw) != h * (w + 1):
        raise FormatError('%s: image data has the wrong size' % path)
    rows, prev = [], bytearray(w)
    for y in range(h):
        f = raw[y * (w + 1)]
        line = bytearray(raw[y * (w + 1) + 1:(y + 1) * (w + 1)])
        if f == 1:
            for x in range(1, w):
                line[x] = (line[x] + line[x - 1]) & 0xff
        elif f == 2:
            for x in range(w):
                line[x] = (line[x] + prev[x]) & 0xff
        elif f == 3:
            for x in range(w):
                a = line[x - 1] if x else 0
                line[x] = (line[x] + ((a + prev[x]) >> 1)) & 0xff
        elif f == 4:
            for x in range(w):
                a = line[x - 1] if x else 0
                b = prev[x]
                c = prev[x - 1] if x else 0
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pr = a if pa <= pb and pa <= pc else (b if pb <= pc else c)
                line[x] = (line[x] + pr) & 0xff
        elif f != 0:
            raise FormatError('%s: bad PNG filter type %d' % (path, f))
        rows.append(bytes(line))
        prev = line
    return w, h, rows


def png_write(path, w, rows):
    def chunk(typ, body):
        return (struct.pack('>I', len(body)) + typ + body +
                struct.pack('>I', zlib.crc32(typ + body) & 0xffffffff))
    raw = b''.join(b'\x00' + r for r in rows)
    out = (PNG_SIG + chunk(b'IHDR', struct.pack('>IIBBBBB', w, len(rows), 8, 0, 0, 0, 0)) +
           chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b''))
    with open(path, 'wb') as f:
        f.write(out)


# ---- splash.raw.gz ---------------------------------------------------------
def gzip_bytes(raw):
    """gzip without a name, mtime 0, XFL 2 (max), OS 3 (Unix): Amazon's header."""
    co = zlib.compressobj(9, zlib.DEFLATED, -15, 9)
    body = co.compress(raw) + co.flush()
    return (b'\x1f\x8b\x08\x00' + b'\x00\x00\x00\x00' + b'\x02\x03' + body +
            struct.pack('<II', zlib.crc32(raw) & 0xffffffff, len(raw) & 0xffffffff))


def raw_from_png(path):
    w, h, rows = png_read(path)
    if (w, h) != (W, H):
        raise FormatError('%s: %dx%d, expected %dx%d' % (path, w, h, W, H))
    pad = bytes([PAD]) * (STRIDE - W)
    raw = b''.join(r + pad for r in rows)
    assert len(raw) == RAW_SIZE
    return raw


def raw_read(path):
    """Decompress and validate; -> (gz bytes, raw bytes)."""
    gz = open(path, 'rb').read()
    if len(gz) > MAX_GZ:
        raise FormatError('%s: too large (%d bytes)' % (path, len(gz)))
    if gz[:3] != b'\x1f\x8b\x08':
        raise FormatError('%s: not a gzip (deflate) file' % path)
    d = zlib.decompressobj(16 + 15)
    try:
        raw = d.decompress(gz, RAW_SIZE + 1)
    except zlib.error as e:
        raise FormatError('%s: corrupt gzip: %s' % (path, e))
    if len(raw) != RAW_SIZE:
        raise FormatError('%s: decompresses to %s bytes, expected exactly %d'
                          % (path, '> %d' % RAW_SIZE if len(raw) > RAW_SIZE else len(raw), RAW_SIZE))
    if not d.eof:
        raise FormatError('%s: gzip stream does not end (truncated?)' % path)
    if d.unused_data:
        raise FormatError('%s: trailing data after the gzip stream' % path)
    return gz, raw


def main(argv):
    if len(argv) == 3 and argv[0] == 'to-raw':
        raw = raw_from_png(argv[1])
        gz = gzip_bytes(raw)
        with open(argv[2] + '.tmp', 'wb') as f:
            f.write(gz)
        _, back = raw_read(argv[2] + '.tmp')       # self-check before rename
        if back != raw:
            raise FormatError('round trip failed')
        os.replace(argv[2] + '.tmp', argv[2])
        print('wrote %s (%d bytes, md5 %s)' % (argv[2], len(gz), hashlib.md5(gz).hexdigest()))
        return 0
    if len(argv) in (3, 4) and argv[0] == 'to-png' and (len(argv) == 3 or argv[3] == '--full'):
        _, raw = raw_read(argv[1])
        w = STRIDE if len(argv) == 4 else W
        rows = [raw[y * STRIDE:y * STRIDE + w] for y in range(H)]
        png_write(argv[2], w, rows)
        print('wrote %s (%dx%d)' % (argv[2], w, H))
        return 0
    if len(argv) == 2 and argv[0] == 'check':
        gz, raw = raw_read(argv[1])
        print('ok %s %s' % (hashlib.md5(gz).hexdigest(), hashlib.md5(raw).hexdigest()))
        return 0
    if len(argv) == 3 and argv[0] == 'compare':
        a, b = png_read(argv[1]), png_read(argv[2])
        if a[:2] != b[:2]:
            print('different sizes: %dx%d vs %dx%d' % (a[0], a[1], b[0], b[1]))
            return 1
        diff = sum(1 for ra, rb in zip(a[2], b[2]) for pa, pb in zip(ra, rb) if pa != pb)
        print('identical' if diff == 0 else '%d pixels differ' % diff)
        return 0 if diff == 0 else 1
    sys.stderr.write(__doc__)
    return 2


if __name__ == '__main__':
    try:
        sys.exit(main(sys.argv[1:]))
    except (FormatError, OSError) as e:
        sys.stderr.write('wfm-splash.py: %s\n' % e)
        sys.exit(1)
