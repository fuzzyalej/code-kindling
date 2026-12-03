# Host unit tests for kindling-reader.
#
#   make -C tests/reader test       build + run
#   make -C tests/reader sanitize   same, with ASan + UBSan (binaries in san/)
#   make -C tests/reader render     reader-mock --render of the fixtures into
#                                   out/ (PGM, + PNG if convert/pnmtopng exist)
#   make -C tests/reader loop       test_loop.sh: the real event loop of
#                                   reader-mock fed through FIFOs
#   make -C tests/reader loop-sanitize  same, reader-mock with ASan + UBSan
#   make -C tests/reader clean
#
# test_reader covers the pure modules, plus the menu and contents screens
# (menu.c, toc.c), which draw with libkindle-eink's fb and font code: it
# needs FREETYPE_CFLAGS, and links FreeType from MUPDF_LIBS (libmupdf-third)
# when set, else FREETYPE_LIBS. test_doc (the MuPDF document layer)
# is built only when MUPDF_LIBS is set, e.g. from the top Makefile's
# test-reader: MUPDF_CFLAGS="-I.../host-mupdf/include"
# MUPDF_LIBS="-L.../host-mupdf/lib -lmupdf -lmupdf-third -lm". Never add
# -lfreetype to that link (MuPDF carries its bundled FreeType). Its fixtures
# (make-fixtures.py) go to $(BUILD)/fixtures and a stand-in fonts dir
# (DejaVuSans as each Literata-*/Inter-* file) to $(BUILD)/fonts.
# test_view (page view on a memory framebuffer) and reader-mock (the whole
# reader with -DKINDLE_FB_MOCK, for render) also need MUPDF_LIBS, and
# FREETYPE_CFLAGS for libkindle-eink's font code (headers only: FreeType
# itself comes from libmupdf-third).

SRC      := ../../src/kindling-reader
LAUNCHER := ../../src/kindling-launcher
WARN     := -Wall -Wextra -Werror -Wno-format-truncation -std=gnu11
CFLAGS   ?= -O1 -g
CPPFLAGS += -D_FILE_OFFSET_BITS=64 -I$(SRC) -I../../src/libkindle-eink/include -I$(LAUNCHER) -I..
SANFLAGS := -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all

