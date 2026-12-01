################################################################################
#
# kindling-reader-fonts (Literata + Inter static TTFs for kindling-reader)
#
################################################################################

# Literata is the main source, Inter an extra download. Both are the fonts
# the reader spike measured on the device (docs/DEVICE-FACTS.md).
KINDLING_READER_FONTS_VERSION = 3.103
KINDLING_READER_FONTS_SOURCE = $(KINDLING_READER_FONTS_VERSION).zip
KINDLING_READER_FONTS_SITE = https://github.com/googlefonts/literata/releases/download/$(KINDLING_READER_FONTS_VERSION)
KINDLING_READER_FONTS_INTER_VERSION = 4.1
KINDLING_READER_FONTS_EXTRA_DOWNLOADS = \
	https://github.com/rsms/inter/releases/download/v$(KINDLING_READER_FONTS_INTER_VERSION)/Inter-$(KINDLING_READER_FONTS_INTER_VERSION).zip
KINDLING_READER_FONTS_LICENSE = OFL-1.1
KINDLING_READER_FONTS_LICENSE_FILES = literata/OFL.txt inter/LICENSE.txt
KINDLING_READER_FONTS_INSTALL_TARGET = YES

KINDLING_READER_FONTS_STYLES = Regular Bold Italic BoldItalic
# Not KINDLING_READER_FONTS_DIR: that is the package build dir in
# generic-package (the first build installed the fonts into it).
KINDLING_READER_FONT_PATH = $(TARGET_DIR)/usr/share/kindling/fonts/reader

# Only the 8 static TTFs we install: Literata's default optical size
# (fonts/ttf/Literata-*.ttf, not the 7pt/36pt/72pt cuts or the variable
# fonts) and Inter's extras/ttf (not Inter.ttc or the variable fonts).
define KINDLING_READER_FONTS_EXTRACT_CMDS
	$(UNZIP) -o -d $(@D)/literata $(KINDLING_READER_FONTS_DL_DIR)/$(KINDLING_READER_FONTS_SOURCE) \
		OFL.txt $(foreach s,$(KINDLING_READER_FONTS_STYLES),fonts/ttf/Literata-$(s).ttf)
	$(UNZIP) -o -d $(@D)/inter $(KINDLING_READER_FONTS_DL_DIR)/Inter-$(KINDLING_READER_FONTS_INTER_VERSION).zip \
		LICENSE.txt $(foreach s,$(KINDLING_READER_FONTS_STYLES),extras/ttf/Inter-$(s).ttf)
endef

define KINDLING_READER_FONTS_INSTALL_TARGET_CMDS
	for s in $(KINDLING_READER_FONTS_STYLES); do \
		$(INSTALL) -D -m 0644 $(@D)/literata/fonts/ttf/Literata-$$s.ttf \
			$(KINDLING_READER_FONT_PATH)/Literata-$$s.ttf && \
		$(INSTALL) -D -m 0644 $(@D)/inter/extras/ttf/Inter-$$s.ttf \
			$(KINDLING_READER_FONT_PATH)/Inter-$$s.ttf || exit 1; \
	done
	$(INSTALL) -D -m 0644 $(@D)/literata/OFL.txt $(KINDLING_READER_FONT_PATH)/OFL-Literata.txt
	$(INSTALL) -D -m 0644 $(@D)/inter/LICENSE.txt $(KINDLING_READER_FONT_PATH)/OFL-Inter.txt
endef

$(eval $(generic-package))
