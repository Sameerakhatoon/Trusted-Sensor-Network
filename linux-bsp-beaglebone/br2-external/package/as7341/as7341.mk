################################################################################
#
# as7341
#
################################################################################

AS7341_VERSION = $(shell git -C $(BR2_EXTERNAL_GATEWAY_PATH) describe --tags --dirty --always 2>/dev/null || echo unknown)
AS7341_SITE = $(BR2_EXTERNAL_GATEWAY_PATH)/../kernel/drivers/as7341
AS7341_SITE_METHOD = local
AS7341_LICENSE = GPL-2.0-only
AS7341_LICENSE_FILES = COPYING

$(eval $(kernel-module))
$(eval $(generic-package))
