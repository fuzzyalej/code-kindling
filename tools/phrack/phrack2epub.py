#!/usr/bin/env python3
"""Convert official Phrack issue archives (phrackN.tar.gz) into EPUB 3 books.

    python3 -I tools/phrack/phrack2epub.py [-o OUTDIR] [--font TTF] ARCHIVE...

One EPUB per issue ("Phrack NN.epub"), one chapter per phile, nav.xhtml +
toc.ncx, a generated cover, and the phile text kept verbatim in <pre> with an
embedded DejaVu Sans Mono. The archives are treated as untrusted data: they are
read in memory with tarfile (nothing is extracted to disk, nothing is run).

Python 3 stdlib only, plus Pillow for the cover.
"""

import argparse
import collections
import html
import io
import os
import re
import sys
import tarfile
import time
import uuid
import zipfile

FONT_CANDIDATES = [
    "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
    "/usr/share/fonts/dejavu/DejaVuSansMono.ttf",
    "/usr/share/fonts/TTF/DejaVuSansMono.ttf",
]
FONT_LICENSE_CANDIDATES = [
    "/usr/share/doc/fonts-dejavu-core/copyright",
    "/usr/share/licenses/ttf-dejavu/LICENSE",
]
BOLD_FONT_CANDIDATES = [
    "/usr/share/fonts/truetype/dejavu/DejaVuSansMono-Bold.ttf",
    "/usr/share/fonts/dejavu/DejaVuSansMono-Bold.ttf",
    "/usr/share/fonts/TTF/DejaVuSansMono-Bold.ttf",
]

ARCHIVE_URL = "https://archives.phrack.org/tgz/phrack%d.tar.gz"
MAX_MEMBER = 32 << 20     # refuse absurd archive members
SPLIT_BYTES = 160 << 10   # split philes bigger than this into several XHTML files
WRAP_COLS = 82            # columns that fit the page at the chosen font size

# Release years that the text heuristic gets wrong or cannot find (checked by
# hand against the issues' own introductions / neighbouring issues).
YEAR_OVERRIDES = {
    2: 1985,    # no dates in the text; issue 1 is Nov 1985, issue 3 Jan 1986
    60: 2002,   # intro lists editor history (2001-...); 59 = 2002, 61 = 2003
    64: 2007,   # "2006/2007. This is that release."
    65: 2008,
    66: 2009,
}

# Text page geometry, see README.md "Font size": the reader lays EPUBs out at
# 758 px with 32 px side margins (src/kindling-reader/style.h), so 694 px of
# text width. DejaVu Sans Mono advances 0.602 em: 14 px -> 8.43 px/column ->
# 82 columns, enough for the 80-column philes with a little slack.
CSS = """\
@font-face { font-family: "PhrackMono"; src: url(fonts/DejaVuSansMono.ttf); }
pre {
  font-family: "PhrackMono", monospace;
  font-size: 14px;
  line-height: 1.2;
  white-space: pre-wrap;
  margin: 0;
  padding: 0;
  text-align: left;
  hyphens: none;
}
h2 { font-size: 0.8em; margin: 0 0 0.15em 0; }
h3.by { font-size: 0.6em; font-weight: normal; font-style: italic; margin: 0 0 1.2em 0; }
"""

# ---- decoding ----------------------------------------------------------------

ANSI_RE = re.compile(r"\x1b\[[0-9;?]*[ -/]*[@-~]")
# CP437 glyphs for the C0 control range (what a PC showed for those bytes).
CP437_C0 = ("\u0000☺☻♥♦♣♠•◘○◙♂♀♪♫☼►◄↕‼¶§▬↨↑↓→←∟↔▲▼")


def decode(raw):
    """bytes -> (str, encoding name). UTF-8 if it decodes, else CP437 when the
    high bytes look like PC box drawing / blocks, else Windows-1252/Latin-1."""
    try:
        return raw.decode("utf-8"), "utf-8"
    except UnicodeDecodeError:
        pass
    box = sum(1 for c in raw if 0xB0 <= c <= 0xDF)
    latin = sum(1 for c in raw if 0xE0 <= c <= 0xFF)
    if box >= latin:
        return raw.decode("cp437"), "cp437"
    try:
        return raw.decode("cp1252"), "cp1252"
    except UnicodeDecodeError:
        return raw.decode("latin-1"), "latin-1"


