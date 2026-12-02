#!/usr/bin/env python3
"""Convert downloaded e-zine issues (manifest.json + raw article files) into
one EPUB 3 book per issue for kindling-reader.

    python3 -I tools/zines/zine2epub.py -o OUTDIR DL/<slug> [DL/<slug2> ...]

Writes OUTDIR/<zine name>/<Name> <number>.epub. "text" articles are kept
verbatim in <pre> (the same rules as tools/phrack/phrack2epub.py, whose
helpers this imports); "html" articles are parsed and rebuilt from a small
whitelist of tags as well-formed XHTML. Input is untrusted: files are only
read (never run), paths are confined to the zine directory, and output only
goes below OUTDIR.

Python 3 stdlib only, plus Pillow for the cover.
"""

import argparse
import codecs
import html
import html.parser
import io
import json
import os
import random
import re
import sys
import time
import uuid
import zipfile

sys.dont_write_bytecode = True   # no __pycache__ in tools/phrack
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "phrack"))
import phrack2epub as P  # noqa: E402  (decode/clean_text/elide_blobs/... shared with Phrack)

MAX_FILE = 32 << 20       # refuse absurd article files
MAX_MANIFEST = 8 << 20
MAX_DEPTH = 48            # ignore HTML nesting deeper than this
SPLIT_BYTES = P.SPLIT_BYTES
WRAP_COLS = P.WRAP_COLS

# Same pre rules as Phrack (README "Font size"), plus a little for HTML prose.
CSS = P.CSS.replace("PhrackMono", "ZineMono") + """\
pre code, pre b, pre i, pre em, pre strong { font-family: "ZineMono", monospace; font-size: 14px; }
pre.html { margin: 0.6em 0; }
code { font-family: "ZineMono", monospace; }
h1, h3, h4, h5, h6 { font-size: 0.8em; margin: 0.8em 0 0.3em 0; }
blockquote { margin: 0.5em 1.2em; }
table { border-collapse: collapse; margin: 0.5em 0; }
td, th { border: 1px solid #888; padding: 0.15em 0.3em; vertical-align: top; }
hr { border: 0; border-top: 1px solid #000; margin: 0.8em 0; }
"""

WARN = []


def warn(msg):
    WARN.append(msg)
    print("zine2epub: warning: %s" % msg, file=sys.stderr)


# ---- names and paths -----------------------------------------------------------

VFAT_BAD = re.compile(r'[:*?"<>|\\/\x00-\x1f\x7f]')


def safe_name(s, fallback="zine"):
    """A single path component that vfat accepts and that cannot escape."""
    s = VFAT_BAD.sub("_", s or "")
    s = re.sub(r"\s+", " ", s).strip().strip(". ")
    if not s or set(s) <= {"."}:
        s = fallback
    return s[:120]


def confined(base, rel):
    """Path of `rel` below `base`, or None if it is absolute, has '..' or a
    symlink leading outside base."""
    if not isinstance(rel, str) or not rel or "\x00" in rel:
        return None
    rel = rel.replace("\\", "/")
    if rel.startswith("/") or any(p == ".." for p in rel.split("/")):
        return None
    full = os.path.realpath(os.path.join(base, rel))
    root = os.path.realpath(base)
    if os.path.commonpath([full, root]) != root:
        return None
    return full


def read_capped(path):
    with open(path, "rb") as f:
        data = f.read(MAX_FILE + 1)
    if len(data) > MAX_FILE:
        raise ValueError("larger than %d MB" % (MAX_FILE >> 20))
    return data


# ---- text articles ----------------------------------------------------------------

def text_article(raw, where, keep_blobs):
    text, enc = P.decode(raw)
    body = P.clean_text(text).strip("\n")
    if not keep_blobs:
        body = P.elide_blobs(body, where)
    return body, enc


def text_chunks(body):
    """Body XHTML fragments (one per output file) for a text article."""
    out = []
    for part in P.split_text(body):
        part = "\n".join(P.break_long_tokens(ln) for ln in part.split("\n"))
        out.append("<pre>%s\n</pre>\n" % P.esc(part))
    return out


