################################################################################
#
# rt-bench
#
################################################################################

RT_BENCH_VERSION = $(shell git -C $(BR2_EXTERNAL_GATEWAY_PATH) describe --tags --dirty --always 2>/dev/null || echo unknown)
RT_BENCH_SITE = $(BR2_EXTERNAL_GATEWAY_PATH)/../tools/rt-bench
RT_BENCH_SITE_METHOD = local
RT_BENCH_LICENSE = Apache-2.0
RT_BENCH_LICENSE_FILES = LICENSE

define RT_BENCH_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/run-latency.sh $(TARGET_DIR)/usr/bin/run-latency.sh
	$(INSTALL) -D -m 0755 $(@D)/load-profile.sh $(TARGET_DIR)/usr/bin/load-profile.sh
endef

$(eval $(generic-package))