def clean_text(s):
    """Normalise line ends, drop ANSI colour codes and junk, expand tabs and
    make every character legal in XML."""
    s = s.replace("\r\n", "\n").replace("\r", "\n")
    s = ANSI_RE.sub("", s)
    s = s.replace("\x0c", "\n")       # form feed: page break on paper
    s = s.rstrip("\x1a\x00 \n\t")       # DOS EOF marker / padding
    out = []
    for ch in s:
        o = ord(ch)
        if ch in "\n\t":
            out.append(ch)
        elif o < 0x20:
            out.append(CP437_C0[o] if o else "")
        elif o == 0x7F or 0x80 <= o <= 0x9F:
            out.append("")             # stray C1 controls / DEL
        elif 0xD800 <= o <= 0xDFFF or o in (0xFFFE, 0xFFFF):
            out.append("�")
        else:
            out.append(ch)
    s = "".join(out)
    return "\n".join(line.expandtabs(8).rstrip() for line in s.split("\n"))


UU_LINE = re.compile(r"M[\x20-\x60]{50,60}")
B64_LINE = re.compile(r"[A-Za-z0-9+/]{60,}={0,2}")
BLOB_MIN = 40      # elide encoded runs at least this many lines long
BLOB_KEEP = 2      # ...but keep their first lines, to show what was there


def elide_blobs(text, where):
    """Replace long runs of uuencoded / base64 lines (attached tarballs, some
    of them 16 MB) with a one-line note: unreadable on paper or e-ink, and
    they would turn a phile into thousands of pages. `where` names the
    original file for the note."""
    lines = text.split("\n")
    out, i, n = [], 0, len(lines)
    while i < n:
        s = lines[i].strip()
        kind = "uuencoded" if UU_LINE.fullmatch(s) else ("base64" if B64_LINE.fullmatch(s) else None)
        if not kind:
            out.append(lines[i])
            i += 1
            continue
        rx = UU_LINE if kind == "uuencoded" else B64_LINE
        j = i
        while j < n and rx.fullmatch(lines[j].strip()):
            j += 1
        if j - i >= BLOB_MIN:
            out.extend(lines[i:i + BLOB_KEEP])
            out.append("[... %s lines of %s data omitted in this e-book; full text in %s ...]"
                       % ("{:,}".format(j - i - BLOB_KEEP), kind, where))
        else:
            out.extend(lines[i:j])
        i = j
    return "\n".join(out)


def break_long_tokens(line, cols=WRAP_COLS):
    """pre-wrap only breaks at spaces: hard-split runs longer than a page line
    so nothing is cut off at the right edge."""
    if len(line) <= cols:
        return line
    parts = []
    for tok in re.split(r"( +)", line):
        while len(tok) > cols and not tok.startswith(" "):
            parts.append(tok[:cols] + "\n")
            tok = tok[cols:]
        parts.append(tok)
    return "".join(parts)


# ---- archive parsing ---------------------------------------------------------

Phile = collections.namedtuple("Phile", "num title author text encoding")


def parse_front_matter(s):
    """Strip the '---' / 'key: value' / '---' header of the archive files."""
    meta = {}
    lines = s.split("\n")
    if lines and lines[0].strip() == "---":
        for i in range(1, min(len(lines), 40)):
            if lines[i].strip() == "---":
                for ln in lines[1:i]:
                    k, sep, v = ln.partition(":")
                    if sep:
                        v = v.strip()
                        if len(v) >= 2 and v[0] == v[-1] and v[0] in "\"'":
                            v = v[1:-1]
                        meta[k.strip().lower()] = v
                return meta, "\n".join(lines[i + 1:])
    return meta, s


def tidy_title(t):
    t = re.sub(r"\s+", " ", t).strip()
    t = t.strip(":<>=- ").strip()
    return t


def guess_title(text):
    for ln in text.split("\n"):
        t = tidy_title(ln)
        if len(t) >= 4 and re.search(r"[A-Za-z]{3}", t):
            return t[:100]
    return ""


