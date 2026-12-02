# Host unit tests for kindling-launcher (pure logic only: no display, no
# FreeType).
#
#   make -C tests/launcher test       build + run
#   make -C tests/launcher sanitize   same, with ASan + UBSan (binaries in san/)
#   make -C tests/launcher loop       end-to-end event-loop test: the whole
#                                     launcher linked against a mock-fb
#                                     libkindle-eink, driven through FIFOs
#                                     (needs FreeType + python3)
#   make -C tests/launcher clean

SRC      := ../../src/kindling-launcher
LIBINC   := ../../src/libkindle-eink/include
WARN     := -Wall -Wextra -Werror -Wno-format-truncation -std=gnu11
CFLAGS   ?= -O1 -g
FETCH    := ../../src/kindling-fetch
CPPFLAGS += -D_FILE_OFFSET_BITS=64 -I$(SRC) -I$(LIBINC) -I.. -I../../src/kindling-reader -I$(FETCH)
SANFLAGS := -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all

# Pure modules under test (kindle-kbd.c only for kindle_kbd_area; --gc-sections
# drops the drawing code that would need the framebuffer).
MODS     := covers.c covercache.c util.c paths.c bootgood.c library.c layout.c reader.c sha1.c wpa_conf.c exec.c wifi.c fsops.c system.c setconf.c textwrap.c netcfg.c clock.c sysupd.c sleepprefs.c usbfiles.c gbstore.c
MOD_SRCS := $(addprefix $(SRC)/,$(MODS)) ../../src/libkindle-eink/kindle-kbd.c
# Shared with kindling-fetch (Get Books): result lines, source table.
MOD_SRCS += $(FETCH)/result.c $(FETCH)/srctab.c
HDRS     := $(wildcard $(SRC)/*.h) ../test-harness.h ../../src/kindling-reader/style.h \
            $(FETCH)/fetch.h $(FETCH)/result.h $(FETCH)/srctab.h

TESTS := test_covers test_covercache test_launcher test_reader_launch test_wpa test_wifi test_fsops test_system test_bootgood test_setconf test_textwrap test_network test_sysupd test_clock test_sleepprefs test_usbfiles test_getbooks
BUILD ?= .
BINS  := $(addprefix $(BUILD)/,$(TESTS))

.PHONY: all test sanitize clean loop loop-sanitize
all: $(BINS)

$(BUILD)/%: %.c $(MOD_SRCS) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $(EXTRA) -ffunction-sections -Wl,--gc-sections -o $@ $< $(MOD_SRCS)

test: $(BINS)
	@set -e; for t in $(BINS); do $(RUNENV) ./$$t; done; echo "ALL LAUNCHER TESTS PASSED ($(BUILD))"

sanitize:
	@$(MAKE) --no-print-directory test BUILD=san EXTRA="$(SANFLAGS)" \
	    RUNENV="ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1"

# Whole launcher + libkindle-eink compiled with -DKINDLE_FB_MOCK.
PKG_CONFIG      ?= pkg-config
FREETYPE_CFLAGS ?= $(shell $(PKG_CONFIG) --cflags freetype2 2>/dev/null || echo -I/usr/include/freetype2)
FREETYPE_LIBS   ?= $(shell $(PKG_CONFIG) --libs freetype2 2>/dev/null || echo -lfreetype)
LIBSRC   := ../../src/libkindle-eink
APP_SRCS := $(filter-out $(SRC)/main.c,$(wildcard $(SRC)/*.c)) $(SRC)/main.c
MOCK_SRCS := $(APP_SRCS) $(LIBSRC)/kindle-fb.c $(LIBSRC)/kindle-epdc.c $(LIBSRC)/kindle-touch.c \
	$(LIBSRC)/kindle-font.c $(LIBSRC)/kindle-sleep.c $(LIBSRC)/kindle-kbd.c \
	../../src/kindling-reader/style.c $(FETCH)/result.c $(FETCH)/srctab.c

$(BUILD)/launcher-mock: $(MOCK_SRCS) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) -DKINDLE_FB_MOCK -D_FILE_OFFSET_BITS=64 -I$(SRC) -I$(LIBINC) -I$(LIBSRC) -I../../src/kindling-reader -I$(FETCH) $(FREETYPE_CFLAGS) $(CFLAGS) $(WARN) \
	    $(EXTRA) -o $@ $(MOCK_SRCS) $(FREETYPE_LIBS) -lm

loop: $(BUILD)/launcher-mock
	$(RUNENV) ./test_loop.sh $(BUILD)/launcher-mock

loop-sanitize:
	@$(MAKE) --no-print-directory loop BUILD=san EXTRA="$(SANFLAGS)" \
	    RUNENV="ASAN_OPTIONS=detect_leaks=0:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1"

clean:
	rm -rf $(TESTS) san out launcher-mock