# ---- HTML articles ----------------------------------------------------------------

META_CHARSET = re.compile(rb"""<meta[^>]+charset\s*=\s*["']?\s*([A-Za-z0-9_.:-]+)""", re.I)


def decode_html(raw):
    """UTF-8 if valid, else a declared <meta charset> if it decodes cleanly,
    else the Phrack CP437/cp1252 heuristic."""
    try:
        return raw.decode("utf-8"), "utf-8"
    except UnicodeDecodeError:
        pass
    m = META_CHARSET.search(raw[:4096])
    if m:
        name = m.group(1).decode("ascii", "replace").lower()
        if name not in ("utf-8", "utf8"):
            try:
                codecs.lookup(name)
                return raw.decode(name), name
            except (LookupError, UnicodeDecodeError):
                pass
    return P.decode(raw)


def clean_html_source(s):
    """Line ends, ANSI codes and characters illegal in XML; C0 controls become
    CP437 glyphs like in text articles. Tabs stay (expanded inside <pre>)."""
    s = s.replace("\r\n", "\n").replace("\r", "\n")
    s = P.ANSI_RE.sub("", s).replace("\x0c", "\n").rstrip("\x1a\x00")
    return "".join(_xml_char(ch) for ch in s)


def _xml_char(ch):
    o = ord(ch)
    if ch in "\n\t":
        return ch
    if o < 0x20:
        return P.CP437_C0[o] if o else ""
    if o == 0x7F or 0x80 <= o <= 0x9F:
        return ""
    if 0xD800 <= o <= 0xDFFF or o in (0xFFFE, 0xFFFF):
        return "\ufffd"
    return ch


# Output tag for each accepted input tag.
TAG_MAP = {
    "p": "p", "br": "br", "hr": "hr", "pre": "pre", "xmp": "pre", "listing": "pre",
    "plaintext": "pre", "code": "code", "tt": "code", "kbd": "code", "samp": "code",
    "b": "b", "strong": "strong", "i": "i", "em": "em", "cite": "i", "var": "i",
    "u": "i", "ul": "ul", "ol": "ol", "li": "li", "blockquote": "blockquote",
    "table": "table", "tr": "tr", "td": "td", "th": "th", "a": "a",
    "div": "div", "center": "div", "section": "div", "article": "div", "main": "div",
    "dl": "div", "dt": "p", "dd": "blockquote", "sub": "sub", "sup": "sup",
}
for _n in range(1, 7):
    TAG_MAP["h%d" % _n] = "h%d" % _n
# Dropped together with everything inside them.
DROP_CONTENT = {"script", "style", "iframe", "frame", "frameset", "object", "embed",
                "applet", "form", "select", "textarea", "button", "head", "title",
                "noscript", "svg", "math", "template", "noembed", "noframes", "map"}
VOID = {"br", "hr"}
BLOCK = {"p", "pre", "ul", "ol", "li", "blockquote", "table", "tr", "td", "th", "div",
         "h1", "h2", "h3", "h4", "h5", "h6", "hr"}
HEADINGS = {"h1", "h2", "h3", "h4", "h5", "h6"}
SAFE_HREF = re.compile(r"(?:https?|ftp|gopher|mailto):", re.I)


