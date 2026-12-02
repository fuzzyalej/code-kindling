# Host tests for kindling-fetch. Never uses the network: the host build links
# the file backend (net_file.c, answers from $KINDLING_FETCH_URLMAP) instead of
# libcurl. Needs the libexpat headers (e.g. libexpat1-dev) and python3.
#
#   make -C tests/fetch test       unit tests, the TLS-off source check, then
#                                  test_cli.sh on a NET=file kindling-fetch
#   make -C tests/fetch sanitize   same, with ASan + UBSan (binaries in san/)
#   make -C tests/fetch clean

SRC      := ../../src/kindling-fetch
LAUNCHER := ../../src/kindling-launcher
WARN     := -Wall -Wextra -Werror -Wno-format-truncation -std=gnu11
CFLAGS   ?= -O1 -g
CPPFLAGS += -D_FILE_OFFSET_BITS=64 -I$(SRC) -I$(LAUNCHER) -I.. \
            -DKINDLING_VERSION='"test"'
SANFLAGS := -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all
EXPAT_LIBS ?= -lexpat

# Every kindling-fetch module except main.c and the libcurl backend, plus the
# launcher's fsops.c/util.c (kl_unique_name).
MODS     := result.c srctab.c url.c adapters.c json.c xml.c src_gutenberg.c src_mediawiki.c \
            src_archive.c src_atom.c src_elejandria.c net_file.c search.c sniff.c name.c
MOD_SRCS := $(addprefix $(SRC)/,$(MODS)) $(LAUNCHER)/fsops.c $(LAUNCHER)/util.c
HDRS     := $(wildcard $(SRC)/*.h) $(wildcard $(LAUNCHER)/*.h) ../test-harness.h

# test_curl_code_map (stream C): when the libcurl headers are there, test_get
# is built with -DFK_TEST_CURL and net_curl.c with -DFK_CURL_CODE_ONLY (only
# fk_curl_code, no libcurl link); otherwise test_get skips it with a note.
CURL_CFLAGS ?=
HAVE_CURL_H := $(shell printf '\043include <curl/curl.h>\n' | $(CC) $(CURL_CFLAGS) -E -x c - >/dev/null 2>&1 && echo y)
ifeq ($(HAVE_CURL_H),y)
GET_EXTRA := -DFK_TEST_CURL $(CURL_CFLAGS) -DFK_CURL_CODE_ONLY $(SRC)/net_curl.c
endif

TESTS := test_core test_json test_xml test_get
BUILD ?= .
BINS  := $(addprefix $(BUILD)/,$(TESTS))
CLI   := $(BUILD)/kindling-fetch-file

.PHONY: all test sanitize clean test_no_verify_off
all: $(BINS) $(CLI)

$(BUILD)/test_get: test_get.c $(MOD_SRCS) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $(EXTRA) -ffunction-sections -Wl,--gc-sections -o $@ $< $(GET_EXTRA) $(MOD_SRCS) $(EXPAT_LIBS)

$(BUILD)/%: %.c $(MOD_SRCS) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $(EXTRA) -ffunction-sections -Wl,--gc-sections -o $@ $< $(MOD_SRCS) $(EXPAT_LIBS)

# The whole CLI with the file backend (what test_cli.sh drives).
$(CLI): $(SRC)/main.c $(MOD_SRCS) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $(EXTRA) -o $@ $(SRC)/main.c $(MOD_SRCS) $(EXPAT_LIBS)

# Review Focus 5: no option, env var or fallback turns TLS verification off.
test_no_verify_off:
	@! grep -nE 'SSL_VERIFY(PEER|HOST)[^;]*0L|CURLOPT_SSL_VERIFY[A-Z]*, *0' $(SRC)/*.c
	@echo "  test_no_verify_off                               ok"

test: $(BINS) $(CLI)
	@set -e; for t in $(BINS); do $(RUNENV) ./$$t; done
	@$(MAKE) --no-print-directory test_no_verify_off
	@$(RUNENV) sh ./test_cli.sh $(CLI)
	@echo "ALL FETCH TESTS PASSED ($(BUILD))"

sanitize:
	@$(MAKE) --no-print-directory test BUILD=san EXTRA="$(SANFLAGS)" \
	    RUNENV="ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1"

clean:
	rm -rf $(TESTS) kindling-fetch-file san
