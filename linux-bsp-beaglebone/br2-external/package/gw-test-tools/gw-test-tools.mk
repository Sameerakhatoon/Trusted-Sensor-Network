################################################################################
#
# gw-test-tools
#
################################################################################

GW_TEST_TOOLS_VERSION = $(shell git -C $(BR2_EXTERNAL_GATEWAY_PATH) describe --tags --dirty --always 2>/dev/null || echo unknown)
GW_TEST_TOOLS_SITE = $(BR2_EXTERNAL_GATEWAY_PATH)/../test/guest
GW_TEST_TOOLS_SITE_METHOD = local
GW_TEST_TOOLS_LICENSE = Apache-2.0
GW_TEST_TOOLS_LICENSE_FILES = LICENSE

define GW_TEST_TOOLS_INSTALL_TARGET_CMDS
	$(INSTALL) -d $(TARGET_DIR)/usr/libexec/gw-test
	$(INSTALL) -m 0755 $(@D)/*.sh $(@D)/*.py $(TARGET_DIR)/usr/libexec/gw-test/
	$(INSTALL) -D -m 0755 $(BR2_EXTERNAL_GATEWAY_PATH)/../tools/node_sim.py \
		$(TARGET_DIR)/usr/libexec/gw-test/node_sim.py
endef

$(eval $(generic-package))