class Sanitizer(html.parser.HTMLParser):
    """Rebuild untrusted HTML from a whitelist into well-formed XHTML body
    fragments, split into chunks of roughly SPLIT_BYTES (closing and
    reopening the open elements at each split)."""

    def __init__(self, where, keep_blobs):
        super().__init__(convert_charrefs=True)
        self.where, self.keep_blobs = where, keep_blobs
        self.stack = []          # [(out tag, attr string)]
        self.drop = []           # open DROP_CONTENT tags
        self.chunks, self.cur, self.size = [], [], 0
        self.col = 0             # column inside <pre>
        self.pre_fresh = False   # nothing written yet in the current <pre>

    # -- output helpers
    def emit(self, s):
        self.cur.append(s)
        self.size += len(s)

    def in_pre(self):
        return any(t == "pre" for t, _ in self.stack)

    def maybe_split(self):
        if self.size < SPLIT_BYTES:
            return
        self.emit("".join("</%s>" % t for t, _ in reversed(self.stack)))
        self.chunks.append("".join(self.cur))
        self.cur, self.size = [], 0
        self.emit("".join("<%s%s>" % (t, a) for t, a in self.stack))

    def close_to(self, i):
        while len(self.stack) > i:
            t, _ = self.stack.pop()
            self.emit("</%s>" % t)

    def close_tag(self, tag, stop=()):
        """Close the innermost open `tag` (and what is inside it), unless one
        of `stop` is nearer."""
        for i in range(len(self.stack) - 1, -1, -1):
            t = self.stack[i][0]
            if t == tag:
                self.close_to(i)
                return True
            if t in stop:
                return False
        return False

    # -- parser callbacks
    def handle_starttag(self, tag, attrs):
        if self.drop:
            if tag in DROP_CONTENT:
                self.drop.append(tag)
            return
        if tag in DROP_CONTENT:
            self.drop.append(tag)
            return
        if tag == "img":
            alt = dict(attrs).get("alt") or ""
            alt = re.sub(r"\s+", " ", alt).strip()
            if alt:
                self.handle_data("[%s]" % alt[:200])
            return
        out = TAG_MAP.get(tag)
        if not out:
            return               # unknown / presentational (font, span, ...): keep content only
        # implicit closes, as browsers do
        if out in BLOCK:
            self.close_tag("p", stop=("pre", "td", "th", "li", "blockquote", "div"))
        if out in HEADINGS:
            for h in HEADINGS:
                self.close_tag(h, stop=("pre", "td", "th", "li"))
        if out == "li":
            self.close_tag("li", stop=("ul", "ol"))
        if out in ("td", "th"):
            self.close_tag("td", stop=("tr", "table"))
            self.close_tag("th", stop=("tr", "table"))
        if out == "tr":
            self.close_tag("tr", stop=("table",))
        if out == "a":
            self.close_tag("a")
        attr = ""
        if out == "a":
            href = (dict(attrs).get("href") or "").strip()
            if not (SAFE_HREF.match(href) and len(href) < 2000):
                return           # anchors, javascript:, relative links: text only
            attr = ' href="%s"' % P.esc(href)
        elif out in ("td", "th"):
            for k in ("colspan", "rowspan"):
                v = dict(attrs).get(k) or ""
                if v.isdigit() and 1 <= int(v) <= 50:
                    attr += ' %s="%s"' % (k, v)
        elif out == "pre":
            attr = ' class="html"'
        if out in VOID:
            self.emit("<%s/>" % out)
            if out == "br":
                self.col = 0
            return
        if len(self.stack) >= MAX_DEPTH:
            return
        if out == "pre":
            self.col = 0
            self.pre_fresh = True
        self.stack.append((out, attr))
        self.emit("<%s%s>" % (out, attr))

    def handle_startendtag(self, tag, attrs):
        if tag in DROP_CONTENT:
            return              # <script/> etc: nothing to drop
        self.handle_starttag(tag, attrs)
        out = TAG_MAP.get(tag)
        if out and out not in VOID and not self.drop:
            self.close_tag(out)

    def handle_endtag(self, tag):
        if self.drop:
            if tag in self.drop:
                while self.drop and self.drop.pop() != tag:
                    pass
            return
        out = TAG_MAP.get(tag)
        if not out or out in VOID:
            if tag == "br":
                self.handle_starttag("br", [])
            return
        if out in HEADINGS:
            for h in HEADINGS:
                if self.close_tag(h, stop=("pre", "td", "th", "li")):
                    break
        elif self.close_tag(out):
            pass
        if out in BLOCK and not self.in_pre():
            self.maybe_split()

    def handle_data(self, data):
        if self.drop or not data:
            return
        if self.in_pre():
            if self.pre_fresh and data.startswith("\n"):
                data = data[1:]  # HTML drops the newline right after <pre>
            self.pre_fresh = False
            if not self.keep_blobs:
                data = P.elide_blobs(data, self.where)
            lines = data.split("\n")
            out = []
            for i, ln in enumerate(lines):
                if i:
                    self.col = 0
                if "\t" in ln:
                    ln = (" " * self.col + ln).expandtabs(8)[self.col:]
                out.append(P.break_long_tokens(ln))
                self.col += len(ln)
            text = "\n".join(out)
            if self.size + len(text) < SPLIT_BYTES:
                self.emit(P.esc(text))
                return
            # long <pre> run: split like phrack's split_text, at a blank line
            # once over the limit, at any line once 1.5x over
            lines = text.split("\n")
            for i, ln in enumerate(lines):
                last = i == len(lines) - 1
                self.emit(P.esc(ln if last else ln + "\n"))
                if not last and (self.size >= SPLIT_BYTES * 1.5
                                 or (self.size >= SPLIT_BYTES and not ln.strip())):
                    self.maybe_split()
        else:
            self.emit(P.esc(data))
            if self.size >= SPLIT_BYTES * 2 and not self.stack:
                self.maybe_split()

    def handle_comment(self, data):
        pass

    def handle_decl(self, decl):
        pass

    def handle_pi(self, data):
        pass

    def unknown_decl(self, data):
        pass

    def result(self):
        self.close()
        self.close_to(0)
        if self.cur:
            self.chunks.append("".join(self.cur))
        return [c for c in self.chunks if c.strip()] or [""]


