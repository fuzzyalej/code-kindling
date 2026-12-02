################################################################################
#
# kindling-fetch
#
################################################################################

KINDLING_FETCH_VERSION = $(KINDLING_GIT_VERSION)
# The Makefile compiles ../kindling-launcher/fsops.c and util.c, so the local
# site is the whole src/ tree; we build in kindling-fetch/.
KINDLING_FETCH_SITE = $(BR2_EXTERNAL_CODE_KINDLING_PATH)/src
KINDLING_FETCH_SITE_METHOD = local
KINDLING_FETCH_LICENSE = MIT (sources, vendored jsmn)
KINDLING_FETCH_LICENSE_FILES = kindling-fetch/LICENSE.jsmn
KINDLING_FETCH_DEPENDENCIES = libcurl mbedtls expat kindling-cacert host-pkgconf

# NET=curl: the real HTTPS backend (the host tests use NET=file). The local
# source dir may hold host objects from `make test`: always start clean.
define KINDLING_FETCH_BUILD_CMDS
	$(KINDLING_MAKE_ENV) $(MAKE) -C $(@D)/kindling-fetch clean
	$(KINDLING_MAKE_ENV) $(MAKE) -C $(@D)/kindling-fetch all NET=curl \
		CURL_CFLAGS="`$(PKG_CONFIG_HOST_BINARY) --cflags libcurl`" \
		CURL_LIBS="`$(PKG_CONFIG_HOST_BINARY) --libs libcurl`" \
		EXPAT_LIBS="`$(PKG_CONFIG_HOST_BINARY) --libs expat`" \
		KINDLING_VERSION="$(KINDLING_GIT_VERSION)"
endef

define KINDLING_FETCH_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/kindling-fetch/kindling-fetch \
		$(TARGET_DIR)/usr/bin/kindling-fetch
endef

$(eval $(generic-package))
