#!/usr/bin/env python3
"""Generate the kindling-reader test fixtures.

Usage: python3 -I tests/reader/make-fixtures.py OUTDIR

Writes small.epub, long.epub, notoc.epub, anchors.epub, onefile.epub, badchapter.epub,
pagebreak.epub, blanks.epub, links.epub, cover.epub, hugecover.epub, broken.epub, doc.pdf,
comic.cbz, big.cbz, hugergb.cbz, brokenpage.cbz. Standard library + PIL only, and fully deterministic: fixed
word list, fixed zip timestamps, no randomness.
"""
import io
import os
import sys
import zipfile

from PIL import Image, ImageDraw

ZIP_DATE = (1980, 1, 1, 0, 0, 0)
MISSING = object()  # make_epub: chapter file left out of the zip

WORDS = (
    "the quick brown fox jumps over a lazy dog while an extraordinarily "
    "patient reader turns the page and wonders at the incomprehensibility "
    "of long sentences that wander across the river toward distant "
    "mountains where nobody remembers which characteristically "
    "unremarkable morning began this story of uncharacteristically "
    "determined travellers and their notwithstanding companions"
).split()


def words(n, offset=0):
    """n words from the fixed list, deterministic, with sentence breaks."""
    out = []
    for i in range(n):
        w = WORDS[(i * 7 + offset) % len(WORDS)]
        if i % 12 == 0:
            w = w.capitalize()
        if i % 12 == 11 or i == n - 1:
            w += "."
        out.append(w)
    return out


def paragraphs(n, offset=0, per=120):
    ws = words(n, offset)
    paras = []
    for i in range(0, len(ws), per):
        paras.append("<p>" + " ".join(ws[i:i + per]) + "</p>")
    return "\n".join(paras)


def add(z, name, data, compress=True):
    info = zipfile.ZipInfo(name, date_time=ZIP_DATE)
    info.compress_type = zipfile.ZIP_DEFLATED if compress else zipfile.ZIP_STORED
    info.external_attr = 0o644 << 16
    if isinstance(data, str):
        data = data.encode("utf-8")
    z.writestr(info, data)


def xhtml(title, body):
    return (
        '<?xml version="1.0" encoding="utf-8"?>\n'
        '<!DOCTYPE html>\n'
        '<html xmlns="http://www.w3.org/1999/xhtml" '
        'xmlns:epub="http://www.idpf.org/2007/ops" lang="en" xml:lang="en">\n'
        "<head><title>%s</title></head>\n%s\n</html>\n" % (title, body)
    )


def href(target):
    """"ch2" -> "ch2.xhtml", "ch2#sec" -> "ch2.xhtml#sec"."""
    cid, sep, frag = target.partition("#")
    return cid + ".xhtml" + sep + frag


