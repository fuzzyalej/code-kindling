# kindling-fetch

Code Kindling's **Get Books** helper. A small command-line program that
searches free, DRM-free catalogues and downloads books over HTTPS
(libcurl + mbedTLS, expat, jsmn). The launcher runs it as a background job
only when the owner searches, browses a list or taps Get; it never runs on
its own. The launcher itself never links TLS: everything network lives in
this process, which talks back through lines on stdout and its exit code.

## Command line

Options come before the subcommand.

    kindling-fetch [--lang en,es] search SOURCES_FILE QUERY
    kindling-fetch [--lang en,es] browse SOURCES_FILE SOURCE LIST [PAGE]
    kindling-fetch get URL DEST_DIR TITLE AUTHOR
    kindling-fetch --version

- `--lang`: book languages, comma-separated ISO 639-1 codes out of
  `en es fr de it pt` (default `en,es`; the launcher passes
  `KINDLING_BOOK_LANGUAGES`). Unknown codes are dropped; none left → usage.
- `SOURCES_FILE`: `<storage>/kindling/sources.txt`, lines `<id> on|off`
  (`#` comments). A missing file or a missing id means the source's default.
- `search`: every switched-on source that can search, all at once, page 1,
  at most 20 results each, 20 s in total. QUERY: 1–200 bytes.
- `browse`: one list of one source (`gutenberg popular`,
  `standardebooks new`, `unglueit free`), PAGE ≥ 1 (default 1). A source that
  is switched off, an unknown source or list → usage.
- `get`: downloads URL into `DEST_DIR/.part-<pid>-XXXXXX` (hidden: the
  library never lists it), checks the real file type, then names it
  `Author - Title.<ext>` (` (2)`, ` (3)`… on a clash, ignoring case) and
  prints the final path as its only stdout line. URL is `https://…` or
  `kf:<source>:<ref>` (see below). DEST_DIR is used as given (made absolute,
  not resolved through symlinks).

## Output lines

UTF-8, one per line, `\n`. A **result** is exactly 8 tab-separated fields:

    source  title  author  lang  format  url  summary  id

`lang` is a lower-case 2-letter code or empty (unknown); `format` is
`epub|fb2|pdf|cbz|xps`. Fields are cleaned (tab, CR, LF and other control
bytes → space, spaces collapsed, trimmed, invalid UTF-8 → `?`, cut on a
code point to the field size), so a hostile title can't break a line.
Results come in source order (`gutenberg`, `wikisource`, `elejandria`,
`wikipedia`, `archive`, `arxiv`; rougher copies last), each source's own
order kept. After all results, one **status line** per source that was
asked:

    #done<TAB>source<TAB>count
    #fail<TAB>source<TAB>exit code

A source whose answer can't be parsed prints no results, only
`#fail … 16`; the others are unaffected.

## Exit codes

| Code | Meaning |
|---|---|
| 0 | ok (`search`/`browse`: at least one source answered, even with 0 results) |
| 2 | usage |
| 10 | no network (DNS, connect, no route, connection dropped) |
| 11 | a certificate expired or not yet valid (most likely the clock) |
| 12 | server error (HTTP ≥ 400, a bad answer) |
| 13 | not a book (the file was deleted) |
| 14 | disk: write error, full, DEST_DIR missing or read-only |
| 15 | timeout |
| 16 | answer unparsable |
| 17 | too big |
| 18 | certificate not trusted (any other TLS failure: unknown root, wrong name, handshake) |

`search`/`browse` with no source answering: 11 if any failed with 11, else
18 if any failed with 18, else 10 if all failed with 10, else 12.

## Sources

One adapter per source (`src_*.c`) behind `fk_adapter_t` (`adapter.h`); the
registry (`adapters.c`) and the table (`srctab.c`) list them in merge order.
Each adapter builds its request URLs (one per language site where the
catalogue is split by language), parses the answer with the shared
defensive parsers (an XML answer that turns out malformed is a parse
failure even after some rows were emitted: the source shows `#fail … 16`
and none of its rows, unless the 20 a source may give were already in), and emits cleaned results; `search.c` checks them again
(source, language, format, URL) and keeps at most 20 per source.

