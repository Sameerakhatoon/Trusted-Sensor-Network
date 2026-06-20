# SPDX-License-Identifier: Apache-2.0
#
# Package overrides (BR2_PACKAGE_OVERRIDE_FILE).
#
# uboot-tools: fw_printenv/fw_setenv in the image, mkimage and friends on the
# build machine. Buildroot 2026.02 packages them at 2025.10, a second and
# older U-Boot next to the 2026.10 bootloader, and the CVE check matched the
# image's copy against CVE-2026-46728 (FIT signature bypass before 2026.04).
# Both are built from the bootloader's own U-Boot 2026.10 source instead:
# tools/br-make.sh extracts the same tarball the bootloader uses, checked
# against patches/uboot/uboot.hash, into $(BASE_DIR)/gw-uboot-src.
#
# An overridden package reports its version as "custom"; the CPE version is
# set explicitly so the SBOM and the CVE check still see 2026.10.
GW_UBOOT_SRC ?= $(BASE_DIR)/gw-uboot-src
GW_UBOOT_VERSION ?= 2026.10

UBOOT_TOOLS_OVERRIDE_SRCDIR = $(GW_UBOOT_SRC)
HOST_UBOOT_TOOLS_OVERRIDE_SRCDIR = $(GW_UBOOT_SRC)
UBOOT_TOOLS_CPE_ID_VERSION = $(GW_UBOOT_VERSION)
HOST_UBOOT_TOOLS_CPE_ID_VERSION = $(GW_UBOOT_VERSION)