def html_chunks(raw, where, keep_blobs):
    text, enc = decode_html(raw)
    s = Sanitizer(where, keep_blobs)
    s.feed(clean_html_source(text))
    return s.result(), enc


def html_title(raw):
    m = re.search(rb"<title[^>]*>(.*?)</title", raw[:65536], re.I | re.S)
    if not m:
        return ""
    t = html.unescape(decode_html(m.group(1))[0])
    return P.tidy_title("".join(_xml_char(c) for c in t))[:100]


# ---- manifest -------------------------------------------------------------------

def _str(v, limit=300):
    if v is None:
        return ""
    if isinstance(v, (int, float)) and not isinstance(v, bool):
        v = str(v)
    if not isinstance(v, str):
        return ""
    v = "".join(_xml_char(c) for c in v)
    return re.sub(r"\s+", " ", v).strip()[:limit]


def _year(v):
    try:
        y = int(v)
    except (TypeError, ValueError):
        return None
    return y if 1970 <= y <= time.gmtime().tm_year + 1 else None


def load_manifest(zdir):
    path = os.path.join(zdir, "manifest.json")
    with open(path, "rb") as f:
        data = f.read(MAX_MANIFEST + 1)
    if len(data) > MAX_MANIFEST:
        raise ValueError("manifest.json too large")
    m = json.loads(data.decode("utf-8"))
    if not isinstance(m, dict) or not isinstance(m.get("issues"), list):
        raise ValueError("manifest.json: no issues list")
    return m


def issue_names(issues, name):
    """File names '<Name> <number>.epub', numeric numbers zero-padded to the
    widest numeric one, made vfat-safe and unique."""
    nums = [_str(i.get("number"), 40) for i in issues]
    width = max([len(n.lstrip("0") or "0") for n in nums if n.isdigit()] or [0])
    seen, out = set(), []
    for k, n in enumerate(nums):
        if n.isdigit():
            n = str(int(n)).zfill(width)
        base = safe_name("%s %s" % (name, n) if n else "%s %d" % (name, k + 1))
        cand, j = base, 2
        while cand.lower() in seen:
            cand = "%s (%d)" % (base, j)
            j += 1
        seen.add(cand.lower())
        out.append(cand + ".epub")
    return out


# ---- cover ----------------------------------------------------------------------

def fit_font(d, text, path, start, max_w, min_size=18):
    from PIL import ImageFont
    size = start
    while True:
        f = ImageFont.truetype(path, size)
        if d.textlength(text, font=f) <= max_w or size <= min_size:
            return f
        size -= 4


