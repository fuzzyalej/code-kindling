################################################################################
#
# kindling-splash
#
################################################################################

KINDLING_SPLASH_VERSION = $(KINDLING_GIT_VERSION)
KINDLING_SPLASH_SITE = $(BR2_EXTERNAL_CODE_KINDLING_PATH)/src/kindling-splash
KINDLING_SPLASH_SITE_METHOD = local
KINDLING_SPLASH_LICENSE = MIT, Bitstream-Vera (font.h)
KINDLING_SPLASH_LICENSE_FILES = LICENSE.DejaVu
KINDLING_SPLASH_DEPENDENCIES = libkindle-eink

# Links against the staged libkindle-eink (package/libkindle-eink); only its
# framebuffer/EPDC objects are pulled in, so no FreeType. The art (art.h,
# from assets/splash.txt) and the bitmap font (font.h) are committed in
# src/kindling-splash.
define KINDLING_SPLASH_BUILD_CMDS
	$(KINDLING_MAKE_ENV) $(MAKE) -C $(@D) clean
	$(KINDLING_MAKE_ENV) $(MAKE) -C $(@D) all \
		KINDLE_EINK_PREFIX=$(STAGING_DIR)/usr \
		KINDLING_VERSION="$(KINDLING_GIT_VERSION)"
endef

define KINDLING_SPLASH_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/kindling-splash $(TARGET_DIR)/usr/bin/kindling-splash
endef

$(eval $(generic-package))
