# MuPDF compile-time options, shared by kindling-mupdf.mk (target) and the
# top Makefile (host-mupdf, for the host tests). MuPDF 1.22 names:
#   -DTOFU_NOTO  drop the Noto fonts (and with them symbol + emoji);
#                Base14 (PDF) and Charis SIL (EPUB default serif) stay
#   -DTOFU_CJK   drop Source Han + DroidSansFallback (MuPDF's Makefile
#                matches this exact word to skip embedding them)
#   -DFZ_ENABLE_JS=0  no PDF JavaScript (mujs)
KINDLING_MUPDF_VERSION = 1.22.0
KINDLING_MUPDF_XCFLAGS = -DTOFU_NOTO -DTOFU_CJK -DFZ_ENABLE_JS=0
# make arguments for MuPDF's own Makefile: bundled third-party libraries
# (the system harfbuzz/freetype build garbles EPUB text on the PW2, see
# docs/DEVICE-FACTS.md), static libraries, no X11/GLUT/apps.
KINDLING_MUPDF_MAKE_OPTS = build=release shared=no USE_SYSTEM_LIBS=no \
	HAVE_X11=no HAVE_GLUT=no HAVE_OBJCOPY=no

# The reader's target link line (cross gcc, sysroot = staging). One FreeType:
# libkindle-eink's FT_* calls resolve to the FreeType bundled in
# libmupdf-third, so never add -lfreetype here (see README.md).
# libkindle-eink must come before libmupdf-third.
KINDLING_MUPDF_TARGET_CFLAGS = -I=/usr/include/freetype2
KINDLING_MUPDF_TARGET_LIBS = -Wl,--gc-sections -lkindle-eink -lmupdf -lmupdf-third -lm
