# Backlog

Open ideas and decided-but-not-scheduled work. Each entry says where it came
from. Finished items leave this file (git history keeps them).

## Support more book formats natively

kindling-reader (MuPDF) opens EPUB, PDF, CBZ, FB2 and XPS. KOReader, which
opened the rest, was removed on 2026-12-02. Books in the formats below stay in
the library with typographic covers; tapping one shows "`<FORMAT>` books can't
be opened yet" (`src/kindling-launcher/main.c`, `show_unsupported`). To add a
format, make `reader_handles()` (`src/kindling-launcher/reader.c`) accept it
and teach the reader (and its `--cover` helper) to open it.

- **MOBI / AZW / AZW3 / PRC**: convert to EPUB with libmobi on first open,
  cache the result (e.g. under `kindling/`, keyed like the covers), then open
  the EPUB. DRM-free files only; DRM'd ones get a clear message.
- **TXT**: wrap the text as a minimal HTML/XHTML document (escaped, `<pre>` or
  paragraphs on blank lines) and hand it to MuPDF.
- **CBR**: read the RAR archive with libarchive, or convert it to CBZ once
  (cached) and open that.
- **DJVU**: djvulibre. Heavy (C++ library, size on the rootfs); only if the
  owner wants it.

From: bookshelf design, milestone 14 ("MOBI without KOReader"), and the
KOReader removal (2026-12-02).

## Send books over WiFi

Get books onto the device without scp/USB, e.g. a small upload page served
by the device (the original design's optional "web upload": a tiny HTTP
server with drag-and-drop) or a pull from a URL. To be brainstormed.

From: bookshelf design, milestone 13; Code Kindling design, file transfer
option 3.

## Tell finished books apart in the recency sort

Home sorts books read recently first, then the newest. A finished book stays
at the top like one in progress, because the reader's `<key>.pos` does not
record the book's length. Store the page count (or a "finished" mark) with
the position so finished books can sink or get a badge.

From: bookshelf design, Goal 2 (superseded order, 2026-12-02).

## Custom kernel (optional)

Build our own kernel instead of reusing the stock 3.0.35-lab126 image and
modules, if the matching GPL kernel source can be found and built with the
same ABI.

From: Code Kindling design ("Builder's call", deferred optional milestone).
