################################################################################
#
# kindling-cacert (Mozilla's CA bundle, curl's pinned extract)
#
################################################################################

# To refresh: pick a newer date from https://curl.se/docs/caextract.html,
# bump the version, put the sha256 of the new file (curl publishes
# cacert-<date>.pem.sha256 next to it; check it matches your own sha256sum)
# in kindling-cacert.hash. See src/kindling-fetch/README.md ("CA bundle").
KINDLING_CACERT_VERSION = 2026-11-05
KINDLING_CACERT_SOURCE = cacert-$(KINDLING_CACERT_VERSION).pem
KINDLING_CACERT_SITE = https://curl.se/ca
KINDLING_CACERT_LICENSE = MPL-2.0
KINDLING_CACERT_INSTALL_TARGET = YES

# A single PEM file: nothing to extract or build.
define KINDLING_CACERT_EXTRACT_CMDS
	cp $(KINDLING_CACERT_DL_DIR)/$(KINDLING_CACERT_SOURCE) $(@D)/
endef

define KINDLING_CACERT_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0644 $(@D)/$(KINDLING_CACERT_SOURCE) \
		$(TARGET_DIR)/etc/ssl/certs/ca-certificates.crt
endef

$(eval $(generic-package))
