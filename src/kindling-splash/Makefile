# kindling-splash — boot splash for runit stage 1 (ASCII art, live boot steps).
#
#   make                                  native build
#   make CROSS_COMPILE=arm-linux-gnueabi- cross build
#   make preview                          host build + render splash.pgm
#   make install DESTDIR=$TARGET_DIR      -> $DESTDIR/usr/bin/kindling-splash
#   make art                              art.h from ../../assets/splash.txt
#   make font FONT=.../DejaVuSansMono-Bold.ttf   font.h (needs python3-pil)
#
# No FreeType: the font is a built-in bitmap (font.h). In-tree builds compile
# the two libkindle-eink sources it needs (framebuffer + EPDC refresh)
# directly; against an installed libkindle-eink (Buildroot staging) instead:
#   make KINDLE_EINK_PREFIX=$STAGING_DIR/usr

CROSS_COMPILE ?=
ifeq ($(origin CC),default)
CC = $(CROSS_COMPILE)gcc
endif
KINDLING_VERSION ?= $(shell git describe --always --dirty 2>/dev/null || echo dev)

KINDLE_EINK_PREFIX ?=
ifeq ($(KINDLE_EINK_PREFIX),)
LIBDIR   := ../libkindle-eink
EINK_INC := -I$(LIBDIR)/include
EINK_SRC := $(LIBDIR)/kindle-fb.c $(LIBDIR)/kindle-epdc.c
EINK_LIB :=
else
EINK_INC := -I$(KINDLE_EINK_PREFIX)/include
EINK_SRC :=
EINK_LIB := $(KINDLE_EINK_PREFIX)/lib/libkindle-eink.a
endif

CFLAGS   ?= -O2
CFLAGS   += -Wall -Wextra -Werror -std=gnu11
CPPFLAGS += $(EINK_INC) -DKINDLING_VERSION='"$(KINDLING_VERSION)"'
LDLIBS   += $(EINK_LIB)

PREFIX ?= /usr
BIN := kindling-splash
SRCS := splash.c pngwrite.c
HDRS := pngwrite.h art.h font.h

.PHONY: all clean install preview art font
all: $(BIN)

$(BIN): $(SRCS) $(HDRS) $(EINK_SRC)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $(SRCS) $(EINK_SRC) $(LDLIBS)

preview: $(BIN)
	./$(BIN) -o splash.pgm
	@echo "wrote splash.pgm"

install: $(BIN)
	install -D -m 0755 $(BIN) $(DESTDIR)$(PREFIX)/bin/$(BIN)

art:
	sh tools/gen-art.sh ../../assets/splash.txt >art.h.tmp && mv art.h.tmp art.h

FONT ?= /usr/share/fonts/truetype/dejavu/DejaVuSansMono-Bold.ttf
font:
	python3 -I tools/gen-font.py $(FONT) >font.h.tmp && mv font.h.tmp font.h

clean:
	rm -f $(BIN) splash.pgm art.h.tmp font.h.tmp
