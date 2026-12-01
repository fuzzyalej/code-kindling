#!/usr/bin/env python3
"""Generate kindle-sleep-art.h: the graffiti sleep screens.

Reads assets/sleep-slogans.txt (one slogan per line, optional "| caption")
and lays every slogan out as one full screen of text: big figlet lettering
(wrapped over several banner lines if needed) with paint drips and spray
dots, a small caption, the wake hint and a footer. The screen is a strict
grid of COLS x ROWS cells of the 12x24 bitmap font (kindle-cellfont.h), so
it fits the 758x1024 panel by construction; the generator fails if a slogan
cannot be fitted.

figlet is needed here only (dev time); the output is committed:
    tools/gen-sleep-art.py ../../assets/sleep-slogans.txt > kindle-sleep-art.h
    tools/gen-sleep-art.py --text ../../assets/sleep-slogans.txt   # preview
Everything random (drips, spray) is seeded from the slogan text, so the
output is reproducible.
"""
import hashlib
import itertools
import random
import subprocess
import sys

CELL_W, CELL_H = 12, 24
SCREEN_W, SCREEN_H = 758, 1024
COLS, ROWS = SCREEN_W // CELL_W, SCREEN_H // CELL_H   # 63 x 42
MAX_W = COLS - 4          # banner width (2 cells of margin each side)
FONTS = ['big', 'slant', 'standard', 'small']   # first one that fits wins
BODY_TOP, BODY_BOTTOM = 1, ROWS - 5               # tag + banner + caption
LINE_GAP = 1              # blank rows between banner lines (drips go there)
CAPTION_GAP = 3           # rows between the last banner line and the caption
HINT = 'press the power button to wake'
FOOTER = '~ code kindling ~'
ZZZ = 'z Z z'
DRIP_FROM = set('_|')     # drips hang from the bottom of these strokes
SPRAY = ".'`,"


def figlet(font, text):
    out = subprocess.run(['figlet', '-f', font, '-w', '1000', text],
                         check=True, capture_output=True, text=True).stdout
    rows = [r.rstrip() for r in out.split('\n')]
    while rows and not rows[-1]:
        rows.pop()
    while rows and not rows[0]:
        rows.pop(0)
    lead = min(len(r) - len(r.lstrip(' ')) for r in rows if r)
    return [r[lead:] for r in rows]


def width(rows):
    return max(len(r) for r in rows)


def wrap(words, font):
    """Fewest banner lines whose widths fit, the most balanced of those."""
    best = None
    for cuts in itertools.product([0, 1], repeat=len(words) - 1):
        lines, cur = [], [words[0]]
        for w, cut in zip(words[1:], cuts):
            if cut:
                lines.append(cur)
                cur = [w]
            else:
                cur.append(w)
        lines.append(cur)
        arts = [figlet(font, ' '.join(l)) for l in lines]
        if any(width(a) > MAX_W for a in arts):
            continue
        key = (len(arts), max(width(a) for a in arts) - min(width(a) for a in arts))
        if best is None or key < best[0]:
            best = (key, arts)
    return best[1] if best else None


def place(grid, row, col, text):
    for i, ch in enumerate(text):
        if ch != ' ':
            grid[row][col + i] = ch


def centre(text):
    return (COLS - len(text)) // 2


