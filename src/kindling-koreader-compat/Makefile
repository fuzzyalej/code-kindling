# kindling-koreader-compat — stand-ins for Amazon tools the bundled KOReader
# expects (see README.md).
#
#   make                       native build -> build/lipc-wait-event
#   make CROSS_COMPILE=arm-buildroot-linux-gnueabi-   cross build (or CC=...)
#   make test                  host tests (tests/koreader-compat)
#   make install DESTDIR=...   installs to $(DESTDIR)$(PREFIX)/bin

CROSS_COMPILE ?=
ifeq ($(origin CC),default)
CC            := $(CROSS_COMPILE)gcc
endif
PREFIX        ?= /usr
BUILD         ?= build
TESTDIR       ?= ../../tests/koreader-compat

CFLAGS    ?= -O2
CFLAGS    += -Wall -Wextra -Werror -std=gnu99

BIN       := $(BUILD)/lipc-wait-event

.PHONY: all test install clean

all: $(BIN)

$(BUILD):
	mkdir -p $@

$(BIN): lipc-wait-event.c | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ lipc-wait-event.c $(LDFLAGS)

test: $(BIN)
	python3 $(TESTDIR)/test_lipc_wait_event.py ./$(BIN)

install: $(BIN)
	install -D -m 0755 $(BIN) $(DESTDIR)$(PREFIX)/bin/lipc-wait-event

clean:
	rm -rf $(BUILD)