def make_cover(name, number, year, narticles, mono, mono_bold, seed, size=(600, 800)):
    from PIL import Image, ImageDraw, ImageFont
    W, H = size
    img = Image.new("L", size, 0)
    d = ImageDraw.Draw(img)
    rnd = random.Random(seed)

    # faint background of CP437 shade / box glyphs, BBS style
    bg = ImageFont.truetype(mono, 13)
    cw = bg.getlength("0")
    glyphs = "░▒▓│┤╡╢╖╕╣║╗╝╜╛┐└┴┬├─┼╞╟╚╔╩╦╠═╬"
    for y in range(4, H, 17):
        line = "".join(rnd.choice(glyphs) for _ in range(int(W / cw) + 1))
        d.text((4, y), line, fill=34, font=bg)

    # zine name: cell-art banner when short, plain big text otherwise
    bw = 520
    up = name.upper()
    if len(up) <= 8:
        bb = ImageFont.truetype(mono_bold, 15).getbbox(up)   # what pixel_banner renders
        bh = (bb[3] - bb[1]) * bw / max(1, bb[2] - bb[0])
        d.rectangle(((W - bw) / 2 - 16, 54, (W + bw) / 2 + 16, 86 + bh), fill=0)
        y = P.pixel_banner(d, up, mono_bold, (W - bw) / 2, 70, bw)
    else:
        words, lines = name.split(), []
        for w in words:              # wrap to at most ~16 chars a line
            if lines and len(lines[-1]) + 1 + len(w) <= 16:
                lines[-1] += " " + w
            else:
                lines.append(w)
        lines = lines[:4]
        y = 70
        for ln in lines:
            f = fit_font(d, ln, mono_bold, 64, bw)
            bb = d.textbbox((0, 0), ln, font=f)
            lw, lh = bb[2] - bb[0], bb[3] - bb[1]
            d.rectangle(((W - lw) / 2 - 10, y - 8, (W + lw) / 2 + 10, y + lh + 10), fill=0)
            d.text(((W - lw) / 2 - bb[0], y - bb[1]), ln, fill=255, font=f)
            y += lh + 22
    y = max(y, 230)

    # issue number, large, boxed
    s = "#" + number if number.isdigit() else number
    f = fit_font(d, s, mono_bold, 190, W - 120, 40)
    bb = d.textbbox((0, 0), s, font=f)
    nw, nh = bb[2] - bb[0], bb[3] - bb[1]
    ny = max(y + 70, 330)
    d.rectangle(((W - nw) / 2 - 24, ny - 18, (W + nw) / 2 + 24, ny + nh + 22), fill=0, outline=255, width=4)
    d.text(((W - nw) / 2 - bb[0], ny - bb[1]), s, fill=255, font=f)

    info = ImageFont.truetype(mono, 30)
    lines = (["[ %d ]" % year] if year else []) + ["%d article%s" % (narticles, "" if narticles == 1 else "s")]
    y = ny + nh + 64
    for ln in lines:
        lw = info.getlength(ln)
        d.rectangle(((W - lw) / 2 - 8, y - 4, (W + lw) / 2 + 8, y + 36), fill=0)
        d.text(((W - lw) / 2, y), ln, fill=235, font=info)
        y += 46

    prompt = ImageFont.truetype(mono, 20)
    p = "C:\\ZINES> type %s.nfo_" % re.sub(r"[^A-Za-z0-9]", "", name)[:8].upper()
    d.rectangle((0, H - 46, W, H), fill=0)
    d.text((18, H - 36), p, fill=255, font=prompt)
    d.rectangle((0, 0, W - 1, H - 1), outline=255, width=3)

    buf = io.BytesIO()
    img.save(buf, "PNG", optimize=True)
    return buf.getvalue()


# ---- EPUB -----------------------------------------------------------------------

def chapter_doc(title, heading, byline, body):
    out = [P.XHTML_HEAD.format(title=P.esc(title)), "<body>\n"]
    if heading:
        out.append('<h2 id="top">%s</h2>\n' % P.esc(heading))
        out.append('<h3 class="by">%s</h3>\n' % P.esc(byline))
    out.append(body)
    out.append("</body>\n</html>\n")
    return "".join(out).encode("utf-8")