def make_epub(path, title, chapters, toc, page_break=False, cover_png=None,
              creator="Code Kindling"):
    """chapters: list of (id, heading or None, body_html or None).
    body None -> empty <body/>; heading None with a body -> the body HTML as
    is (no <h1>, no page_break wrapper); body MISSING -> listed in the manifest and
    spine but absent from the zip. toc: list of (label, target) or None (no
    nav/NCX); target is a chapter id, optionally with "#fragment".
    page_break: wrap each chapter's heading and body in a
    <div style="page-break-before: always"> (Gutenberg style: every chapter
    starts with a blank page).
    cover_png: PNG bytes stored as OEBPS/images/cover.png, a manifest item
    with properties="cover-image" (not in the spine). creator: dc:creator."""
    container = (
        '<?xml version="1.0" encoding="utf-8"?>\n'
        '<container version="1.0" '
        'xmlns="urn:oasis:names:tc:opendocument:xmlns:container">\n'
        '<rootfiles><rootfile full-path="OEBPS/content.opf" '
        'media-type="application/oebps-package+xml"/></rootfiles>\n'
        "</container>\n"
    )
    manifest = []
    spine = []
    for cid, _, _ in chapters:
        manifest.append(
            '<item id="%s" href="%s.xhtml" media-type="application/xhtml+xml"/>'
            % (cid, cid)
        )
        spine.append('<itemref idref="%s"/>' % cid)
    if cover_png is not None:
        manifest.append(
            '<item id="cover" href="images/cover.png" media-type="image/png" '
            'properties="cover-image"/>'
        )
    spine_attr = ""
    if toc is not None:
        manifest.append(
            '<item id="nav" href="nav.xhtml" media-type="application/xhtml+xml" '
            'properties="nav"/>'
        )
        manifest.append(
            '<item id="ncx" href="toc.ncx" media-type="application/x-dtbncx+xml"/>'
        )
        spine_attr = ' toc="ncx"'
    opf = (
        '<?xml version="1.0" encoding="utf-8"?>\n'
        '<package xmlns="http://www.idpf.org/2007/opf" version="3.0" '
        'unique-identifier="uid">\n'
        '<metadata xmlns:dc="http://purl.org/dc/elements/1.1/">\n'
        '<dc:identifier id="uid">urn:kindling:fixture:%s</dc:identifier>\n'
        "<dc:title>%s</dc:title>\n"
        "<dc:language>en</dc:language>\n"
        "<dc:creator>%s</dc:creator>\n"
        '<meta property="dcterms:modified">2026-01-01T00:00:00Z</meta>\n'
        "</metadata>\n"
        "<manifest>\n%s\n</manifest>\n"
        "<spine%s>\n%s\n</spine>\n"
        "</package>\n"
        % (
            os.path.basename(path),
            title,
            creator,
            "\n".join(manifest),
            spine_attr,
            "\n".join(spine),
        )
    )
    with zipfile.ZipFile(path, "w") as z:
        add(z, "mimetype", "application/epub+zip", compress=False)
        add(z, "META-INF/container.xml", container)
        add(z, "OEBPS/content.opf", opf)
        for cid, heading, body in chapters:
            if body is MISSING:
                continue
            if body is None:
                html = xhtml(cid, "<body/>")
            elif heading is None:
                html = xhtml(cid, "<body>\n%s\n</body>" % body)
            elif page_break:
                html = xhtml(
                    heading,
                    '<body>\n<div style="page-break-before: always">\n'
                    "<h1>%s</h1>\n%s\n</div>\n</body>" % (heading, body),
                )
            else:
                html = xhtml(
                    heading, "<body>\n<h1>%s</h1>\n%s\n</body>" % (heading, body)
                )
            add(z, "OEBPS/%s.xhtml" % cid, html)
        if cover_png is not None:
            add(z, "OEBPS/images/cover.png", cover_png, compress=False)
        if toc is not None:
            lis = "\n".join(
                '<li><a href="%s">%s</a></li>' % (href(cid), label)
                for label, cid in toc
            )
            nav = xhtml(
                "Contents",
                '<body>\n<nav epub:type="toc" id="toc"><h1>Contents</h1>\n'
                "<ol>\n%s\n</ol>\n</nav>\n</body>" % lis,
            )
            add(z, "OEBPS/nav.xhtml", nav)
            points = "\n".join(
                '<navPoint id="np%d" playOrder="%d"><navLabel><text>%s</text>'
                '</navLabel><content src="%s"/></navPoint>'
                % (i + 1, i + 1, label, href(cid))
                for i, (label, cid) in enumerate(toc)
            )
            ncx = (
                '<?xml version="1.0" encoding="utf-8"?>\n'
                '<ncx xmlns="http://www.daisy.org/z3986/2005/ncx/" version="2005-1">\n'
                '<head><meta name="dtb:uid" content="urn:kindling:fixture:%s"/></head>\n'
                "<docTitle><text>%s</text></docTitle>\n"
                "<navMap>\n%s\n</navMap>\n</ncx>\n"
                % (os.path.basename(path), title, points)
            )
            add(z, "OEBPS/toc.ncx", ncx)


def make_pdf(path):
    """Hand-written PDF 1.4: 3 Letter pages, "Page N" in Helvetica 48,
    outline First -> page 1, Third -> page 3; on page 1 an invisible link
    annotation over "Page 1" to page 3."""
    objs = {}
    # 1 catalog, 2 pages, 3 font, 4 outlines, 5/6 outline items,
    # 7.. pages (7,9,11) with contents (8,10,12)
    page_ids = [7, 9, 11]
    objs[1] = "<< /Type /Catalog /Pages 2 0 R /Outlines 4 0 R /PageMode /UseOutlines >>"
    objs[2] = "<< /Type /Pages /Kids [%s] /Count 3 >>" % " ".join(
        "%d 0 R" % p for p in page_ids
    )
    objs[3] = "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>"
    objs[4] = "<< /Type /Outlines /First 5 0 R /Last 6 0 R /Count 2 >>"
    objs[5] = (
        "<< /Title (First) /Parent 4 0 R /Next 6 0 R "
        "/Dest [7 0 R /XYZ 0 792 0] >>"
    )
    objs[6] = (
        "<< /Title (Third) /Parent 4 0 R /Prev 5 0 R "
        "/Dest [11 0 R /XYZ 0 792 0] >>"
    )
    for n, pid in enumerate(page_ids, 1):
        stream = "BT /F1 48 Tf 72 396 Td (Page %d) Tj ET\n" % n
        annots = " /Annots [13 0 R]" if n == 1 else ""
        objs[pid] = (
            "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] "
            "/Resources << /Font << /F1 3 0 R >> >> /Contents %d 0 R%s >>"
            % (pid + 1, annots)
        )
        objs[pid + 1] = "<< /Length %d >>\nstream\n%sendstream" % (len(stream), stream)
    objs[13] = (
        "<< /Type /Annot /Subtype /Link /Rect [72 380 300 450] /Border [0 0 0] "
        "/Dest [11 0 R /XYZ 0 792 0] >>"
    )
    out = io.BytesIO()
    out.write(b"%PDF-1.4\n%\xe2\xe3\xcf\xd3\n")
    offsets = {}
    for i in sorted(objs):
        offsets[i] = out.tell()
        out.write(("%d 0 obj\n%s\nendobj\n" % (i, objs[i])).encode("latin-1"))
    xref = out.tell()
    n = max(objs) + 1
    out.write(("xref\n0 %d\n" % n).encode())
    out.write(b"0000000000 65535 f \n")
    for i in range(1, n):
        out.write(("%010d 00000 n \n" % offsets[i]).encode())
    out.write(
        ("trailer\n<< /Size %d /Root 1 0 R >>\nstartxref\n%d\n%%%%EOF\n" % (n, xref)).encode()
    )
    with open(path, "wb") as f:
        f.write(out.getvalue())