| id | Search / browse | How it is queried |
|---|---|---|
| `gutenberg` | search, list `popular` | Gutendex JSON (`languages=` filter); files on `www.gutenberg.org`, retried once on the `gutenberg.pglaf.org` mirror (after exit 10, 11, 12, 15 or 18; the mirror's certificate is verified too) |
| `wikisource` | search | MediaWiki search API, one site per language; EPUB via ws-export |
| `elejandria` | search (only when `es` is wanted) | the site has no usable search (its search page is filled in by JavaScript), so the adapter fetches `https://www.elejandria.com/sitemap.xml#q=<query>` and matches the query words against the `/libro/<title>/<author>/<n>` paths on the device; the `#q=` fragment only carries the query to the parser and is never sent (libcurl drops fragments). Result URL `kf:elejandria:/libro/…`: at `get` time the book page is read and the EPUB (else PDF) download link built from it |
| `wikipedia` | search | MediaWiki search API, one site per language; PDF of the article |
| `archive` | search | Internet Archive advancedsearch JSON (`language:` filter); result URL `kf:archive:<identifier>`, the metadata is read at `get` time |
| `arxiv` | search (off by default) | arXiv Atom API (`export.arxiv.org/api/query`), the PDF link of each entry; ships only if it answers from the device |
| `standardebooks` | list `new` | the free new-releases Atom feed (`/feeds/atom/new-releases`; never their search or full OPDS feed); the plain EPUB enclosure (not `_advanced`, kepub or azw3), language `en` |
| `unglueit` | list `free` | unglue.it OPDS, EPUB facet in popular order (`/api/opds/epub/?order_by=popular`), 10 per page; PAGE p is the server's `&page=p-1` |

When an entry offers several files: EPUB (plain; never kepub/azw3;
Gutenberg without images) > FB2 > PDF (small or mobile layout) > CBZ.
Notes on what each live service actually did when its fixtures were captured
are in `tests/fetch/fixtures/README.md`.

**Two-step links.** A result URL may be `kf:<source>:<ref>` so that a search
stays one request per source: `get` asks that adapter's `resolve_url` for
the page to fetch, then `resolve_parse` for the real file URL.

## Limits

| What | Limit |
|---|---|
| results | first page, 20 per source |
| search/browse | 20 s in total, 10 s to connect (per request) |
| download | 5 min, aborted under 100 B/s for 30 s, at most 100 MiB |
| answers | JSON/HTML 2 MiB, XML 4 MiB; JSON depth 32, 4096 tokens; XML depth 32, any DOCTYPE refused |
| redirects | 5, HTTPS only |

## A downloaded file

Nothing half-written or wrong ever gets a book name:

1. `.part-<pid>-XXXXXX` in DEST_DIR (`mkstemp`); removed on every failure,
   and by the SIGTERM/SIGINT/SIGHUP handler (the launcher's Stop). After a
   SIGKILL the launcher deletes `Downloaded/.part-*` itself.
2. An HTTP error page is never written to the file; a dropped connection, a
   timeout or a full disk ends with the `.part` deleted.
3. The real type from the bytes (`sniff.c`), never from the URL: `%PDF-`;
   an XML `FictionBook`; a ZIP (central directory read with every offset
   bounds-checked) that is an EPUB (stored `mimetype` =
   `application/epub+zip` and `META-INF/container.xml`), an XPS
   (`[Content_Types].xml` + `*.fdseq`) or only images (CBZ). Anything else —
   an HTML login page, a ZIP of a web page, a cut ZIP — is deleted: exit 13.
4. The name (`name.c`): `Author - Title` (`Title` without an author, `Book`
   with neither), `\ / : * ? " < > |` and control bytes → space, leading
   dots and trailing dots/spaces dropped, at most 120 bytes cut on a UTF-8
   boundary, then the extension of the real type. A clash in any case gets
   ` (2)`, ` (3)`…; the file is moved with `link()` (never replaces a name
   that appeared meanwhile; `rename()` on FAT, which has no links).

## TLS, the clock and the CA bundle

Every request: HTTPS only (also after redirects), `CURLOPT_SSL_VERIFYPEER 1`,
`CURLOPT_SSL_VERIFYHOST 2`, CA bundle `$KINDLING_CA_BUNDLE` (default
`/etc/ssl/certs/ca-certificates.crt`). No option, environment variable or
fallback turns verification off (`tests/fetch` greps the sources for it).

A certificate failure is one of two exit codes. `net_curl.c` records the
mbedTLS verify flags of the handshake (libcurl 8.12's mbedTLS backend never
fills `CURLINFO_SSL_VERIFYRESULT`, so a `CURLOPT_SSL_CTX_FUNCTION` puts a
recorder in front of libcurl's own verify callback; it only reads the
flags, verification is unchanged):

- **11** (`FK_E_TLS`): a certificate is expired or not yet valid
  (`MBEDTLS_X509_BADCERT_EXPIRED` / `_FUTURE`). With the clock far off every
  certificate looks like that, so the launcher tells the owner to check the
  date and time.
- **18** (`FK_E_CERT`): any other TLS or certificate failure — most often a
  chain that ends in a root our bundle doesn't have. The launcher says the
  site isn't trusted and to try another source.

### CA bundle

The bundle is package `kindling-cacert`: curl's pinned extract of Mozilla's
root store, <https://curl.se/ca/cacert-DATE.pem>, installed as the single
file `/etc/ssl/certs/ca-certificates.crt` (~200 KB, 118 roots in
2026-11-05). It replaced Buildroot 2024.02's `ca-certificates` (20230311),
which lacks newer roots such as "SSL.com TLS RSA Root CA 2022": mbedTLS 2.28
only looks *forward* in the chain a server sends for a parent, so
`www.gutenberg.org`'s chain (leaf, a cross-signed root, the issuing CA, the
self-signed 2022 root) ended in that missing root and failed, where OpenSSL
finds the cross-signed path.

To refresh it (do it now and then, e.g. with each image release):

1. Pick the newest date on <https://curl.se/docs/caextract.html>.
2. In `package/kindling-cacert/kindling-cacert.mk` set
   `KINDLING_CACERT_VERSION` to that date.
3. Download the file, `sha256sum` it, compare with curl's
   `cacert-DATE.pem.sha256`, and put the line in
   `package/kindling-cacert/kindling-cacert.hash` (file name included).
4. Rebuild (`make kindling-cacert-dirclean` then the image build) and check
   on the device that `kindling-fetch get` of a Gutenberg and an Internet
   Archive book still works.

To try a bundle on the device without a new image:
`KINDLING_CA_BUNDLE=/mnt/us/cacert.pem kindling-fetch get URL DIR T A`.

## User-Agent and privacy

Every request carries `User-Agent: CodeKindling/<version>
(+https://github.com/fuzzyalej/code-kindling)` (`<version>` = `git
describe`; the project URL is the contact Wikimedia asks for), and no other
header besides `Accept-Encoding` when libcurl has gzip. No cookies, no
Referer, no device serial, host name, owner name, email, IP or SSID in any
URL, header or body.

What goes out, and when: only the requests of a search the owner typed, a
list the owner tapped, or a Get/Retry the owner tapped — the query (and the
book languages) to the switched-on sources, or the one file URL. Nothing at
start, on wake, when the tab opens, or in the background; no usage counting
or update checks.

## Build and test

    make -C src/kindling-fetch CC=gcc              # NET=file host build
    make -C src/kindling-fetch NET=curl            # libcurl (pkg-config libcurl)
    make -C src/kindling-fetch test CC=gcc         # tests/fetch, never the network
    make -C src/kindling-fetch sanitize CC=gcc     # same under ASan + UBSan

`NET=file` (the default) links `net_file.c`: answers come from
`$KINDLING_FETCH_URLMAP`, a file of `URL<TAB>BODY_PATH[<TAB>STATUS[<TAB>DELAY_MS]]`
lines (STATUS: an HTTP code, `net`, `tls` (exit 11), `cert` (exit 18), `timeout`, or `drop` = body cut
after half, then no network); every requested URL is appended to
`$KINDLING_FETCH_LOG` as `URL<TAB>User-Agent`. `NET=curl` links `net_curl.c`
and libcurl; the Buildroot package `kindling-fetch` builds that (with
`CURL_CFLAGS`/`CURL_LIBS`/`EXPAT_LIBS`). Run `make clean` when switching.
The host needs the libexpat headers and python3.

`tests/fetch`: `test_core` (lines, table, URLs), `test_json`, `test_xml`
(parsers and adapters on saved answers in `fixtures/`), `test_get` (file
backend, type check on books made by `fixtures/books/mkbooks.py`, names,
search/browse merge through fixture adapters; the libcurl error map when
`<curl/curl.h>` is found via `CURL_CFLAGS`), `test_no_verify_off`, and
`test_cli.sh` on a `NET=file` binary (usage, `get` end to end, `.part`
cleanup, and search/browse/resolve/mirror against the real adapters: it
learns the URLs an adapter asks for from the log, fragment included, and
maps them to the fixtures by host, preferring a file named after the
request — `search`, `sitemap`, the list, `meta`, `book`; searches switch
arXiv on so two sources answer). A case whose adapter is still a
placeholder prints `skip (adapter placeholder)`.

## What it adds to the image

Measured on the Buildroot `output/target` (`du -k`, build b31629a of
2026-12-02, with `kindling-cacert`):

| Item | KB |
|---|---|
| `libcurl.so.4.8.0` | 412 |
| `libmbedtls` | 176 |
| `libmbedx509` | 116 |
| `libmbedcrypto` | 380 |
| `libexpat` | 144 |
| `/usr/bin/kindling-fetch` | 88 |
| `/etc/ssl/certs` (one file, `ca-certificates.crt`) | 196 |

The first build measured `/etc/ssl/certs` at 760 KB (281 entries: the
bundle plus one file and one link per root) and `/usr/share/ca-certificates`
at 576 KB; `kindling-fetch` only ever read the 214 KB bundle. With
`kindling-cacert` both go: `output/target` is 27080 KB, 1556 KB more than
before Get Books (25524 KB), instead of +2664 KB with `ca-certificates`.

## Adding a source

1. An adapter `src_<name>.c`: `search_urls` and/or `browse_urls`, `parse`
   (through `json.c`/`xml.c`, never trusting the answer), and
   `resolve_url`/`resolve_parse` if results need a second step.
2. Its row in `fk_sources[]` (`srctab.c`: id, names, default on/off, can
   search, lists) and its entry in the registry (`adapters.c`), same order.
   If it answers in XML, add its id to `fk_body_max` (`search.c`).
3. Fixtures: a captured, trimmed answer in `tests/fetch/fixtures/` named
   `<id>-search…`/`<id>-<list>…` (with a row in its README), and tests in
   `test_json.c`/`test_xml.c`, including a garbage answer.

## Files

| File | What |
|---|---|
| `main.c` | the CLI, `get` |
| `search.c/.h` | search/browse: one parallel round, parse, merge, status lines, exit code |
| `net.h`, `net_curl.c`, `net_file.c` | HTTP: parallel GETs, download into a file; libcurl or test files |
| `sniff.c/.h` | the real file type |
| `name.c/.h` | `Author - Title.<ext>`, unique, never overwriting |
| `fetch.h` | exit codes, limits, User-Agent |
| `result.c/.h` | the 8-field result line and `#done`/`#fail` status lines (also linked into the launcher) |
| `srctab.c/.h` | the source table, `sources.txt`, book languages (also linked into the launcher) |
| `url.c/.h` | percent-encoding, host of a URL, the User-Agent |
| `adapter.h`, `adapters.c`, `src_*.c` | one adapter per source behind `fk_adapter_t`; the registry |
| `json.c/.h`, `jsmn.h`, `LICENSE.jsmn` | JSON accessors over vendored jsmn 1.1.0 (MIT) |
| `xml.c/.h` | expat wrapper: DOCTYPE refused, depth limit |

It also compiles `../kindling-launcher/fsops.c` and `util.c`
(`kl_unique_name`).

## jsmn

`jsmn.h` is jsmn 1.1.0, unchanged: the tarball Buildroot 2024.02 packages
(`https://github.com/zserge/jsmn/archive/v1.1.0/jsmn-1.1.0.tar.gz`, checked
against Buildroot's `package/jsmn/jsmn.hash`: tarball sha256
`5f0913a1…edcb38`, LICENSE sha256 `4675b94a…c8ed55`). `LICENSE.jsmn` is
its `LICENSE` file. It is vendored instead of using Buildroot's `jsmn`
package so the host tests need nothing extra.
