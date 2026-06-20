# SPDX-License-Identifier: Apache-2.0
#
# Package overrides (BR2_PACKAGE_OVERRIDE_FILE): packages built from a newer
# source than Buildroot 2026.02.3 ships. The sources, their hashes and the
# reason for each are in override-sources.txt; tools/br-make.sh extracts
# them into $(BASE_DIR)/gw-src/<name>.
#
# An overridden package reports its version as "custom"; the CPE version is
# set explicitly so the SBOM and the CVE check see the real version.
GW_SRC ?= $(BASE_DIR)/gw-src

# uboot-tools: fw_printenv/fw_setenv in the image, mkimage on the build
# machine, from the bootloader's own U-Boot 2026.10 (Buildroot: 2025.10)
UBOOT_TOOLS_OVERRIDE_SRCDIR = $(GW_SRC)/uboot-tools
HOST_UBOOT_TOOLS_OVERRIDE_SRCDIR = $(GW_SRC)/uboot-tools
UBOOT_TOOLS_CPE_ID_VERSION = 2026.10
HOST_UBOOT_TOOLS_CPE_ID_VERSION = 2026.10

# OpenSSL 3.6.5 in the image (Buildroot: 3.6.2; CVE-2026-35189 and others)
LIBOPENSSL_OVERRIDE_SRCDIR = $(GW_SRC)/libopenssl
LIBOPENSSL_CPE_ID_VERSION = 3.6.5

# util-linux 2.42.2 in the image (Buildroot: 2.41.4; CVE-2026-13595); the
# libraries package builds from the same source
UTIL_LINUX_OVERRIDE_SRCDIR = $(GW_SRC)/util-linux
UTIL_LINUX_LIBS_OVERRIDE_SRCDIR = $(GW_SRC)/util-linux
UTIL_LINUX_CPE_ID_VERSION = 2.42.2
UTIL_LINUX_LIBS_CPE_ID_VERSION = 2.42.2