def read_issue(path, keep_blobs=False):
    m = re.search(r"phrack(\d+)\.t(ar\.)?gz$", os.path.basename(path))
    if not m:
        raise ValueError("not a phrackN.tar.gz: %s" % path)
    issue = int(m.group(1))
    philes, skipped = [], []
    with tarfile.open(path, "r:gz") as tf:
        for mem in tf.getmembers():
            name = mem.name
            base = os.path.basename(name)
            if not mem.isfile():
                continue
            nm = re.fullmatch(r"(\d+)\.txt", base)
            if not nm or mem.size > MAX_MEMBER:
                skipped.append(name)
                continue
            raw = tf.extractfile(mem).read(MAX_MEMBER + 1)
            text, enc = decode(raw)
            meta, body = parse_front_matter(text.replace("\r\n", "\n"))
            body = clean_text(body).strip("\n")
            num = int(nm.group(1))
            if not keep_blobs:
                body = elide_blobs(body, "%s:%s" % (ARCHIVE_URL % issue, base))
            title = tidy_title(meta.get("title", "")) or guess_title(body) or "Phile %d" % num
            author = re.sub(r"\s+", " ", meta.get("author", "")).strip()
            philes.append(Phile(num, title, author, body, enc))
    philes.sort(key=lambda p: p.num)
    return issue, philes, skipped


MONTHS = r"(?:Jan|Feb|Mar|Apr|May|Jun|Jul|Aug|Sep|Sept|Oct|Nov|Dec)[a-z]*\.?"
YEAR = r"((?:19[89]|20[0-4])\d)"
DATE_RES = [
    re.compile(MONTHS + r"\s+(?:\d{1,2}(?:st|nd|rd|th)?,?\s*)?" + YEAR + r"\b"),
    re.compile(r"\b\d{1,2}(?:st|nd|rd|th)?\s+" + MONTHS + r",?\s+" + YEAR + r"\b"),
    re.compile(r"\b\d{1,2}/\d{1,2}/(8\d|9\d)\b"),
    re.compile(r"\b" + YEAR + r"-\d{2}-\d{2}\b"),
]
ANY_YEAR = re.compile(r"\b" + YEAR + r"\b|\b\d{1,2}/\d{1,2}/(8\d|9\d)\b")


def _year(y):
    y = int(y)
    y = y + 1900 if y < 100 else y
    return y if 1985 <= y <= time.gmtime().tm_year else None


def head_year(philes, lines=60):
    """Year of the first date in the head of the first phile (the issue
    header usually carries the release date), or None."""
    if not philes:
        return None
    head = "\n".join(philes[0].text.split("\n")[:lines])
    best = None
    for rx in DATE_RES:
        mt = rx.search(head)
        if mt and _year(mt.group(1)) and (best is None or mt.start() < best[0]):
            best = (mt.start(), _year(mt.group(1)))
    return best[1] if best else None


def mode_year(philes):
    """Most frequent plausible year anywhere in the issue (ties -> latest)."""
    years = collections.Counter()
    for ph in philes:
        for mt in ANY_YEAR.finditer(ph.text):
            y = _year(mt.group(1) or mt.group(2))
            if y:
                years[y] += 1
    if not years:
        return None
    best = max(years.values())
    return max(y for y, c in years.items() if c == best)


def guess_years(issues):
    """issues: {issue: philes} -> {issue: year or None}. Header date first;
    otherwise the issue's most frequent year, kept between the neighbouring
    issues' header years; YEAR_OVERRIDES win."""
    head = {n: head_year(p) for n, p in issues.items()}
    out = {}
    for n, p in issues.items():
        y = head[n]
        if y is None:
            y = mode_year(p)
            lo = max([v for k, v in head.items() if k < n and v] or [0])
            hi = min([v for k, v in head.items() if k > n and v] or [9999])
            if y is not None and lo <= hi:
                y = min(max(y, lo), hi)
        out[n] = YEAR_OVERRIDES.get(n, y)
    return out


# ---- cover -------------------------------------------------------------------

def find_file(cands, explicit=None):
    if explicit:
        return explicit if os.path.isfile(explicit) else None
    for c in cands:
        if os.path.isfile(c):
            return c
    return None


def pixel_banner(draw, text, font_path, x0, y0, width, fill=255):
    """Draw text as a grid of square cells (an 8-bit / ANSI-art look):
    render it small, then paint every lit pixel as a cell with a 1 px gap.
    Returns the bottom y."""
    from PIL import Image, ImageDraw, ImageFont
    font = ImageFont.truetype(font_path, 15)
    box = font.getbbox(text)
    w, h = box[2] - box[0], box[3] - box[1]
    img = Image.new("L", (w, h), 0)
    ImageDraw.Draw(img).text((-box[0], -box[1]), text, fill=255, font=font)
    cell = width / w
    px = img.load()
    for y in range(h):
        for x in range(w):
            if px[x, y] > 110:
                cx, cy = x0 + x * cell, y0 + y * cell
                draw.rectangle((cx, cy, cx + cell - 2, cy + cell - 2), fill=fill)
    return y0 + h * cell


