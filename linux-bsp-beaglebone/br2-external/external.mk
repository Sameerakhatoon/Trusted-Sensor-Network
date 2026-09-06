# SPDX-License-Identifier: Apache-2.0
#
# Every package in this tree, plus one U-Boot hook shared by the
# BeagleBone and QEMU images.

include $(sort $(wildcard $(BR2_EXTERNAL_GATEWAY_PATH)/package/*/*.mk))

# The FIT public key has to be inside U-Boot's control DTB when U-Boot is
# built, but Buildroot builds U-Boot long before the post-build script runs.
# The key is therefore generated once (tools/pki/mk-fit-key.sh), converted
# to a public-only .dtsi and committed. This hook copies that .dtsi next to
# every directory U-Boot compiles control DTBs from, where the
# CONFIG_DEVICE_TREE_INCLUDES line in board/common/uboot.fragment picks it
# up. It also installs the QEMU board's control DTS, which is not in
# U-Boot's tree.
# GW_FIT_PUBKEY_DTSI lets CI point at a scratch .dtsi for its throwaway key
# instead of rewriting the committed dev-key file; the default is the
# committed one.
GATEWAY_FIT_PUBKEY_DTSI = $(if $(GW_FIT_PUBKEY_DTSI),$(GW_FIT_PUBKEY_DTSI),$(BR2_EXTERNAL_GATEWAY_PATH)/board/common/fit/gw-fit-pubkey.dtsi)
GATEWAY_QEMU_UBOOT_DTS = $(BR2_EXTERNAL_GATEWAY_PATH)/board/qemu/dts/qemu-virt-gateway.dts

define GATEWAY_UBOOT_INSTALL_FIT_PUBKEY
	$(INSTALL) -D -m 0644 $(GATEWAY_FIT_PUBKEY_DTSI) \
		$(@D)/arch/arm/dts/gw-fit-pubkey.dtsi
	$(INSTALL) -D -m 0644 $(GATEWAY_FIT_PUBKEY_DTSI) \
		$(@D)/dts/upstream/src/arm/ti/omap/gw-fit-pubkey.dtsi
	$(INSTALL) -D -m 0644 $(GATEWAY_QEMU_UBOOT_DTS) \
		$(@D)/arch/arm/dts/qemu-virt-gateway.dts
endef
UBOOT_POST_PATCH_HOOKS += GATEWAY_UBOOT_INSTALL_FIT_PUBKEY

# With OF_BOARD (QEMU) U-Boot builds its control DTB as dts/dt.dtb but no
# u-boot.dtb; name it u-boot.dtb so both boards install the same file,
# which post-build checks the FIT against and run-qemu.sh passes with -dtb.
define GATEWAY_UBOOT_NAME_CONTROL_DTB
	if [ ! -f $(@D)/u-boot.dtb ] && [ -f $(@D)/dts/dt.dtb ]; then \
		cp $(@D)/dts/dt.dtb $(@D)/u-boot.dtb; \
	fi
endef
UBOOT_POST_BUILD_HOOKS += GATEWAY_UBOOT_NAME_CONTROL_DTB
