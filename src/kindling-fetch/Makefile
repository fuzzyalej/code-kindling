# kindling-fetch — Code Kindling's Get Books helper: searches free catalogues
# and downloads books over HTTPS (libcurl + mbedTLS, expat, jsmn).
#
#   make                               NET=file build (host, no libcurl: answers
#                                      come from $KINDLING_FETCH_URLMAP files)
#   make NET=curl                      the real thing (CURL_CFLAGS/CURL_LIBS from
#                                      pkg-config libcurl unless given)
#   make CROSS_COMPILE=arm-linux-gnueabihf- NET=curl   cross build (or CC=...)
#   make test                          host tests (tests/fetch), never the network
#   make sanitize                      same, with ASan + UBSan
#   make install DESTDIR=$TARGET_DIR   -> $DESTDIR/usr/bin/kindling-fetch
#
# Compiles ../kindling-launcher/fsops.c and util.c (kl_unique_name). Run
# `make clean` when switching between NET=file and NET=curl or host and cross.

CROSS_COMPILE ?=
ifeq ($(origin CC),default)
CC = $(CROSS_COMPILE)gcc
endif
PKG_CONFIG ?= pkg-config
NET ?= file
ifeq ($(NET),curl)
CURL_CFLAGS ?= $(shell $(PKG_CONFIG) --cflags libcurl 2>/dev/null)
CURL_LIBS   ?= $(shell $(PKG_CONFIG) --libs libcurl 2>/dev/null || echo -lcurl)
else ifneq ($(NET),file)
$(error NET must be file or curl)
endif
EXPAT_LIBS ?= $(shell $(PKG_CONFIG) --libs expat 2>/dev/null || echo -lexpat)

KINDLING_VERSION ?= $(shell git describe --always --dirty 2>/dev/null || echo 0.1)

LAUNCHER := ../kindling-launcher
CFLAGS   ?= -O2
CFLAGS   += -Wall -Wextra -Werror -std=gnu11
CPPFLAGS += -D_FILE_OFFSET_BITS=64 -I. -I$(LAUNCHER) -DKINDLING_VERSION='"$(KINDLING_VERSION)"'
ifeq ($(NET),curl)
CPPFLAGS += $(CURL_CFLAGS)
LDLIBS   += $(CURL_LIBS)
endif
LDLIBS   += $(EXPAT_LIBS)

PREFIX ?= /usr
BIN    := kindling-fetch
SRCS   := main.c result.c srctab.c url.c adapters.c json.c xml.c src_gutenberg.c src_mediawiki.c \
          src_archive.c src_atom.c src_elejandria.c search.c sniff.c name.c net_$(NET).c
OBJS   := $(SRCS:.c=.o) fsops.o util.o
HDRS   := $(wildcard *.h) $(LAUNCHER)/fsops.h $(LAUNCHER)/util.h

.PHONY: all clean install test sanitize
all: $(BIN)

$(BIN): $(OBJS)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $(OBJS) $(LDLIBS)

%.o: %.c $(HDRS)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

# Shared helpers live in the launcher's source directory.
fsops.o: $(LAUNCHER)/fsops.c $(HDRS)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

util.o: $(LAUNCHER)/util.c $(HDRS)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

install: $(BIN)
	install -d $(DESTDIR)$(PREFIX)/bin
	install -m 0755 $(BIN) $(DESTDIR)$(PREFIX)/bin/

# The tests build their own NET=file binaries in tests/fetch (never libcurl).
test:
	$(MAKE) -C ../../tests/fetch test

sanitize:
	$(MAKE) -C ../../tests/fetch sanitize

clean:
	rm -f *.o $(BIN)
