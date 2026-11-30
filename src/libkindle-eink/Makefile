# libkindle-eink — static library for the Kindle PW2 e-ink display.
#
#   make                                   native build
#   make CROSS_COMPILE=arm-linux-gnueabihf-
#   make CC=... AR=... FREETYPE_CFLAGS=... FREETYPE_LIBS=...
#   make install DESTDIR=... PREFIX=/usr
#
# FreeType flags come from pkg-config ($(PKG_CONFIG), honours
# PKG_CONFIG_SYSROOT_DIR/PKG_CONFIG_LIBDIR for Buildroot) unless
# FREETYPE_CFLAGS / FREETYPE_LIBS are given. FREETYPE_LIBS is not used to
# build the archive; consumers link with $(FREETYPE_LIBS) (see `make
# print-libs`).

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

CFLAGS   ?= -O2
CFLAGS   += -Wall -Wextra -Werror -std=gnu11
CPPFLAGS += -Iinclude

PREFIX ?= /usr
LIB    := libkindle-eink.a
SRCS   := kindle-fb.c kindle-epdc.c kindle-touch.c kindle-font.c
OBJS   := $(SRCS:.c=.o)
HDRS   := include/kindle-eink.h kindle-internal.h kindle-mxcfb.h

.PHONY: all clean install print-libs
all: $(LIB)

$(LIB): $(OBJS)
	rm -f $@
	$(AR) rcs $@ $^

kindle-font.o: CPPFLAGS += $(FREETYPE_CFLAGS)

%.o: %.c $(HDRS)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

install: $(LIB)
	install -d $(DESTDIR)$(PREFIX)/lib $(DESTDIR)$(PREFIX)/include
	install -m 0644 $(LIB) $(DESTDIR)$(PREFIX)/lib/
	install -m 0644 include/kindle-eink.h $(DESTDIR)$(PREFIX)/include/

print-libs:
	@echo $(FREETYPE_LIBS)

clean:
	rm -f $(OBJS) $(LIB)
