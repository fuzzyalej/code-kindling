################################################################################
#
# kindling-launcher
#
################################################################################

KINDLING_LAUNCHER_VERSION = $(KINDLING_GIT_VERSION)
# The launcher's Makefile builds ../libkindle-eink itself (sub-make), so the
# local site is the whole src/ tree; we build in kindling-launcher/.
KINDLING_LAUNCHER_SITE = $(BR2_EXTERNAL_CODE_KINDLING_PATH)/src
KINDLING_LAUNCHER_SITE_METHOD = local
KINDLING_LAUNCHER_LICENSE = MIT
KINDLING_LAUNCHER_DEPENDENCIES = freetype libkindle-eink host-pkgconf

define KINDLING_LAUNCHER_BUILD_CMDS
	$(KINDLING_MAKE_ENV) $(MAKE) -C $(@D)/kindling-launcher clean
	$(KINDLING_MAKE_ENV) $(MAKE) -C $(@D)/kindling-launcher all \
		$(KINDLING_FREETYPE_FLAGS) KINDLING_VERSION="$(KINDLING_GIT_VERSION)"
endef

define KINDLING_LAUNCHER_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/kindling-launcher/kindling-launcher \
		$(TARGET_DIR)/usr/bin/kindling-launcher
endef

$(eval $(generic-package))
