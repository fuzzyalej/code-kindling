################################################################################
#
# libkindle-eink (static library, staging only)
#
################################################################################

LIBKINDLE_EINK_VERSION = $(KINDLING_GIT_VERSION)
LIBKINDLE_EINK_SITE = $(BR2_EXTERNAL_CODE_KINDLING_PATH)/src/libkindle-eink
LIBKINDLE_EINK_SITE_METHOD = local
LIBKINDLE_EINK_LICENSE = MIT, Bitstream-Vera (kindle-cellfont.h)
LIBKINDLE_EINK_LICENSE_FILES = LICENSE.DejaVu
LIBKINDLE_EINK_DEPENDENCIES = freetype host-pkgconf
LIBKINDLE_EINK_INSTALL_STAGING = YES
LIBKINDLE_EINK_INSTALL_TARGET = NO

# The local source dir may contain host objects from `make test`: always
# start clean.
define LIBKINDLE_EINK_BUILD_CMDS
	$(KINDLING_MAKE_ENV) $(MAKE) -C $(@D) clean
	$(KINDLING_MAKE_ENV) $(MAKE) -C $(@D) $(KINDLING_FREETYPE_FLAGS)
endef

define LIBKINDLE_EINK_INSTALL_STAGING_CMDS
	$(KINDLING_MAKE_ENV) $(MAKE) -C $(@D) install DESTDIR=$(STAGING_DIR) PREFIX=/usr
endef

$(eval $(generic-package))