def make_cover(issue, year, ntitles, mono, mono_bold, size=(600, 800)):
    from PIL import Image, ImageDraw, ImageFont
    import random
    W, H = size
    img = Image.new("L", size, 0)
    d = ImageDraw.Draw(img)
    rnd = random.Random(issue)

    # faint hexdump background
    bg = ImageFont.truetype(mono, 13)
    cw = bg.getlength("0")
    for y in range(4, H, 17):
        line = " ".join("%02x" % rnd.randrange(256) for _ in range(int(W / cw / 3) + 1))
        d.text((4, y), line, fill=38, font=bg)

    # "PHRACK" as a cell-art banner on a black plate
    bw = 520
    d.rectangle(((W - bw) / 2 - 16, 58, (W + bw) / 2 + 16, 210), fill=0)
    y = pixel_banner(d, "PHRACK", mono_bold, (W - bw) / 2, 74, bw)

    # tagline
    tag = ImageFont.truetype(mono, 22)
    t = "==Phrack Inc.=="
    d.text(((W - tag.getlength(t)) / 2, y + 18), t, fill=200, font=tag)

    # issue number, large
    num = ImageFont.truetype(mono_bold, 190 if issue < 100 else 150)
    s = "#%d" % issue
    bb = d.textbbox((0, 0), s, font=num)
    nw, nh = bb[2] - bb[0], bb[3] - bb[1]
    ny = 360
    d.rectangle(((W - nw) / 2 - 24, ny - 18, (W + nw) / 2 + 24, ny + nh + 22), fill=0, outline=255, width=4)
    d.text(((W - nw) / 2 - bb[0], ny - bb[1]), s, fill=255, font=num)

    # year + phile count, terminal style
    info = ImageFont.truetype(mono, 30)
    lines = []
    if year:
        lines.append("[ %d ]" % year)
    lines.append("%d philes" % ntitles)
    y = ny + nh + 70
    for ln in lines:
        d.rectangle(((W - info.getlength(ln)) / 2 - 8, y - 4, (W + info.getlength(ln)) / 2 + 8, y + 36), fill=0)
        d.text(((W - info.getlength(ln)) / 2, y), ln, fill=235, font=info)
        y += 46

    prompt = ImageFont.truetype(mono, 20)
    p = "root@phrack:~# cat issue%d.txt_" % issue
    d.rectangle((0, H - 46, W, H), fill=0)
    d.text((18, H - 36), p, fill=255, font=prompt)
    d.rectangle((0, 0, W - 1, H - 1), outline=255, width=3)

    buf = io.BytesIO()
    img.save(buf, "PNG", optimize=True)
    return buf.getvalue()


# ---- EPUB --------------------------------------------------------------------

def esc(s):
    return html.escape(s, quote=True)


XHTML_HEAD = """<?xml version="1.0" encoding="utf-8"?>
<!DOCTYPE html>
<html xmlns="http://www.w3.org/1999/xhtml" xmlns:epub="http://www.idpf.org/2007/ops" lang="en" xml:lang="en">
<head>
<meta charset="utf-8"/>
<title>{title}</title>
<link rel="stylesheet" type="text/css" href="style.css"/>
</head>
"""


def split_text(text, limit=SPLIT_BYTES):
    """Split at blank lines into chunks of roughly `limit` UTF-8 bytes."""
    if len(text.encode("utf-8")) <= limit:
        return [text]
    chunks, cur, size = [], [], 0
    for ln in text.split("\n"):
        cur.append(ln)
        size += len(ln.encode("utf-8")) + 1
        if size >= limit and (ln.strip() == "" or size >= limit * 1.5):
            chunks.append("\n".join(cur))
            cur, size = [], 0
    if cur:
        chunks.append("\n".join(cur))
    return chunks


def chapter_xhtml(ph, part, nparts, text):
    title = ph.title if nparts == 1 else "%s (%d/%d)" % (ph.title, part + 1, nparts)
    body = "\n".join(break_long_tokens(ln) for ln in text.split("\n"))
    out = [XHTML_HEAD.format(title=esc(title)), "<body>\n"]
    if part == 0:
        out.append('<h2 id="top">%s</h2>\n' % esc(ph.title))
        by = "Phile %d" % ph.num + (" · by %s" % ph.author if ph.author else "")
        out.append('<h3 class="by">%s</h3>\n' % esc(by))
    out.append("<pre>%s\n</pre>\n</body>\n</html>\n" % esc(body))
    return "".join(out)


