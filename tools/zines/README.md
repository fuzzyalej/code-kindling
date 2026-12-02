# Zine shelves

Turns downloaded e-zine issues (29A, tmp.out, Phone Losers of America, CRH,
zf0, el8, VLAD, …) into one EPUB per issue for kindling-reader. It is the
general version of `tools/phrack/`. It imports that tool's text helpers and
makes the same layout choices, so read `tools/phrack/README.md` first.
Downloads and generated EPUBs are **not** committed.

## Usage

```sh
python3 -I tools/zines/zine2epub.py -o /tmp/zines/out /tmp/zines/dl/29a /tmp/zines/dl/tmpout
python3 -I tools/phrack/validate.py "/tmp/zines/out/29A"     # per zine folder
```

Output: `OUTDIR/<zine name>/<Name> <number>.epub`, for example
`29A/29A 01.epub` and `tmp.out/tmp.out 0x00.epub`. Copy each folder to
`documents/<zine name>/` on the device to get one shelf per zine.

- Numeric issue numbers are zero-padded to the width of the largest one.
  Other numbers ("0x00") are used as they are.
- The zine name is kept verbatim for the folder and file names, except
  that characters vfat rejects (`: * ? " < > | \ /`, controls) become `_`,
  and leading/trailing dots and spaces are stripped. If two issues end up
  with the same name, a ` (2)` suffix is added.
- Options: `--font`, `--font-bold`, `--font-license` (DejaVu files, found
  under /usr/share/fonts by default) and `--keep-blobs`, all as in
  phrack2epub.
- A missing, unsafe or empty article file gives a warning and is skipped. An
  issue with no readable articles, or a broken manifest, is reported as
  FAILED and the run continues. The exit status is 1 if anything failed.

## Input

A downloader (not part of this tool) writes `DL/<slug>/manifest.json`:

```json
{"slug": "29a", "name": "29A",
 "issues": [{"number": "1", "sort": 1, "year": 1996, "title": "29A #1",
             "source": "https://…",
             "articles": [{"file": "1/01-intro.txt", "title": "Introduction",
                           "author": "X", "format": "text"}]}]}
```

`file` is relative to `DL/<slug>/` and holds the raw original bytes. `year`,
`author` and `title` may be null. Issues are ordered by `sort`. An article
with no title takes the HTML `<title>` or the first text line.

Everything in that directory is untrusted. The tool only reads files and
never runs anything. It rejects absolute paths, `..` and symlinks that lead
outside the zine directory. Files over 32 MB are skipped. It writes only
below OUTDIR, using sanitised names. Run it with `python3 -I` and keep the
download dir outside the repo.

## What the EPUBs contain

Same structure as the Phrack books: EPUB 3 with an NCX (MuPDF 1.22 builds
the Contents menu from it), `nav.xhtml`, embedded DejaVu Sans Mono, and a
generated 600×800 grayscale PNG cover marked `cover-image` and with
`<meta name="cover">`. The cover shows the zine name (as cell art when it
is 8 characters or fewer), the issue number, the year and the number of
articles.

- `dc:title` is the manifest title plus " (YYYY)" when the year is known.
  `dc:creator`/`dc:publisher` is the zine name and `dc:source` is the
  issue's source URL. A series meta uses the zine name, and the series
  position is `sort`.
- One chapter per article: a heading, then "<Name> <number> · article N ·
  by Author". Chapters over 160 KB are split into several files, and only the
  first part gets a Contents entry.
- **text** articles go through phrack2epub's pipeline: decoding (UTF-8,
  otherwise CP437 if box-drawing bytes dominate, else cp1252/latin-1), CRLF
  and ANSI cleanup, C0 controls as CP437 glyphs, tabs to 8, ^Z dropped,
  uuencode/base64 runs of 40+ lines cut to their first 2 lines plus a note
  naming the source URL and file. Then the text goes verbatim into `<pre>` at
  14 px with `pre-wrap`, and runs over 82 columns with no space are
  hard-split. See the Phrack README for why those numbers.
- **html** articles are old, untrusted HTML. Decoding uses UTF-8, then a
  declared `<meta charset>`, then the same heuristic. The file is parsed
  with `html.parser` and rebuilt from a whitelist:
  `p br hr h1–h6 pre code b strong i em ul ol li blockquote table tr td th a
  div sub sup`. Some tags are mapped onto that list: `tt/kbd/samp`→`code`,
  `xmp/listing/plaintext`→`pre`, `center/section/dl`→`div`, `u/cite`→`i`,
  `dt`→`p`, `dd`→`blockquote`. Other tags (`font`, `span`, `body`, …) are
  dropped but their text is kept. `script`, `style`, `iframe`, `object`,
  `form`, `head` and similar tags are dropped together with their content.
  Images become `[alt text]`, or nothing if there is no alt text. All
  attributes are dropped except an `a` `href` that is http(s)/ftp/gopher/
  mailto (other links keep only their text) and numeric `colspan`/`rowspan`.
  Tags are closed the way browsers close them (`<p>`, `<li>`, `<td>`, `<tr>`
  are closed implicitly, and stray end tags are ignored). Nesting is capped
  at 48 levels, so the output is always well-formed XML. `<pre>` keeps the
  14 px mono rules, and its text gets column-aware tab expansion, the
  82-column hard split and blob elision. Articles that wrap everything in
  `<pre><font>` come out as one monospace block.

## Checking

`tools/phrack/validate.py <folder>` checks one output folder. For renders,
use `render-check.c` (device MuPDF 1.22) or `mutool draw` as described in
the Phrack README. Generated EPUBs are not committed.

## Licensing

These are format conversions of freely distributed zines, for personal
reading. Each book records its source URL in `dc:source`, and the text is
unchanged except for elided encoded attachments (noted in place) and the
HTML clean-up described above. Credit the zines and their authors, and don't
redistribute the books as your own work. DejaVu Sans Mono licensing is as
in the Phrack README; the licence text is embedded in each book.