def build_epub(z, iss, chapters, out_path, fonts):
    """chapters: [(title, author, [body chunks])]."""
    font, lic, bold = fonts
    year = iss["year"]
    book_title = iss["title"] + (" (%d)" % year if year else "")
    book_id = "urn:uuid:%s" % uuid.uuid5(uuid.NAMESPACE_URL, "zine:%s:%s" % (z["slug"], iss["number"]))
    modified = time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())

    files, spine, toc = [], [], []
    cover_png = make_cover(z["name"], iss["number"], year, len(chapters), font, bold,
                           "%s/%s" % (z["slug"], iss["number"]))
    files.append(("OEBPS/cover.png", cover_png, "image/png", "cover-img", "cover-image"))
    cover_x = (P.XHTML_HEAD.format(title=P.esc(book_title)).replace(
        '<link rel="stylesheet" type="text/css" href="style.css"/>\n',
        '<style>body{margin:0;padding:0;text-align:center}img{width:100%}</style>\n')
        + '<body><div><img src="cover.png" alt="%s"/></div></body>\n</html>\n' % P.esc(book_title))
    files.append(("OEBPS/cover.xhtml", cover_x.encode(), "application/xhtml+xml", "cover", None))
    spine.append("cover")

    for n, (title, author, chunks) in enumerate(chapters, 1):
        byline = "%s %s · article %d" % (z["name"], iss["number"], n) + (" · by %s" % author if author else "")
        for i, body in enumerate(chunks):
            name = "a%03d%s.xhtml" % (n, "" if i == 0 else "-%d" % (i + 1))
            mid = "a%03d%s" % (n, "" if i == 0 else "_%d" % (i + 1))
            t = title if len(chunks) == 1 else "%s (%d/%d)" % (title, i + 1, len(chunks))
            files.append(("OEBPS/" + name, chapter_doc(t, title if i == 0 else None, byline, body),
                          "application/xhtml+xml", mid, None))
            spine.append(mid)
            if i == 0:
                toc.append(("%d. %s" % (n, title), name))

    nav = [P.XHTML_HEAD.format(title="Contents"),
           '<body>\n<nav epub:type="toc" id="toc">\n<h1>Contents</h1>\n<ol>\n']
    for t, h in toc:
        nav.append('<li><a href="%s">%s</a></li>\n' % (P.esc(h), P.esc(t)))
    nav.append("</ol>\n</nav>\n</body>\n</html>\n")
    files.append(("OEBPS/nav.xhtml", "".join(nav).encode(), "application/xhtml+xml", "nav", "nav"))

    ncx = ['<?xml version="1.0" encoding="utf-8"?>\n'
           '<ncx xmlns="http://www.daisy.org/z3986/2005/ncx/" version="2005-1">\n'
           '<head><meta name="dtb:uid" content="%s"/><meta name="dtb:depth" content="1"/>'
           '<meta name="dtb:totalPageCount" content="0"/><meta name="dtb:maxPageNumber" content="0"/></head>\n'
           '<docTitle><text>%s</text></docTitle>\n<navMap>\n' % (P.esc(book_id), P.esc(book_title))]
    for i, (t, h) in enumerate(toc, 1):
        ncx.append('<navPoint id="np%d" playOrder="%d"><navLabel><text>%s</text></navLabel>'
                   '<content src="%s"/></navPoint>\n' % (i, i, P.esc(t), P.esc(h)))
    ncx.append("</navMap>\n</ncx>\n")
    files.append(("OEBPS/toc.ncx", "".join(ncx).encode(), "application/x-dtbncx+xml", "ncx", None))

    files.append(("OEBPS/style.css", CSS.encode(), "text/css", "css", None))
    with open(font, "rb") as f:
        files.append(("OEBPS/fonts/DejaVuSansMono.ttf", f.read(), "font/ttf", "font", None))
    if lic:
        with open(lic, "rb") as f:
            files.append(("OEBPS/fonts/DejaVu-LICENSE.txt", f.read(), "text/plain", "fontlic", None))

    manifest = ['<item id="%s" href="%s" media-type="%s"%s/>' % (
        mid, P.esc(name[len("OEBPS/"):]), mt, ' properties="%s"' % props if props else "")
        for name, _, mt, mid, props in files]
    opf = """<?xml version="1.0" encoding="utf-8"?>
<package xmlns="http://www.idpf.org/2007/opf" version="3.0" unique-identifier="bookid" xml:lang="en">
<metadata xmlns:dc="http://purl.org/dc/elements/1.1/">
<dc:identifier id="bookid">{id}</dc:identifier>
<dc:title>{title}</dc:title>
<dc:creator>{name}</dc:creator>
<dc:publisher>{name}</dc:publisher>
<dc:language>en</dc:language>
{date}{source}<meta property="belongs-to-collection" id="series">{name}</meta>
<meta refines="#series" property="collection-type">series</meta>
<meta refines="#series" property="group-position">{pos}</meta>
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
""".format(id=P.esc(book_id), title=P.esc(book_title), name=P.esc(z["name"]), pos=iss["pos"],
           mod=modified, date="<dc:date>%d</dc:date>\n" % year if year else "",
           source="<dc:source>%s</dc:source>\n" % P.esc(iss["source"]) if iss["source"] else "",
           manifest="\n".join(manifest),
           spine="\n".join('<itemref idref="%s"/>' % s for s in spine))

    container = ('<?xml version="1.0" encoding="utf-8"?>\n'
                 '<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container">\n'
                 '<rootfiles><rootfile full-path="OEBPS/content.opf" media-type="application/oebps-package+xml"/>'
                 '</rootfiles>\n</container>\n')

    tmp = out_path + ".part"
    try:
        with zipfile.ZipFile(tmp, "w") as zf:
            zf.writestr(zipfile.ZipInfo("mimetype"), "application/epub+zip", compress_type=zipfile.ZIP_STORED)
            zf.writestr("META-INF/container.xml", container, compress_type=zipfile.ZIP_DEFLATED)
            zf.writestr("OEBPS/content.opf", opf, compress_type=zipfile.ZIP_DEFLATED)
            for name, data, mt, _, _ in files:
                zf.writestr(name, data, compress_type=zipfile.ZIP_STORED if mt == "image/png" else zipfile.ZIP_DEFLATED)
        os.replace(tmp, out_path)
    finally:
        if os.path.exists(tmp):
            os.unlink(tmp)
    return book_title, len(toc)


