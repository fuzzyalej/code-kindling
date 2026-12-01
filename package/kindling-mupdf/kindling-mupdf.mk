################################################################################
#
# kindling-mupdf (MuPDF with bundled third-party libs, static, staging only)
#
################################################################################

include $(BR2_EXTERNAL_CODE_KINDLING_PATH)/package/kindling-mupdf/xcflags.mk

# Same upstream tarball (and hash) as Buildroot's mupdf package, shared
# download directory.
KINDLING_MUPDF_SOURCE = mupdf-$(KINDLING_MUPDF_VERSION)-source.tar.lz
KINDLING_MUPDF_SITE = https://mupdf.com/downloads/archive
KINDLING_MUPDF_DL_SUBDIR = mupdf
KINDLING_MUPDF_LICENSE = AGPL-3.0+
KINDLING_MUPDF_LICENSE_FILES = COPYING
KINDLING_MUPDF_CPE_ID_VENDOR = artifex
KINDLING_MUPDF_CPE_ID_PRODUCT = mupdf
KINDLING_MUPDF_INSTALL_STAGING = YES
KINDLING_MUPDF_INSTALL_TARGET = NO

# MuPDF reads XCFLAGS/XLIBS, not CFLAGS/LIBS.
KINDLING_MUPDF_MAKE_ENV = $(TARGET_MAKE_ENV) $(TARGET_CONFIGURE_OPTS) \
	XCFLAGS="$(TARGET_CFLAGS) $(KINDLING_MUPDF_XCFLAGS)" \
	XLIBS="$(TARGET_LDFLAGS)"

define KINDLING_MUPDF_BUILD_CMDS
	$(KINDLING_MUPDF_MAKE_ENV) $(MAKE) -C $(@D) $(KINDLING_MUPDF_MAKE_OPTS) \
		prefix=/usr libs
endef

define KINDLING_MUPDF_INSTALL_STAGING_CMDS
	$(KINDLING_MUPDF_MAKE_ENV) $(MAKE) -C $(@D) $(KINDLING_MUPDF_MAKE_OPTS) \
		prefix=/usr DESTDIR="$(STAGING_DIR)" install-libs
endef

$(eval $(generic-package))