# Pure modules under test (more are added by later tasks).
MODS     := style.c store.c policy.c events.c coverfmt.c light.c
MOD_SRCS := $(addprefix $(SRC)/,$(MODS)) $(LAUNCHER)/util.c
HDRS     := $(wildcard $(SRC)/*.h) $(wildcard $(LAUNCHER)/sleep*.h) $(LAUNCHER)/util.h \
            ../../src/kindling-powerd/fl_curve.h ../test-harness.h

MUPDF_CFLAGS ?=
MUPDF_LIBS   ?=

PKG_CONFIG      ?= pkg-config
FREETYPE_CFLAGS ?= $(shell $(PKG_CONFIG) --cflags freetype2 2>/dev/null || echo -I/usr/include/freetype2)
FREETYPE_LIBS   ?= $(shell $(PKG_CONFIG) --libs freetype2 2>/dev/null || echo -lfreetype)

TESTS := test_reader
ifneq ($(strip $(MUPDF_LIBS)),)
TESTS += test_doc test_view
endif
BUILD ?= .
BINS  := $(addprefix $(BUILD)/,$(TESTS))

DOC_SRCS := $(SRC)/doc.c $(SRC)/paginate.c $(SRC)/cover.c $(MOD_SRCS)
LIBSRC    := ../../src/libkindle-eink
EINK_SRCS := $(addprefix $(LIBSRC)/,kindle-fb.c kindle-epdc.c kindle-touch.c kindle-font.c kindle-sleep.c)
UI_SRCS   := $(SRC)/menu.c $(SRC)/toc.c
VIEW_SRCS := $(SRC)/view.c $(SRC)/fonts.c $(UI_SRCS) $(DOC_SRCS) $(EINK_SRCS)
# test_reader: the pure modules + menu/toc drawing (fb + font only)
READER_SRCS := $(MOD_SRCS) $(UI_SRCS) $(addprefix $(LIBSRC)/,kindle-fb.c kindle-epdc.c kindle-font.c)
READER_LIBS := $(if $(strip $(MUPDF_LIBS)),$(MUPDF_LIBS),$(FREETYPE_LIBS))
# the reader's sleep screen is the launcher's (sleepscreen.c over sleepprefs.c)
MOCK_SRCS := $(SRC)/main.c $(VIEW_SRCS) $(LAUNCHER)/sleepprefs.c $(LAUNCHER)/sleepscreen.c
EINK_CPPFLAGS := -I$(LIBSRC) $(FREETYPE_CFLAGS) $(MUPDF_CFLAGS)
FIXTURES := $(abspath $(BUILD)/fixtures)
FONTS    := $(abspath $(BUILD)/fonts)
DEJAVU   := $(abspath ../fonts/DejaVuSans.ttf)
FONT_FILES := $(foreach f,Literata Inter,$(foreach s,Regular Bold Italic BoldItalic,$(f)-$(s).ttf))
DOC_ENV  := READER_FIXTURES=$(FIXTURES) KINDLING_READER_FONTS=$(FONTS) KINDLING_FONT=$(DEJAVU)

.PHONY: all test sanitize clean render loop loop-sanitize
all: $(BINS)

$(BUILD)/test_reader: test_reader.c $(READER_SRCS) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CPPFLAGS) -I$(LIBSRC) $(FREETYPE_CFLAGS) $(CFLAGS) $(WARN) $(EXTRA) -o $@ $< \
	    $(READER_SRCS) $(READER_LIBS) -lm

$(BUILD)/test_doc: test_doc.c $(DOC_SRCS) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CPPFLAGS) $(MUPDF_CFLAGS) $(CFLAGS) $(WARN) $(EXTRA) -o $@ $< $(DOC_SRCS) $(MUPDF_LIBS) -lm

$(BUILD)/test_view: test_view.c $(VIEW_SRCS) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CPPFLAGS) $(EINK_CPPFLAGS) $(CFLAGS) $(WARN) $(EXTRA) -o $@ $< $(VIEW_SRCS) $(MUPDF_LIBS) -lm

$(BUILD)/reader-mock: $(MOCK_SRCS) $(HDRS)
	@test -n "$(strip $(MUPDF_LIBS))" || { echo "reader-mock needs MUPDF_CFLAGS / MUPDF_LIBS" >&2; exit 1; }
	@mkdir -p $(BUILD)
	$(CC) -DKINDLE_FB_MOCK $(CPPFLAGS) $(EINK_CPPFLAGS) $(CFLAGS) $(WARN) $(EXTRA) \
	    -o $@ $(MOCK_SRCS) $(MUPDF_LIBS) -lm

render: $(BUILD)/reader-mock
	./render.sh $(BUILD)/reader-mock out

loop: $(BUILD)/reader-mock $(FIXTURES)/.stamp $(FONTS)/.stamp
	$(RUNENV) ./test_loop.sh $(BUILD)/reader-mock $(FIXTURES) $(FONTS)

loop-sanitize:
	@$(MAKE) --no-print-directory loop BUILD=san EXTRA="$(SANFLAGS)" \
	    RUNENV="LOOP_TIMEOUT=30 ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1"

$(FIXTURES)/.stamp: make-fixtures.py
	python3 -I make-fixtures.py $(FIXTURES)
	touch $@

$(FONTS)/.stamp: $(DEJAVU)
	mkdir -p $(FONTS)
	for f in $(FONT_FILES); do ln -sf $(DEJAVU) $(FONTS)/$$f; done
	touch $@

DOC_DEPS := $(if $(filter test_doc,$(TESTS)),$(FIXTURES)/.stamp $(FONTS)/.stamp)

test: $(BINS) $(DOC_DEPS)
	@set -e; for t in $(BINS); do $(RUNENV) $(DOC_ENV) ./$$t; done
	@$(if $(filter test_doc,$(TESTS)),,echo "test_doc skipped (MUPDF_LIBS not set)")

sanitize:
	@$(MAKE) --no-print-directory test BUILD=san EXTRA="$(SANFLAGS)" \
	    RUNENV="ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1"

clean:
	rm -rf test_reader test_doc test_view reader-mock fixtures fonts san out
