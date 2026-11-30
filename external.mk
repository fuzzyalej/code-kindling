# Code Kindling BR2_EXTERNAL tree.

# Shared by our in-repo packages (src/*): version from git, and the cross
# toolchain passed as *environment* so the projects' Makefiles still append
# their own flags (CFLAGS += ...) and pick CC/AR (origin "environment").
KINDLING_GIT_VERSION := $(shell git -C $(BR2_EXTERNAL_CODE_KINDLING_PATH) describe --always --tags --dirty 2>/dev/null || echo dev)
KINDLING_MAKE_ENV = $(TARGET_MAKE_ENV) \
	CROSS_COMPILE="$(TARGET_CROSS)" CC="$(TARGET_CC)" AR="$(TARGET_AR)" \
	CFLAGS="$(TARGET_CFLAGS)" LDFLAGS="$(TARGET_LDFLAGS)" \
	PKG_CONFIG="$(PKG_CONFIG_HOST_BINARY)"
KINDLING_FREETYPE_FLAGS = \
	FREETYPE_CFLAGS="`$(PKG_CONFIG_HOST_BINARY) --cflags freetype2`" \
	FREETYPE_LIBS="`$(PKG_CONFIG_HOST_BINARY) --libs freetype2`"

# Pull in every package/<name>/<name>.mk
include $(sort $(wildcard $(BR2_EXTERNAL_CODE_KINDLING_PATH)/package/*/*.mk))

# Host workaround: Buildroot 2024.02's host-mkpasswd needs <crypt.h> and
# -lcrypt, i.e. the host's libcrypt/libxcrypt *development* package.  If the
# host only has the runtime (libcrypt.so.1), provide a header shim and a
# linker symlink inside $(HOST_DIR).  (Hooks are expanded at build time, so
# appending here after the package's eval is fine.)
define KINDLING_HOST_CRYPT_SHIM
	if ! echo '#include <crypt.h>' | $(HOSTCC) -E -x c - >/dev/null 2>&1; then \
		lib=$$(ldconfig -p 2>/dev/null | sed -n 's/.*libcrypt\.so\.1 .*=> //p' | head -n 1); \
		test -n "$$lib" || { echo "host has no libcrypt.so.1: install libcrypt-dev / libxcrypt-devel"; exit 1; }; \
		$(INSTALL) -D -m 0644 $(BR2_EXTERNAL_CODE_KINDLING_PATH)/board/host/crypt.h $(HOST_DIR)/include/crypt.h; \
		mkdir -p $(HOST_DIR)/lib; \
		ln -sf $$lib $(HOST_DIR)/lib/libcrypt.so; \
	fi
endef
HOST_MKPASSWD_PRE_BUILD_HOOKS += KINDLING_HOST_CRYPT_SHIM
