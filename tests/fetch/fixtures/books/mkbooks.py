#!/usr/bin/env python3
"""Writes small test books into OUTDIR (nothing binary is checked in).

    python3 mkbooks.py OUTDIR

Real types: epub.epub (mimetype first, stored), epub-late.epub (mimetype not
first), book.pdf, book.fb2 (UTF-8 BOM), comic.cbz (3 images + ComicInfo.xml),
doc.xps. Not books: html.epub (an HTML page), index.zip (a ZIP of a web page),
html.pdf (a login page that mentions %PDF-), epub-deflated.epub (mimetype
compressed), empty.bin, zipdir.cbz (only directories and ComicInfo.xml).
"""
import os
import sys
import zipfile

OPF = """<?xml version="1.0" encoding="UTF-8"?>
<package xmlns="http://www.idpf.org/2007/opf" version="2.0" unique-identifier="id">
<metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:title>Emma</dc:title>
<dc:creator>Jane Austen</dc:creator><dc:identifier id="id">test-emma</dc:identifier>
<dc:language>en</dc:language></metadata>
<manifest><item id="c1" href="c1.xhtml" media-type="application/xhtml+xml"/></manifest>
<spine><itemref idref="c1"/></spine></package>
"""
CONTAINER = """<?xml version="1.0"?>
<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container">
<rootfiles><rootfile full-path="OEBPS/content.opf" media-type="application/oebps-package+xml"/></rootfiles>
</container>
"""
CHAPTER = "<html xmlns='http://www.w3.org/1999/xhtml'><body><p>Emma Woodhouse, handsome, clever, and rich.</p></body></html>\n" * 20
PNG = bytes.fromhex("89504e470d0a1a0a0000000d4948445200000001000000010806000000"
                    "1f15c4890000000d49444154789c6360000002000154a24f5d0000000049454e44ae426082")


def epub(path, mimetype_first=True, mimetype_method=zipfile.ZIP_STORED):
    with zipfile.ZipFile(path, "w") as z:
        def mt():
            z.writestr(zipfile.ZipInfo("mimetype"), "application/epub+zip", compress_type=mimetype_method)
        if mimetype_first:
            mt()
        z.writestr("META-INF/container.xml", CONTAINER, compress_type=zipfile.ZIP_DEFLATED)
        if not mimetype_first:
            mt()
        z.writestr("OEBPS/content.opf", OPF, compress_type=zipfile.ZIP_DEFLATED)
        z.writestr("OEBPS/c1.xhtml", CHAPTER, compress_type=zipfile.ZIP_DEFLATED)


def main():
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)
    p = lambda n: os.path.join(out, n)
    epub(p("epub.epub"))
    epub(p("epub-late.epub"), mimetype_first=False)
    epub(p("epub-deflated.epub"), mimetype_method=zipfile.ZIP_DEFLATED)
    with open(p("book.pdf"), "wb") as f:
        f.write(b"%PDF-1.4\n%\xe2\xe3\xcf\xd3\n1 0 obj\n<< /Type /Catalog >>\nendobj\ntrailer\n<< /Root 1 0 R >>\n%%EOF\n")
    with open(p("book.fb2"), "wb") as f:
        f.write(b"\xef\xbb\xbf<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
                b"<FictionBook xmlns=\"http://www.gribuser.ru/xml/fictionbook/2.0\">"
                b"<description><title-info><book-title>Emma</book-title></title-info></description>"
                b"<body><section><p>Emma Woodhouse.</p></section></body></FictionBook>\n")
    with zipfile.ZipFile(p("comic.cbz"), "w") as z:
        for n in ("pages/p1.png", "pages/p2.PNG", "pages/p3.jpeg"):
            z.writestr(n, PNG)
        z.writestr("ComicInfo.xml", "<ComicInfo><Title>T</Title></ComicInfo>")
    with zipfile.ZipFile(p("zipdir.cbz"), "w") as z:
        z.writestr("pages/", "")
        z.writestr("ComicInfo.xml", "<ComicInfo/>")
    with zipfile.ZipFile(p("doc.xps"), "w") as z:
        z.writestr("[Content_Types].xml", "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"/>")
        z.writestr("_rels/.rels", "<Relationships/>")
        z.writestr("FixedDocSeq.fdseq", "<FixedDocumentSequence/>")
    with open(p("html.epub"), "wb") as f:
        f.write(b"<!DOCTYPE html><html><head><title>Error</title></head><body>Not found</body></html>\n")
    with zipfile.ZipFile(p("index.zip"), "w") as z:
        z.writestr("index.html", "<html><body>hi</body></html>")
    with open(p("html.pdf"), "wb") as f:
        f.write(b"<html><body>Please log in to download %PDF-1.4 files</body></html>\n")
    open(p("empty.bin"), "wb").close()


if __name__ == "__main__":
    main()
