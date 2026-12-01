################################################################################
#
# kindling-reader
#
################################################################################

KINDLING_READER_VERSION = $(KINDLING_GIT_VERSION)
# Like the launcher: the Makefile builds ../libkindle-eink itself and
# compiles ../kindling-launcher/util.c, so the local site is the whole src/
# tree; we build in kindling-reader/.
KINDLING_READER_SITE = $(BR2_EXTERNAL_CODE_KINDLING_PATH)/src
KINDLING_READER_SITE_METHOD = local
KINDLING_READER_LICENSE = MIT (sources), AGPL-3.0+ (binary, links MuPDF)
# freetype: headers only (FREETYPE_CFLAGS); the FT_* code links against the
# FreeType bundled in libmupdf-third (package/kindling-mupdf/README.md).
KINDLING_READER_DEPENDENCIES = kindling-mupdf freetype libkindle-eink host-pkgconf

# MUPDF_LIBS = KINDLING_MUPDF_TARGET_LIBS (xcflags.mk): static MuPDF from
# staging, never -lfreetype. The local source dir may hold host objects
# from `make test`: always start clean.
define KINDLING_READER_BUILD_CMDS
	$(KINDLING_MAKE_ENV) $(MAKE) -C $(@D)/kindling-reader clean
	$(KINDLING_MAKE_ENV) $(MAKE) -C $(@D)/kindling-reader all \
		$(KINDLING_FREETYPE_FLAGS) \
		MUPDF_CFLAGS="$(KINDLING_MUPDF_TARGET_CFLAGS)" \
		MUPDF_LIBS="$(KINDLING_MUPDF_TARGET_LIBS)" \
		KINDLING_VERSION="$(KINDLING_GIT_VERSION)"
endef

define KINDLING_READER_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/kindling-reader/kindling-reader \
		$(TARGET_DIR)/usr/bin/kindling-reader
endef

$(eval $(generic-package))
