################################################################################
#
# kindling-powerd
#
################################################################################

KINDLING_POWERD_VERSION = $(KINDLING_GIT_VERSION)
KINDLING_POWERD_SITE = $(BR2_EXTERNAL_CODE_KINDLING_PATH)/src/kindling-powerd
KINDLING_POWERD_SITE_METHOD = local
KINDLING_POWERD_LICENSE = MIT

define KINDLING_POWERD_BUILD_CMDS
	$(KINDLING_MAKE_ENV) $(MAKE) -C $(@D) clean
	$(KINDLING_MAKE_ENV) $(MAKE) -C $(@D) all
endef

define KINDLING_POWERD_INSTALL_TARGET_CMDS
	$(KINDLING_MAKE_ENV) $(MAKE) -C $(@D) install DESTDIR=$(TARGET_DIR) PREFIX=/usr
endef

$(eval $(generic-package))
