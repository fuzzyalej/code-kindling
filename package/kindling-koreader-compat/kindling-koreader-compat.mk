################################################################################
#
# kindling-koreader-compat
#
################################################################################

KINDLING_KOREADER_COMPAT_VERSION = $(KINDLING_GIT_VERSION)
KINDLING_KOREADER_COMPAT_SITE = $(BR2_EXTERNAL_CODE_KINDLING_PATH)/src/kindling-koreader-compat
KINDLING_KOREADER_COMPAT_SITE_METHOD = local
KINDLING_KOREADER_COMPAT_LICENSE = MIT

define KINDLING_KOREADER_COMPAT_BUILD_CMDS
	$(KINDLING_MAKE_ENV) $(MAKE) -C $(@D) clean
	$(KINDLING_MAKE_ENV) $(MAKE) -C $(@D) all
endef

define KINDLING_KOREADER_COMPAT_INSTALL_TARGET_CMDS
	$(KINDLING_MAKE_ENV) $(MAKE) -C $(@D) install DESTDIR=$(TARGET_DIR) PREFIX=/usr
endef

$(eval $(generic-package))