def png_bytes(img):
    b = io.BytesIO()
    img.save(b, format="PNG", optimize=False)
    return b.getvalue()


def comic_page(n):
    img = Image.new("L", (600, 900), 200)
    d = ImageDraw.Draw(img)
    d.rectangle([150, 250, 450, 650], fill=0)
    # The page number as n white bars inside the block (no font needed).
    for i in range(n):
        x = 200 + i * 60
        d.rectangle([x, 350, x + 30, 550], fill=255)
    return png_bytes(img)


def make_cbz(path, pages):
    with zipfile.ZipFile(path, "w") as z:
        for name, data in pages:
            add(z, name, data, compress=False)


def main():
    if len(sys.argv) != 2:
        sys.stderr.write("usage: make-fixtures.py OUTDIR\n")
        return 2
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)
    p = lambda name: os.path.join(out, name)

    small = p("small.epub")
    make_epub(
        small,
        "Small Test Book",
        [
            ("ch1", "Chapter One", paragraphs(1200, 0)),
            ("ch2", None, None),
            ("ch3", "Chapter Three", paragraphs(1200, 5)),
        ],
        [("Chapter One", "ch1"), ("Chapter Three", "ch3")],
    )

    chapters = []
    toc = []
    for i in range(1, 41):
        cid = "ch%02d" % i
        head = "Chapter %d" % i
        chapters.append((cid, head, paragraphs(4000, i)))
        toc.append((head, cid))
    make_epub(p("long.epub"), "Long Test Book", chapters, toc)

    make_epub(
        p("notoc.epub"),
        "No TOC Test Book",
        [
            ("ch1", "First Part", paragraphs(600, 0)),
            ("ch2", "Second Part", paragraphs(600, 3)),
        ],
        None,
    )

    # Every nav/NCX link points at an #anchor (Gutenberg/ebookmaker style);
    # "deep" sits several pages into chapter 2.
    make_epub(
        p("anchors.epub"),
        "Anchors Test Book",
        [
            ("ch1", "First Part",
             '<p id="start">Opening.</p>\n' + paragraphs(600, 0)),
            ("ch2", "Second Part",
             '<p id="top">Start.</p>\n' + paragraphs(480, 2)
             + '\n<p id="deep">The deep anchor.</p>\n' + paragraphs(600, 9)),
        ],
        [("One", "ch1#start"), ("Two", "ch2#top"), ("Deep", "ch2#deep")],
    )

    # One file holding the whole book; each outline entry is an #anchor in
    # it, pages apart (listed locs all tie at {0,0}).
    make_epub(
        p("onefile.epub"),
        "One File Test Book",
        [
            ("ch1", "The Book",
             '<p id="a">Alpha begins.</p>\n' + paragraphs(600, 1)
             + '\n<p id="b">Beta begins.</p>\n' + paragraphs(600, 4)
             + '\n<p id="c">Gamma begins.</p>\n' + paragraphs(600, 7)),
        ],
        [("Alpha", "ch1#a"), ("Beta", "ch1#b"), ("Gamma", "ch1#c")],
    )

    # Chapter 2's file is missing: counting/rendering it fails; its TOC link
    # has a fragment, so resolving it needs the chapter and fails too.
    make_epub(
        p("badchapter.epub"),
        "Bad Chapter Test Book",
        [
            ("ch1", "First Part", paragraphs(600, 0)),
            ("ch2", "Second Part", MISSING),
            ("ch3", "Third Part", paragraphs(600, 3)),
        ],
        [("One", "ch1"), ("Two", "ch2#sec"), ("Three", "ch3")],
    )

    # Every chapter starts with a page break: MuPDF lays out a fully white
    # first page in each chapter (as in Gutenberg EPUBs).
    make_epub(
        p("pagebreak.epub"),
        "Page Break Test Book",
        [
            ("ch1", "First Part", paragraphs(600, 0)),
            ("ch2", "Second Part", paragraphs(600, 3)),
            ("ch3", "Third Part", paragraphs(600, 6)),
        ],
        [("One", "ch1"), ("Two", "ch2"), ("Three", "ch3")],
        page_break=True,
    )

    # Blank pages that a skip must not (or cannot fully) step over: ch2 is a
    # single blank page (a jump target), ch3 opens with three blank pages.
    pb = '<div style="page-break-before: always">%s</div>'
    nbsp = "<p>&#160;</p>"  # a line without ink
    make_epub(
        p("blanks.epub"),
        "Blank Pages Test Book",
        [
            ("ch1", "First Part", paragraphs(300, 0)),
            ("ch2", None, nbsp),
            ("ch3", None, nbsp + pb % nbsp + pb % nbsp
             + pb % "<h1>Third Part</h1>\n" + paragraphs(60, 2)),
            ("ch4", "Fourth Part", paragraphs(300, 4)),
        ],
        [("One", "ch1"), ("Two", "ch2"), ("Three", "ch3"), ("Four", "ch4")],
    )

    # The book's own contents page (Gutenberg style) as its first chapter:
    # hyperlinks to an #anchor pages into ch3, to ch2, to the web, and one
    # to a #fragment that does not exist (does not resolve: taps on it
    # must fall back to the tap zones; long enough to reach the right third).
    make_epub(
        p("links.epub"),
        "Links Test Book",
        [
            ("ch1", "Contents",
             '<p><a id="to-deep" href="ch3.xhtml#deep">The deep part</a></p>\n'
             '<p><a id="to-two" href="ch2.xhtml">Part Two</a></p>\n'
             '<p><a id="to-web" href="http://example.com/">The web</a></p>\n'
             '<p><a id="to-none" href="ch2.xhtml#no-such-note">'
             'The missing note, wide link</a></p>\n'
             + paragraphs(200, 0)),
            ("ch2", "Part Two", paragraphs(600, 3)),
            ("ch3", "Part Three",
             paragraphs(900, 5) + '\n<p id="deep">The deep anchor.</p>\n'
             + paragraphs(300, 8)),
        ],
        [("Contents", "ch1"), ("Two", "ch2"), ("Three", "ch3")],
    )

    # An OPF cover image (EPUB 3 properties="cover-image"): 300x450, flat
    # gray 0x40, so a fitted 150x200 cover is 0x40 in its middle.
    make_epub(
        p("cover.epub"),
        "Cover Test Book",
        [("ch1", "Chapter One", paragraphs(300, 0))],
        [("Chapter One", "ch1")],
        cover_png=png_bytes(Image.new("L", (300, 450), 0x40)),
        creator="Ann Author",
    )

    # A 5000x7000 RGB cover (105 MB decoded, more than the cover helper's
    # default memory cap): the helper falls back to the first page.
    huge_rgb = Image.new("RGB", (5000, 7000), (90, 120, 150))
    ImageDraw.Draw(huge_rgb).rectangle([1000, 1500, 4000, 5500], fill=(20, 20, 20))
    huge_rgb_png = png_bytes(huge_rgb)
    del huge_rgb
    make_epub(
        p("hugecover.epub"),
        "Huge Cover Test Book",
        [("ch1", "Chapter One", paragraphs(300, 0))],
        [("Chapter One", "ch1")],
        cover_png=huge_rgb_png,
    )

    with open(small, "rb") as f:
        head = f.read(3000)
    with open(p("broken.epub"), "wb") as f:
        f.write(head)

    make_pdf(p("doc.pdf"))

    comic = [("%02d.png" % n, comic_page(n)) for n in (1, 2, 3)]
    make_cbz(p("comic.cbz"), comic)

    big = Image.new("L", (4000, 6000), 220)
    ImageDraw.Draw(big).rectangle([1000, 1500, 3000, 4500], fill=0)
    make_cbz(p("big.cbz"), [("01.png", png_bytes(big))])

    # The same RGB page as a comic: no cover within the memory cap.
    make_cbz(p("hugergb.cbz"), [("01.png", huge_rgb_png)])

    broken = list(comic)
    broken[1] = (broken[1][0], broken[1][1][:200])
    make_cbz(p("brokenpage.cbz"), broken)
    return 0


if __name__ == "__main__":
    sys.exit(main())
