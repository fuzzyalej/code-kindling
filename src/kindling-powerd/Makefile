# kindling-powerd
#
#   make                       native build
#   make CROSS_COMPILE=arm-buildroot-linux-gnueabihf-   cross build
#   make test                  build + run host unit and integration tests
#   make sanitize              same tests built with ASan + UBSan
#   make install DESTDIR=...   installs to $(DESTDIR)$(PREFIX)/bin

CROSS_COMPILE ?=
CC            ?= cc
ifeq ($(origin CC),default)
CC            := $(CROSS_COMPILE)gcc
endif
PREFIX        ?= /usr
BUILD         ?= build
TESTDIR       ?= ../../tests/powerd

WARN      := -Wall -Wextra -Werror
CFLAGS    ?= -O2
CFLAGS    += $(WARN) -std=gnu99
# fl_curve.h uses pow()
LDLIBS    += -lm
SAN_FLAGS := -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all -g

BIN       := $(BUILD)/kindling-powerd
UNIT      := $(BUILD)/test_core

.PHONY: all test unit integration sanitize install clean

all: $(BIN)

$(BUILD):
	mkdir -p $@

$(BIN): powerd.c powerd_core.c powerd_core.h fl_curve.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ powerd.c powerd_core.c $(LDFLAGS) $(LDLIBS)

$(UNIT): $(TESTDIR)/test_core.c powerd_core.c powerd_core.h fl_curve.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -I. -o $@ $(TESTDIR)/test_core.c powerd_core.c $(LDFLAGS) $(LDLIBS)

unit: $(UNIT)
	./$(UNIT)

integration: $(BIN)
	sh $(TESTDIR)/test_integration.sh ./$(BIN)

test: unit integration

sanitize:
	$(MAKE) BUILD=build-san CFLAGS="-O1 $(SAN_FLAGS)" LDFLAGS="$(SAN_FLAGS)" test

install: $(BIN)
	install -D -m 0755 $(BIN) $(DESTDIR)$(PREFIX)/bin/kindling-powerd

clean:
	rm -rf build build-san
