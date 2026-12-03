# kindling-reader — Code Kindling e-book reader (MuPDF).
#
#   make                                     native build (host)
#   make CROSS_COMPILE=arm-linux-gnueabihf-  cross build (or CC=..., AR=...)
#   make test                                host unit tests (tests/reader)
#   make sanitize                            same, with ASan + UBSan
#   make render                              reader-mock --render of the test
#                                            fixtures -> tests/reader/out
#   make install DESTDIR=$TARGET_DIR         -> $DESTDIR/usr/bin/kindling-reader
#
# MuPDF: MUPDF_CFLAGS / MUPDF_LIBS. When MUPDF_LIBS is non-empty, FreeType
# comes from libmupdf-third (MuPDF's bundled copy, which also serves
# libkindle-eink): no -lfreetype. FREETYPE_CFLAGS is for headers only.
# With MUPDF_LIBS empty (skeleton builds) FREETYPE_LIBS is linked instead.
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
MUPDF_CFLAGS ?=
MUPDF_LIBS   ?= -lmupdf -lmupdf-third -lm

KINDLING_VERSION ?= $(shell git describe --always --dirty 2>/dev/null || echo 0.1)

LAUNCHER := ../kindling-launcher
LIBDIR   := ../libkindle-eink
LIB      := $(LIBDIR)/libkindle-eink.a
CFLAGS   ?= -O2
CFLAGS   += -Wall -Wextra -Werror -std=gnu11
# 64-bit off_t: stat() of a book over 2 GB must not fail with EOVERFLOW on 32-bit ARM
CPPFLAGS += -D_FILE_OFFSET_BITS=64 -I$(LAUNCHER) -I$(LIBDIR)/include $(MUPDF_CFLAGS) \
            -DKINDLING_VERSION='"$(KINDLING_VERSION)"'
ifeq ($(strip $(MUPDF_LIBS)),)
LDLIBS   += $(LIB) $(FREETYPE_LIBS) -lm
else
LDLIBS   += $(LIB) $(MUPDF_LIBS)
endif

PREFIX ?= /usr
BIN    := kindling-reader
SRCS   := main.c style.c store.c policy.c events.c coverfmt.c doc.c paginate.c cover.c view.c fonts.c menu.c light.c toc.c
# Shared with the launcher: util.c, and the sleep screen (sleepprefs.c,
# sleepscreen.c) so suspend while reading shows the same screen.
OBJS   := $(SRCS:.c=.o) util.o sleepprefs.o sleepscreen.o
HDRS   := $(wildcard *.h) $(LIBDIR)/include/kindle-eink.h $(LAUNCHER)/util.h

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

# Shared helpers live in the launcher's source directory.
util.o: $(LAUNCHER)/util.c $(wildcard $(LAUNCHER)/util.h) ../kindling-powerd/fl_curve.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

sleepprefs.o: $(LAUNCHER)/sleepprefs.c $(LAUNCHER)/sleepprefs.h $(LAUNCHER)/util.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

sleepscreen.o: $(LAUNCHER)/sleepscreen.c $(LAUNCHER)/sleepscreen.h $(LAUNCHER)/sleepprefs.h \
	    $(LIBDIR)/include/kindle-eink.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

install: $(BIN)
	install -d $(DESTDIR)$(PREFIX)/bin
	install -m 0755 $(BIN) $(DESTDIR)$(PREFIX)/bin/

TESTMAKE = $(MAKE) -C ../../tests/reader

test:
	$(TESTMAKE) test

sanitize:
	$(TESTMAKE) sanitize

render:
	$(TESTMAKE) render

clean:
	rm -f $(OBJS) $(BIN)
	$(MAKE) -C $(LIBDIR) clean