def layout(slogan, caption):
    rng = random.Random(hashlib.sha1(slogan.encode()).digest())
    words = slogan.split()
    caption_line = '-=[ %s ]=-' % caption
    if len(caption_line) > COLS:
        sys.exit(f'caption too long ({len(caption_line)} > {COLS}): {caption!r}')
    tail = CAPTION_GAP + 1      # gap (drips), caption
    budget = BODY_BOTTOM - BODY_TOP - tail - 3  # 3: room for the zZz tag
    for font in FONTS:
        arts = wrap(words, font)
        if arts is None:
            continue
        height = sum(len(a) for a in arts) + LINE_GAP * (len(arts) - 1)
        if height <= budget:
            break
    else:
        sys.exit(f'slogan does not fit the screen in any font: {slogan!r}')

    grid = [[' '] * COLS for _ in range(ROWS)]
    block = 3 + height + tail
    top = BODY_TOP + 3 + (BODY_BOTTOM - BODY_TOP - block) // 2
    bw = max(width(a) for a in arts)
    left = (COLS - bw) // 2
    spans = []        # (first row, last row + 1) of each banner line
    row = top
    for a in arts:
        col = left + (bw - width(a)) // 2
        for i, r in enumerate(a):
            place(grid, row + i, col, r)
        spans.append((row, row + len(a)))
        row += len(a) + LINE_GAP
    banner_bottom = row - LINE_GAP

    # Drips: from the lowest ink of a column, where that ink is the bottom
    # of a stroke, down through blank cells (never into the next line).
    dripped = set()
    for n, (r0, r1) in enumerate(spans):
        # The baseline: the lowest row with a fair share of the ink (below
        # it only descenders). Drips start there or lower, never inside a
        # letter (from the top bar of an "r", say).
        ink = [sum(ch != ' ' for ch in grid[r]) for r in range(r0, r1)]
        base = max(r0 + i for i, k in enumerate(ink) if k * 3 >= max(ink))
        limit = spans[n + 1][0] - 1 if n + 1 < len(spans) else banner_bottom + CAPTION_GAP - 2
        cands = []
        for c in range(COLS):
            low = max((r for r in range(r0, r1) if grid[r][c] != ' '), default=None)
            if low is None or low < base or grid[low][c] not in DRIP_FROM:
                continue
            room = 0
            while low + room + 1 <= limit and all(
                    0 <= cc < COLS and grid[low + room + 1][cc] == ' ' for cc in (c - 1, c, c + 1)):
                room += 1
            if room >= 1:
                cands.append((c, low, room))
        rng.shuffle(cands)
        want = max(2, (bw // 12))
        for c, low, room in cands:
            if want == 0:
                break
            if any(abs(c - d) < 3 for d in dripped):
                continue
            length = min(room, rng.choice([1, 2, 2, 3, 3, 4]))
            for k in range(1, length + 1):
                grid[low + k][c] = '|' if k < length else rng.choice("'.")
            dripped.add(c)
            want -= 1

    # Spray: single dots around the lettering, never touching it.
    def lonely(r, c):
        return all(grid[rr][cc] == ' '
                   for rr in range(r - 1, r + 2) for cc in range(c - 1, c + 2)
                   if 0 <= rr < ROWS and 0 <= cc < COLS)
    r_lo, r_hi = max(BODY_TOP, top - 2), banner_bottom + 1
    c_lo, c_hi = max(0, left - 3), min(COLS - 1, left + bw + 2)
    for _ in range(rng.randint(8, 12)):
        for _try in range(40):
            r, c = rng.randint(r_lo, r_hi), rng.randint(c_lo, c_hi)
            if lonely(r, c):
                grid[r][c] = rng.choice(SPRAY)
                break

    place(grid, banner_bottom + CAPTION_GAP, centre(caption_line), caption_line)
    place(grid, max(0, top - 3), left + bw - len(ZZZ), ZZZ)
    place(grid, ROWS - 4, centre(HINT), HINT)
    place(grid, ROWS - 2, centre(FOOTER), FOOTER)
    # The rows drawn with the fat marker stroke: the tag, the lettering,
    # its drips and spray (not the caption, hint and footer).
    fat = (max(0, top - 3), banner_bottom + CAPTION_GAP - 1)
    return font, fat, [''.join(r).rstrip() for r in grid]


def parse(path):
    out = []
    with open(path, encoding='utf-8') as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith('#'):
                continue
            slogan, _, caption = line.partition('|')
            slogan, caption = ' '.join(slogan.split()), caption.strip() or None
            if not slogan.isascii() or (caption and not caption.isascii()):
                sys.exit(f'not ASCII: {line!r}')
            out.append((slogan, caption or slogan))
    if not out:
        sys.exit(f'{path}: no slogans')
    return out


def c_str(s):
    return '"' + s.replace('\\', '\\\\').replace('"', '\\"') + '"'


def main():
    args = sys.argv[1:]
    text = args[:1] == ['--text']
    if text:
        args = args[1:]
    if len(args) != 1:
        sys.exit('usage: gen-sleep-art.py [--text] assets/sleep-slogans.txt')
    screens = [(s, *layout(s, c)) for s, c in parse(args[0])]
    if text:
        for s, font, _, rows in screens:
            print(f'==== {s} ({font})')
            print('\n'.join('|' + r.ljust(COLS) + '|' for r in rows))
        return
    print('/* kindle-sleep-art.h - GENERATED by tools/gen-sleep-art.py from')
    print(' * assets/sleep-slogans.txt, do not edit. One full screen per slogan:')
    print(f' * {ROWS} rows of at most {COLS} cells of the 12x24 cell font. */')
    print('#ifndef KINDLE_SLEEP_ART_H\n#define KINDLE_SLEEP_ART_H\n')
    print(f'#define SLEEP_ART_COLS {COLS}')
    print(f'#define SLEEP_ART_ROWS {ROWS}')
    print(f'#define SLEEP_ART_COUNT {len(screens)}\n')
    print('static const char *const sleep_art_slogans[SLEEP_ART_COUNT] = {')
    for s, _, _, _ in screens:
        print(f'    {c_str(s)},')
    print('};\n')
    print('/* Rows [first, last] of each screen drawn with the fat marker stroke. */')
    print('static const unsigned char sleep_art_fat[SLEEP_ART_COUNT][2] = {')
    for s, _, fat, _ in screens:
        print(f'    {{{fat[0]}, {fat[1]}}}, /* {s} */')
    print('};\n')
    print('static const char *const sleep_art[SLEEP_ART_COUNT][SLEEP_ART_ROWS] = {')
    for s, font, _, rows in screens:
        print(f'    /* {s} (figlet -f {font}) */')
        print('    {')
        for r in rows:
            print(f'        {c_str(r)},')
        print('    },')
    print('};\n\n#endif')


if __name__ == '__main__':
    main()
