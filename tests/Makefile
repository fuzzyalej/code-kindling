# Host-side tests for libkindle-eink.
#
#   make -C tests test        build + run all host tests (-DKINDLE_FB_MOCK)
#   make -C tests sanitize    same, built with ASan + UBSan
#   make -C tests on-device   compile tests/on-device/*.c natively (no run)
#   make -C tests clean
#
# Variables: CC, PKG_CONFIG, FREETYPE_CFLAGS, FREETYPE_LIBS (override when
# freetype2.pc is unavailable, e.g. FREETYPE_CFLAGS=-I/prefix/include/freetype2
# FREETYPE_LIBS="-L/prefix/lib -lfreetype"), TEST_FONT.

LIBDIR     := ../src/libkindle-eink
PKG_CONFIG ?= pkg-config
FREETYPE_CFLAGS ?= $(shell $(PKG_CONFIG) --cflags freetype2 2>/dev/null || echo -I/usr/include/freetype2)
FREETYPE_LIBS   ?= $(shell $(PKG_CONFIG) --libs freetype2 2>/dev/null || echo -lfreetype)
TEST_FONT  ?= fonts/DejaVuSans.ttf

WARN     := -Wall -Wextra -Werror
CFLAGS   ?= -O1 -g
CPPFLAGS += -DKINDLE_FB_MOCK -I$(LIBDIR)/include -I$(LIBDIR) -I.
SANFLAGS := -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all

FB_SRC    := $(LIBDIR)/kindle-fb.c $(LIBDIR)/kindle-epdc.c
TOUCH_SRC := $(LIBDIR)/kindle-touch.c
FONT_SRC  := $(LIBDIR)/kindle-font.c
KBD_SRC   := $(LIBDIR)/kindle-kbd.c
SLEEP_SRC := $(LIBDIR)/kindle-sleep.c
HDRS      := $(wildcard $(LIBDIR)/include/*.h $(LIBDIR)/*.h) test-harness.h

TESTS := test-fb test-touch test-font test-sleep test-kbd

# BUILD selects the output directory (sanitizer binaries go to san/).
BUILD ?= .
BINS  := $(addprefix $(BUILD)/,$(TESTS))

.PHONY: all test sanitize on-device clean sleep-art-check
all: $(BINS)

$(BUILD)/test-fb: test-fb.c $(FB_SRC) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $(EXTRA) -o $@ test-fb.c $(FB_SRC)

$(BUILD)/test-touch: test-touch.c $(TOUCH_SRC) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $(EXTRA) -o $@ test-touch.c $(TOUCH_SRC)

$(BUILD)/test-font: test-font.c $(FONT_SRC) $(FB_SRC) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CPPFLAGS) $(FREETYPE_CFLAGS) -DTEST_FONT='"$(TEST_FONT)"' $(CFLAGS) $(WARN) $(EXTRA) -o $@ \
	    test-font.c $(FONT_SRC) $(FB_SRC) $(FREETYPE_LIBS)

$(BUILD)/test-kbd: test-kbd.c $(KBD_SRC) $(FONT_SRC) $(FB_SRC) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CPPFLAGS) $(FREETYPE_CFLAGS) -DTEST_FONT='"$(TEST_FONT)"' $(CFLAGS) $(WARN) $(EXTRA) -o $@ \
	    test-kbd.c $(KBD_SRC) $(FONT_SRC) $(FB_SRC) $(FREETYPE_LIBS)

# The graffiti needs no FreeType (built-in cell font); the owner band does.
$(BUILD)/test-sleep: test-sleep.c $(SLEEP_SRC) $(FONT_SRC) $(FB_SRC) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CPPFLAGS) $(FREETYPE_CFLAGS) -DTEST_FONT='"$(TEST_FONT)"' $(CFLAGS) $(WARN) $(EXTRA) -o $@ \
	    test-sleep.c $(SLEEP_SRC) $(FONT_SRC) $(FB_SRC) $(FREETYPE_LIBS)

test: $(BINS) sleep-art-check
	@set -e; for t in $(BINS); do $(RUNENV) ./$$t; done; echo "ALL TESTS PASSED ($(BUILD))"

# The committed generated headers of the sleep screen are up to date: the
# cell font is the splash's font.h, the art matches assets/sleep-slogans.txt
# (regenerated only where figlet is installed; else skipped with a note).
sleep-art-check:
	cmp $(LIBDIR)/kindle-cellfont.h ../src/kindling-splash/font.h || \
	    { echo "kindle-cellfont.h is stale: make -C src/libkindle-eink cellfont"; exit 1; }
	@if command -v figlet >/dev/null 2>&1; then \
	    python3 -I $(LIBDIR)/tools/gen-sleep-art.py ../assets/sleep-slogans.txt >sleep-art.h.tmp && \
	    if cmp -s sleep-art.h.tmp $(LIBDIR)/kindle-sleep-art.h; then rm -f sleep-art.h.tmp; \
	        echo "kindle-sleep-art.h is up to date"; \
	    else rm -f sleep-art.h.tmp; \
	        echo "kindle-sleep-art.h is stale: make -C src/libkindle-eink art"; exit 1; fi; \
	else echo "no figlet: kindle-sleep-art.h staleness check skipped"; fi

# Sanitizer build: same tests, ASan + UBSan, binaries in san/.
sanitize:
	@$(MAKE) --no-print-directory test BUILD=san EXTRA="$(SANFLAGS)" \
	    RUNENV="ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1"

# On-device programs: compiled natively (no KINDLE_FB_MOCK) to check they
# build; cross-compile the same way with CC=arm-linux-gnueabihf-gcc.
DEV_CPPFLAGS := -I$(LIBDIR)/include -I$(LIBDIR)
DEV_LIBSRC   := $(FB_SRC) $(TOUCH_SRC) $(FONT_SRC)
on-device: on-device/test-epdc on-device/test-touch-calibrate

on-device/%: on-device/%.c $(DEV_LIBSRC) $(HDRS)
	$(CC) $(DEV_CPPFLAGS) $(FREETYPE_CFLAGS) -O2 $(WARN) -o $@ $< $(DEV_LIBSRC) $(FREETYPE_LIBS)

clean:
	rm -rf $(TESTS) san sleep-art.h.tmp on-device/test-epdc on-device/test-touch-calibrate