def build_epub(issue, philes, year, out_path, font, font_license, mono_bold):
    book_title = "Phrack #%d" % issue + (" (%d)" % year if year else "")
    book_id = "urn:uuid:%s" % uuid.uuid5(uuid.NAMESPACE_URL, "phrack-issue-%d" % issue)
    modified = time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())

    files = []   # (zip name, bytes, media type or None, manifest id, properties)
    spine = []
    toc = []     # (title, href)

    cover_png = make_cover(issue, year, len(philes), font, mono_bold)
    files.append(("OEBPS/cover.png", cover_png, "image/png", "cover-img", "cover-image"))
    cover_x = (XHTML_HEAD.format(title=esc(book_title)).replace(
        '<link rel="stylesheet" type="text/css" href="style.css"/>\n',
        '<style>body{margin:0;padding:0;text-align:center}img{width:100%}</style>\n')
        + '<body><div><img src="cover.png" alt="%s"/></div></body>\n</html>\n' % esc(book_title))
    files.append(("OEBPS/cover.xhtml", cover_x.encode(), "application/xhtml+xml", "cover", None))
    spine.append("cover")

    for ph in philes:
        parts = split_text(ph.text)
        for i, part in enumerate(parts):
            name = "phile%02d%s.xhtml" % (ph.num, "" if i == 0 else "-%d" % (i + 1))
            mid = "p%02d%s" % (ph.num, "" if i == 0 else "_%d" % (i + 1))
            files.append(("OEBPS/" + name, chapter_xhtml(ph, i, len(parts), part).encode("utf-8"),
                          "application/xhtml+xml", mid, None))
            spine.append(mid)
            if i == 0:
                toc.append(("%d. %s" % (ph.num, ph.title), name))

    nav = [XHTML_HEAD.format(title="Contents"), "<body>\n<nav epub:type=\"toc\" id=\"toc\">\n<h1>Contents</h1>\n<ol>\n"]
    for t, h in toc:
        nav.append('<li><a href="%s">%s</a></li>\n' % (esc(h), esc(t)))
    nav.append("</ol>\n</nav>\n</body>\n</html>\n")
    files.append(("OEBPS/nav.xhtml", "".join(nav).encode(), "application/xhtml+xml", "nav", "nav"))

    ncx = ['<?xml version="1.0" encoding="utf-8"?>\n'
           '<ncx xmlns="http://www.daisy.org/z3986/2005/ncx/" version="2005-1">\n'
           '<head><meta name="dtb:uid" content="%s"/><meta name="dtb:depth" content="1"/>'
           '<meta name="dtb:totalPageCount" content="0"/><meta name="dtb:maxPageNumber" content="0"/></head>\n'
           '<docTitle><text>%s</text></docTitle>\n<navMap>\n' % (esc(book_id), esc(book_title))]
    for i, (t, h) in enumerate(toc, 1):
        ncx.append('<navPoint id="np%d" playOrder="%d"><navLabel><text>%s</text></navLabel>'
                   '<content src="%s"/></navPoint>\n' % (i, i, esc(t), esc(h)))
    ncx.append("</navMap>\n</ncx>\n")
    files.append(("OEBPS/toc.ncx", "".join(ncx).encode(), "application/x-dtbncx+xml", "ncx", None))

    files.append(("OEBPS/style.css", CSS.encode(), "text/css", "css", None))
    with open(font, "rb") as f:
        files.append(("OEBPS/fonts/DejaVuSansMono.ttf", f.read(), "font/ttf", "font", None))
    if font_license:
        with open(font_license, "rb") as f:
            files.append(("OEBPS/fonts/DejaVu-LICENSE.txt", f.read(), "text/plain", "fontlic", None))

    manifest = []
    for name, _, mt, mid, props in files:
        manifest.append('<item id="%s" href="%s" media-type="%s"%s/>' % (
            mid, esc(name[len("OEBPS/"):]), mt, ' properties="%s"' % props if props else ""))
    opf = """<?xml version="1.0" encoding="utf-8"?>
<package xmlns="http://www.idpf.org/2007/opf" version="3.0" unique-identifier="bookid" xml:lang="en">
<metadata xmlns:dc="http://purl.org/dc/elements/1.1/">
<dc:identifier id="bookid">{id}</dc:identifier>
<dc:title>{title}</dc:title>
<dc:creator>Phrack Staff</dc:creator>
<dc:publisher>Phrack Magazine</dc:publisher>
<dc:language>en</dc:language>
{date}<dc:source>{source}</dc:source>
<meta property="belongs-to-collection" id="series">Phrack</meta>
<meta refines="#series" property="collection-type">series</meta>
<meta refines="#series" property="group-position">{issue}</meta>
<meta name="cover" content="cover-img"/>
<meta property="dcterms:modified">{mod}</meta>
</metadata>
<manifest>
{manifest}
</manifest>
<spine toc="ncx">
{spine}
</spine>
</package>
""".format(id=esc(book_id), title=esc(book_title), issue=issue, mod=modified,
           date="<dc:date>%d</dc:date>\n" % year if year else "",
           source=esc(ARCHIVE_URL % issue), manifest="\n".join(manifest),
           spine="\n".join('<itemref idref="%s"%s/>' % (s, ' linear="yes"') for s in spine))

    container = ('<?xml version="1.0" encoding="utf-8"?>\n'
                 '<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container">\n'
                 '<rootfiles><rootfile full-path="OEBPS/content.opf" media-type="application/oebps-package+xml"/>'
                 '</rootfiles>\n</container>\n')

    tmp = out_path + ".part"
    with zipfile.ZipFile(tmp, "w") as z:
        z.writestr(zipfile.ZipInfo("mimetype"), "application/epub+zip", compress_type=zipfile.ZIP_STORED)
        z.writestr("META-INF/container.xml", container, compress_type=zipfile.ZIP_DEFLATED)
        z.writestr("OEBPS/content.opf", opf, compress_type=zipfile.ZIP_DEFLATED)
        for name, data, mt, _, _ in files:
            stored = mt == "image/png"
            z.writestr(name, data, compress_type=zipfile.ZIP_STORED if stored else zipfile.ZIP_DEFLATED)
    os.replace(tmp, out_path)
    return book_title, len(toc)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("archives", nargs="+", help="phrackN.tar.gz files")
    ap.add_argument("-o", "--outdir", default="/tmp/phrack/out")
    ap.add_argument("--font", help="DejaVuSansMono.ttf (default: search system fonts)")
    ap.add_argument("--font-bold", help="DejaVuSansMono-Bold.ttf, cover only")
    ap.add_argument("--font-license", help="DejaVu license text to embed")
    ap.add_argument("--keep-blobs", action="store_true",
                    help="keep long uuencoded/base64 runs instead of eliding them")
    ap.add_argument("--year", action="append", default=[], metavar="N=YYYY",
                    help="override the release year of issue N")
    a = ap.parse_args(argv)

    font = find_file(FONT_CANDIDATES, a.font)
    if not font:
        sys.exit("phrack2epub: DejaVuSansMono.ttf not found, pass --font")
    bold = find_file(BOLD_FONT_CANDIDATES, a.font_bold) or font
    lic = find_file(FONT_LICENSE_CANDIDATES, a.font_license)
    for y in a.year:
        n, _, yy = y.partition("=")
        YEAR_OVERRIDES[int(n)] = int(yy)
    os.makedirs(a.outdir, exist_ok=True)

    def issue_key(p):
        m = re.search(r"(\d+)", os.path.basename(p))
        return int(m.group(1)) if m else 0

    failed = 0
    issues, skips = {}, {}
    for path in sorted(a.archives, key=issue_key):
        try:
            issue, philes, skipped = read_issue(path, a.keep_blobs)
            if not philes:
                raise ValueError("no philes found")
            issues[issue], skips[issue] = philes, skipped
        except Exception as e:  # keep going, report at the end
            failed += 1
            print("phrack2epub: %s: FAILED: %s" % (path, e), file=sys.stderr)
    years = guess_years(issues)
    for issue, philes in issues.items():
        try:
            out = os.path.join(a.outdir, "Phrack %02d.epub" % issue)
            title, n = build_epub(issue, philes, years[issue], out, font, lic, bold)
            encs = collections.Counter(p.encoding for p in philes)
            print("%-22s %-18s %3d philes  %s%s" % (
                os.path.basename(out), title, n,
                ",".join("%s:%d" % kv for kv in sorted(encs.items())),
                ("  skipped: " + " ".join(skips[issue])) if skips[issue] else ""))
        except Exception as e:
            failed += 1
            print("phrack2epub: issue %d: FAILED: %s" % (issue, e), file=sys.stderr)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
