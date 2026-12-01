# kindling-mupdf

MuPDF 1.22.0 for the reader, built with its **bundled** third-party libraries
(`USE_SYSTEM_LIBS=no`). Buildroot's `mupdf` package (system harfbuzz 8.3.1 +
freetype 2.13.3) lays out EPUB text in the builtin fonts as garbage on the
PW2 (docs/DEVICE-FACTS.md, reader spike), so it is not used.

* Options: `xcflags.mk`, shared with the host build (`make host-mupdf`):
  `-DTOFU_NOTO -DTOFU_CJK -DFZ_ENABLE_JS=0`. Base14 (PDF) and Charis SIL
  (EPUB default serif, ~190 KB) stay; Noto, Source Han and DroidSansFallback
  go. `libs` target only: no mutool/muraster.
* Installed to **staging only**: `libmupdf.a`, `libmupdf-third.a`,
  `/usr/include/mupdf/`. Nothing goes to the rootfs; the reader links it
  statically.

## One FreeType

`libmupdf-third.a` contains MuPDF's bundled FreeType 2.13.0 (TrueType, CFF,
Type 1, CID, smooth + mono rasterizers; no zlib/PNG/variable fonts).
libkindle-eink's text code (`kindle-font.c`) calls the plain FreeType API
(`FT_Init_FreeType`, `FT_New_Face`, `FT_Set_Pixel_Sizes`, `FT_Load_Glyph`,
`FT_Render_Glyph`, `FT_Get_Kerning`, ...), which the bundled copy has.

**Decision:** the reader links libkindle-eink against MuPDF's bundled
FreeType and **never adds `-lfreetype`**. libkindle-eink.a stays as it is
(compiled against the staging FreeType 2.13.3 headers; the 2.13 ABI is the
same). The program then contains exactly one FreeType, and no
`libfreetype.so.6` is loaded. The system FreeType stays on the image for the
launcher.

Target link line (Buildroot cross gcc, sysroot = staging), exported as make
variables by `xcflags.mk`:

```make
KINDLING_MUPDF_TARGET_CFLAGS = -I=/usr/include/freetype2   # only if the code includes ft2build.h
KINDLING_MUPDF_TARGET_LIBS   = -Wl,--gc-sections -lkindle-eink -lmupdf -lmupdf-third -lm
```

libkindle-eink must come before libmupdf-third. Host tests use
`HOST_MUPDF_CFLAGS` / `HOST_MUPDF_LIBS` from the top Makefile
(`-L output/host-mupdf/lib -lmupdf -lmupdf-third -lm`) with libkindle-eink's
sources compiled in, FREETYPE_CFLAGS for headers only, and no FREETYPE_LIBS.

Proof: `tests/reader/mupdf-link-test.c` (kindle_font_load + kindle_fb_text,
fz_open_document on an EPUB, Base14/Charis present, CJK/Noto absent, PDF JS
off). `make test-mupdf-link` builds and runs it on the host;
`make cross-mupdf-link` cross-links it against `output/staging` and checks
that it has no `NEEDED libfreetype`.