# ---- driver ---------------------------------------------------------------------

def read_articles(zdir, iss_raw, label, keep_blobs):
    chapters, encs = [], {}
    arts = iss_raw.get("articles")
    if not isinstance(arts, list):
        arts = []
    for k, a in enumerate(arts, 1):
        if not isinstance(a, dict):
            warn("%s: article %d: not an object, skipped" % (label, k))
            continue
        rel = a.get("file")
        path = confined(zdir, rel)
        if not path:
            warn("%s: article %d: unsafe or missing path %r, skipped" % (label, k, rel))
            continue
        if not os.path.isfile(path):
            warn("%s: %s: file missing, skipped" % (label, rel))
            continue
        try:
            raw = read_capped(path)
        except (OSError, ValueError) as e:
            warn("%s: %s: %s, skipped" % (label, rel, e))
            continue
        if not raw.strip():
            warn("%s: %s: empty, skipped" % (label, rel))
            continue
        fmt = _str(a.get("format"), 10).lower() or "text"
        src = _str(iss_raw.get("source"), 2000) or os.path.basename(zdir)
        where = "%s, file %s" % (src, rel)
        title = _str(a.get("title"), 200)
        if fmt == "html":
            chunks, enc = html_chunks(raw, where, keep_blobs)
            title = title or html_title(raw)
        else:
            if fmt != "text":
                warn("%s: %s: unknown format %r, treated as text" % (label, rel, fmt))
            body, enc = text_article(raw, where, keep_blobs)
            if not body.strip():
                warn("%s: %s: no text after cleanup, skipped" % (label, rel))
                continue
            chunks = text_chunks(body)
            title = title or P.guess_title(body)
        title = title or os.path.basename(rel)
        chapters.append((title, _str(a.get("author"), 200), chunks))
        encs[enc] = encs.get(enc, 0) + 1
    return chapters, encs


