################################################################################
#
# runit
#
################################################################################

RUNIT_VERSION = 2.1.2
RUNIT_SITE = http://smarden.org/runit
RUNIT_LICENSE = BSD-3-Clause
RUNIT_LICENSE_FILES = package/COPYING
# Tarball unpacks to admin/runit-2.1.2/
RUNIT_STRIP_COMPONENTS = 2

RUNIT_PROGRAMS = chpst runit runit-init runsv runsvchdir runsvdir sv svlogd utmpset

# runit's djb-style build runs feature-test programs ("choose clr"), which
# cannot work when cross-compiling.  Running them fails, so choose falls back
# to the .h1 variant: correct for hasshsgr.h (glibc setgroups takes gid_t)
# and uint64.h (32-bit unsigned long on ARM).  For iopause.h we want poll(),
# so only compile+link the probe.  chkshsgr is a host sanity check: drop it.
define RUNIT_CONFIGURE_CMDS
	echo "$(TARGET_CC) $(TARGET_CFLAGS)" > $(@D)/src/conf-cc
	echo "$(TARGET_CC) $(TARGET_LDFLAGS)" > $(@D)/src/conf-ld
	$(SED) 's~^\t./chkshsgr || ( cat warn-shsgr; exit 1 )$$~\ttrue~' $(@D)/src/Makefile
	$(SED) 's~choose clr trypoll~choose cl trypoll~' $(@D)/src/Makefile
	$(SED) 's~ar cr ~$(TARGET_AR) cr ~; s~ranlib "~$(TARGET_RANLIB) "~' $(@D)/src/print-ar.sh
endef

define RUNIT_BUILD_CMDS
	$(TARGET_MAKE_ENV) $(MAKE1) -C $(@D)/src
endef

define RUNIT_INSTALL_TARGET_CMDS
	for p in $(RUNIT_PROGRAMS); do \
		$(INSTALL) -D -m 0755 $(@D)/src/$$p $(TARGET_DIR)/sbin/$$p || exit 1; \
	done
endef

$(eval $(generic-package))
