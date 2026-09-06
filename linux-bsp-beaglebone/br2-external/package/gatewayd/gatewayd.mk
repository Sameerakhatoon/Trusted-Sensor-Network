################################################################################
#
# gatewayd
#
################################################################################

GATEWAYD_VERSION = $(shell git -C $(BR2_EXTERNAL_GATEWAY_PATH) describe --tags --dirty --always 2>/dev/null || echo unknown)
GATEWAYD_SITE = $(BR2_EXTERNAL_GATEWAY_PATH)/../gatewayd
GATEWAYD_SITE_METHOD = local
GATEWAYD_LICENSE = Apache-2.0 (gatewayd, tsn-image), MIT (unity, fff, tests only)
GATEWAYD_LICENSE_FILES = LICENSE third_party/tsn-image/LICENSE
GATEWAYD_CPE_ID_VENDOR = tsn_lab
GATEWAYD_DEPENDENCIES = sqlite openssl
GATEWAYD_CONF_OPTS = -DGATEWAYD_BUILD_TESTS=OFF -DGATEWAYD_WERROR=ON

ifeq ($(BR2_PACKAGE_MOSQUITTO),y)
GATEWAYD_DEPENDENCIES += mosquitto
GATEWAYD_CONF_OPTS += -DGATEWAYD_WITH_MQTT=ON
else
GATEWAYD_CONF_OPTS += -DGATEWAYD_WITH_MQTT=OFF
endif

define GATEWAYD_USERS
	gatewayd -1 gatewayd -1 * /data/gatewayd - can,gwadmin gateway daemon
endef

define GATEWAYD_INSTALL_INIT_SYSTEMD
	$(INSTALL) -D -m 0644 $(@D)/systemd/gatewayd.service \
		$(TARGET_DIR)/usr/lib/systemd/system/gatewayd.service
	$(INSTALL) -D -m 0644 $(@D)/systemd/gw-health.service \
		$(TARGET_DIR)/usr/lib/systemd/system/gw-health.service
	$(INSTALL) -D -m 0644 $(@D)/systemd/gatewayd.tmpfiles \
		$(TARGET_DIR)/usr/lib/tmpfiles.d/gatewayd.conf
endef

$(eval $(cmake-package))