def convert_zine(zdir, outdir, fonts, keep_blobs):
    """Returns (books written, failures)."""
    m = load_manifest(zdir)
    slug = _str(m.get("slug"), 80) or os.path.basename(os.path.normpath(zdir))
    name = _str(m.get("name"), 80) or slug
    z = {"slug": slug, "name": name}
    folder = os.path.join(outdir, safe_name(name, safe_name(slug)))
    if os.path.commonpath([os.path.realpath(folder), os.path.realpath(outdir)]) != os.path.realpath(outdir):
        raise ValueError("output folder escapes OUTDIR")
    raw_issues = [i for i in m["issues"] if isinstance(i, dict)]

    def sort_key(ix):
        i = ix[1]
        s = i.get("sort")
        try:
            return (0, float(s), ix[0])
        except (TypeError, ValueError):
            return (1, 0.0, ix[0])
    order = [i for _, i in sorted(enumerate(raw_issues), key=sort_key)]
    names = issue_names(order, name)
    os.makedirs(folder, exist_ok=True)
    ok = failed = 0
    for pos, (iss_raw, fname) in enumerate(zip(order, names), 1):
        number = _str(iss_raw.get("number"), 40) or str(pos)
        label = "%s %s" % (name, number)
        try:
            sort = iss_raw.get("sort")
            iss = {"number": number, "year": _year(iss_raw.get("year")),
                   "title": _str(iss_raw.get("title"), 200) or label,
                   "source": _str(iss_raw.get("source"), 2000),
                   "pos": sort if isinstance(sort, int) and not isinstance(sort, bool) and sort >= 0 else pos}
            chapters, encs = read_articles(zdir, iss_raw, label, keep_blobs)
            if not chapters:
                raise ValueError("no readable articles")
            out = os.path.join(folder, fname)
            title, n = build_epub(z, iss, chapters, out, fonts)
            print("%-34s %-30s %3d articles  %s" % (
                os.path.join(os.path.basename(folder), fname), title, n,
                ",".join("%s:%d" % kv for kv in sorted(encs.items()))))
            ok += 1
        except Exception as e:  # one bad issue never stops the rest
            failed += 1
            print("zine2epub: %s: FAILED: %s: %s" % (label, type(e).__name__, e), file=sys.stderr)
    return ok, failed


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("zines", nargs="+", help="DL/<slug> directories with a manifest.json")
    ap.add_argument("-o", "--outdir", required=True)
    ap.add_argument("--font", help="DejaVuSansMono.ttf (default: search system fonts)")
    ap.add_argument("--font-bold", help="DejaVuSansMono-Bold.ttf, cover only")
    ap.add_argument("--font-license", help="DejaVu license text to embed")
    ap.add_argument("--keep-blobs", action="store_true",
                    help="keep long uuencoded/base64 runs instead of eliding them")
    a = ap.parse_args(argv)

    font = P.find_file(P.FONT_CANDIDATES, a.font)
    if not font:
        sys.exit("zine2epub: DejaVuSansMono.ttf not found, pass --font")
    fonts = (font, P.find_file(P.FONT_LICENSE_CANDIDATES, a.font_license),
             P.find_file(P.BOLD_FONT_CANDIDATES, a.font_bold) or font)
    os.makedirs(a.outdir, exist_ok=True)

    books = failed = 0
    for zdir in a.zines:
        try:
            ok, bad = convert_zine(zdir, a.outdir, fonts, a.keep_blobs)
            books += ok
            failed += bad
        except Exception as e:
            failed += 1
            print("zine2epub: %s: FAILED: %s: %s" % (zdir, type(e).__name__, e), file=sys.stderr)
    print("%d book(s), %d failure(s), %d warning(s)" % (books, failed, len(WARN)))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
