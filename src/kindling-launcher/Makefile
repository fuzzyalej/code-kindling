# kindling-launcher — Code Kindling home screen / file manager / settings.
#
#   make                                     native build (host)
#   make CROSS_COMPILE=arm-linux-gnueabihf-  cross build (or CC=..., AR=...)
#   make test                                host unit tests + end-to-end event
#                                            loop test (tests/launcher)
#   make sanitize                            same, with ASan + UBSan
#   make render                              host build + render every screen
#                                            to tests/launcher/out/*.pgm (+ .png
#                                            if ImageMagick/pnmtopng exist)
#   make install DESTDIR=$TARGET_DIR         -> $DESTDIR/usr/bin/kindling-launcher
#
# FreeType: pkg-config freetype2 unless FREETYPE_CFLAGS / FREETYPE_LIBS are
# given (they are passed on to libkindle-eink's sub-make).
# libkindle-eink is built in place by a sub-make: run `make clean` when
# switching between host and cross builds.

CROSS_COMPILE ?=
ifeq ($(origin CC),default)
CC = $(CROSS_COMPILE)gcc
endif
ifeq ($(origin AR),default)
AR = $(CROSS_COMPILE)ar
endif
PKG_CONFIG ?= pkg-config
FREETYPE_CFLAGS ?= $(shell $(PKG_CONFIG) --cflags freetype2 2>/dev/null || echo -I/usr/include/freetype2)
FREETYPE_LIBS   ?= $(shell $(PKG_CONFIG) --libs freetype2 2>/dev/null || echo -lfreetype)

KINDLING_VERSION ?= $(shell git describe --always --dirty 2>/dev/null || echo 0.1)

LIBDIR   := ../libkindle-eink
# Shared with kindling-fetch: the result line format and the source table.
FETCHDIR := ../kindling-fetch
LIB      := $(LIBDIR)/libkindle-eink.a
CFLAGS   ?= -O2
CFLAGS   += -Wall -Wextra -Werror -std=gnu11
# 64-bit off_t: stat() of a book over 2 GB must not fail with EOVERFLOW on 32-bit ARM
CPPFLAGS += -D_FILE_OFFSET_BITS=64 -I$(LIBDIR)/include -I$(FETCHDIR) -DKINDLING_VERSION='"$(KINDLING_VERSION)"'
LDLIBS   += $(LIB) $(FREETYPE_LIBS) -lm

PREFIX ?= /usr
BIN    := kindling-launcher
SRCS   := main.c bootgood.c ui.c layout.c statusbar.c home.c organize.c fsops.c reader.c settings.c system.c wifiscreen.c wifi.c wpa_conf.c sha1.c exec.c util.c setconf.c textwrap.c setgroup.c textview.c set_network.c set_display.c set_reading.c set_device.c set_owner.c set_system.c netcfg.c clock.c sysupd.c sleepprefs.c sleepscreen.c paths.c library.c covercache.c covers.c tiles.c entry.c search.c usbfiles.c getbooks.c gbstore.c
# Shared with kindling-reader: its style table (sizes, faces) for the
# Reading defaults.
RDDIR  := ../kindling-reader
OBJS   := $(SRCS:.c=.o) rd_style.o fk_result.o fk_srctab.o
HDRS   := $(wildcard *.h) $(LIBDIR)/include/kindle-eink.h $(RDDIR)/style.h \
          $(FETCHDIR)/fetch.h $(FETCHDIR)/result.h $(FETCHDIR)/srctab.h

.PHONY: all lib clean install test sanitize render
all: $(BIN)

lib:
	$(MAKE) -C $(LIBDIR) CC="$(CC)" AR="$(AR)" CROSS_COMPILE="$(CROSS_COMPILE)" \
	    FREETYPE_CFLAGS="$(FREETYPE_CFLAGS)" FREETYPE_LIBS="$(FREETYPE_LIBS)"

$(LIB): lib

$(BIN): $(OBJS) lib
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $(OBJS) $(LDLIBS)

%.o: %.c $(HDRS)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

rd_style.o: $(RDDIR)/style.c $(HDRS)
	$(CC) $(CPPFLAGS) -I$(RDDIR) -I. $(CFLAGS) -c -o $@ $<

fk_result.o: $(FETCHDIR)/result.c $(HDRS)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

fk_srctab.o: $(FETCHDIR)/srctab.c $(HDRS)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

install: $(BIN)
	install -d $(DESTDIR)$(PREFIX)/bin
	install -m 0755 $(BIN) $(DESTDIR)$(PREFIX)/bin/

TESTMAKE = $(MAKE) -C ../../tests/launcher FREETYPE_CFLAGS="$(FREETYPE_CFLAGS)" \
	FREETYPE_LIBS="$(FREETYPE_LIBS)"

test:
	$(TESTMAKE) test loop

sanitize:
	$(TESTMAKE) sanitize loop-sanitize

render: $(BIN)
	../../tests/launcher/render.sh ./$(BIN) ../../tests/launcher/out

clean:
	rm -f $(OBJS) $(BIN)
	$(MAKE) -C $(LIBDIR) clean
