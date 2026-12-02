# Phrack shelf

Turns the official Phrack archives into one EPUB per issue for the `phrack`
shelf (`documents/phrack/` on the device). The books open in
kindling-reader. Archives and generated EPUBs are **not** committed.

## Usage

```sh
tools/phrack/fetch.sh /tmp/phrack/dl                  # all issues, sequential, 2 s apart
python3 -I tools/phrack/phrack2epub.py -o /tmp/phrack/out /tmp/phrack/dl/phrack*.tar.gz
python3 -I tools/phrack/validate.py /tmp/phrack/out   # zip/OPF/nav/XHTML checks
```

- `fetch.sh DEST [FIRST] [LAST]`: LAST defaults to the newest issue listed in
  the archive index. It skips files that are already there, sends a generic
  User-Agent and sleeps `$PHRACK_DELAY` seconds (2 by default) between
  requests. It never extracts or runs anything.
- `phrack2epub.py` reads the tarballs in memory with `tarfile`; nothing is
  extracted to disk. Use `python3 -I` and keep the download dir outside the
  repo, because the archives are untrusted data. Needs Python 3 and Pillow
  (Pillow is only used for the cover). Options: `--font`, `--font-bold` and
  `--font-license` (DejaVu files, found under /usr/share/fonts by default),
  `--year N=YYYY` to override a release year, and `--keep-blobs` (see below).
- Output: `Phrack 01.epub` … `Phrack 73.epub`, about 30 MB in all. Each book
  embeds the 330 KB font.

## Sources

`https://archives.phrack.org/tgz/phrackN.tar.gz`. `https://phrack.org/archives/tgz/…`
301-redirects there. The index at `https://archives.phrack.org/tgz/` listed
issues 1–73 on 2026-12-02. Each tarball holds `N.txt`, one per phile. Every
file is UTF-8 with a small front matter:

```
---
title: Hacking SAM - A Description Of The Dial-Up Security System
author: Spitfire Hacker
---
```

The converter takes chapter titles and authors from that header. If the
header is missing, it falls back to the first text line.

## What the EPUBs contain

- EPUB 3 with an NCX, which is what MuPDF 1.22 builds the outline from (the
  reader's Contents menu). `nav.xhtml` is there for spec compliance.
  MuPDF 1.22 prints a harmless "unknown epub version: 3.0" warning.
- `dc:title` "Phrack #N (YYYY)", `dc:creator` "Phrack Staff", `en`, plus a
  series meta. A generated 600×800 grayscale PNG cover is marked both
  `properties="cover-image"` and with `<meta name="cover">`. The launcher's
  cover code accepts either.
- Chapters: the cover page, then one XHTML file per phile. The heading and
  "Phile N · by Author" come from the front matter, and the body is the phile
  verbatim in `<pre>`. Philes over 160 KB are split at blank lines into
  several files, so MuPDF on the Kindle lays out smaller chapters. Only the
  first part gets a Contents entry.
- Text cleanup: CRLF/CR becomes LF, ANSI colour escapes are removed, a form
  feed becomes a newline, and a trailing ^Z is dropped. The other C0 controls
  become their CP437 glyphs, which is what a PC showed. Tabs are expanded to
  8 columns and characters illegal in XML are removed. All text is
  HTML-escaped. Any non-UTF-8 input is decoded as CP437 when its high bytes
  look like box drawing, and as cp1252/latin-1 otherwise. No current archive
  file needs this.
- Encoded attachments: from 1993 on, many philes end with uuencoded or
  base64 tarballs. One in issue 71 is 264k lines, which would be thousands
  of e-ink pages. Runs of 40 or more such lines are replaced by their first
  2 lines plus a note: `[... N lines of uuencoded data omitted in this
  e-book; full text in <archive URL>:<file> ...]`. That gave 94 notes on the
  2026-12 run. The `begin`/`end` markers and all the prose and code around
  them stay. `--keep-blobs` keeps everything verbatim instead, but that makes
  about 52 MB, and issue 71 alone 14.5 MB.
- Year: the first date in the head of phile 1, the issue header. If there is
  none, the most frequent year in the issue, clamped between the neighbouring
  issues. `YEAR_OVERRIDES` fixes the cases the text gets wrong (2, 60, 64–66).

## Font size: why 14 px and `pre-wrap`

kindling-reader lays EPUBs out on a 758 px page with 32 px side margins
(`src/kindling-reader/style.h`), which leaves 694 px of text. Its user CSS
forces the reader face and `1em` on `body, p, div, span, …`, but not on
`pre`. That lets the book's own `pre` rule choose the embedded DejaVu Sans
Mono and a size.

DejaVu Sans Mono advances 0.602 em. At **14 px** one column is 8.43 px, so
**82 columns** fit: the 80-column philes and their ASCII art never wrap, with a
little slack. 15 px would fit only 76 columns. The size is in `px`, not `em`,
so it stays fixed whatever text size the reader is set to. An em-relative
size would break the 80-column art at every larger setting. The reader's
size control still scales the headings. `line-height: 1.2` keeps the text
readable, and block-character art still joins up (see the issue 73 render).

`white-space: pre-wrap` rather than `pre`: many later issues have code
lines of 100–500 columns. With `pre`, MuPDF cuts them off at the right
edge. With `pre-wrap`, they wrap at spaces and stay readable. Runs longer
than 82 columns with no space are hard-split by the converter, because
`pre-wrap` cannot break them.

## Checking renders on the host

`render-check.c` links the reader's own `style.c` against the host MuPDF
1.22 (`buildroot/output/host-mupdf`). It renders pages exactly as the
device lays them out. Build and run instructions are in its header comment.
The system `mutool` (1.28) also works, given the reader margins as user
CSS:
`mutool draw -W 758 -H 1024 -S 36 -U margins.css -r 72 -o p%d.png book.epub 3`.

## Licensing

- **Phrack**: phrack.org publishes no explicit licence or redistribution
  terms. Every page carries "© Copyleft 1985-2026, Phrack Magazine". The
  current disclaimer (issues 72/73 introduction) says the articles are "the
  intellectual property of their authors" and do not necessarily represent
  the Phrack Staff's opinions. The 1985 issue 1 invites readers to "put up
  these philes on your BBS". The archives are freely downloadable from
  phrack.org. These EPUBs are a format conversion of those official archives
  for personal reading. The text is unchanged except for the elided encoded
  attachments (noted in place), and each book records its
  source URL in `dc:source`. Don't redistribute the generated books as your
  own work. Credit Phrack and the authors.
- **DejaVu Sans Mono** (Bitstream Vera licence + public-domain changes)
  allows embedding and redistribution. The licence text from
  `/usr/share/doc/fonts-dejavu-core/copyright` is embedded as
  `OEBPS/fonts/DejaVu-LICENSE.txt`.
