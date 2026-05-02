################################################################################
#
# gw-status
#
################################################################################

GW_STATUS_VERSION = $(shell git -C $(BR2_EXTERNAL_GATEWAY_PATH) describe --tags --dirty --always 2>/dev/null || echo unknown)
GW_STATUS_SITE = $(BR2_EXTERNAL_GATEWAY_PATH)/../kernel/drivers/gw-status
GW_STATUS_SITE_METHOD = local
GW_STATUS_LICENSE = GPL-2.0-only
GW_STATUS_LICENSE_FILES = LICENSE

define GW_STATUS_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0644 $(@D)/90-gw-status.rules \
		$(TARGET_DIR)/usr/lib/udev/rules.d/90-gw-status.rules
	$(INSTALL) -D -m 0644 $(@D)/gw-recovery.service \
		$(TARGET_DIR)/usr/lib/systemd/system/gw-recovery.service
endef

$(eval $(kernel-module))
$(eval $(generic-package))
