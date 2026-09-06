################################################################################
#
# bugdemo
#
################################################################################

BUGDEMO_VERSION = $(shell git -C $(BR2_EXTERNAL_GATEWAY_PATH) describe --tags --dirty --always 2>/dev/null || echo unknown)
BUGDEMO_SITE = $(BR2_EXTERNAL_GATEWAY_PATH)/../kernel/drivers/bugdemo
BUGDEMO_SITE_METHOD = local
BUGDEMO_LICENSE = GPL-2.0-only
BUGDEMO_LICENSE_FILES = COPYING

$(eval $(kernel-module))
$(eval $(generic-package))
