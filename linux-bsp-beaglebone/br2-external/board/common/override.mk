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

# U-Boot 2026.10's "tools-only" target builds mkeficapsule, which links
# against GnuTLS PKCS#11 (gnutls_pkcs11_*, used unconditionally in
# tools/mkeficapsule.c). Buildroot builds host-gnutls --without-p11-kit, so
# on a clean build the mkeficapsule link fails with undefined references.
# (Existing output trees hid this because their host-uboot-tools was built
# from Buildroot's 2025.10 before the override.) The gateway does not use
# UEFI capsule updates, and the target uboot-tools does not select
# mkeficapsule, so drop it. The pre-build hook deletes the hostprogs line so
# tools-only does not build mkeficapsule, and, because Buildroot's
# HOST_UBOOT_TOOLS_INSTALL_CMDS still installs tools/mkeficapsule
# unconditionally, drops a small refusing stub there for the install to copy.
# tools-only never touches the stray file, so it survives to the install step;
# nothing in the gateway ever runs it.
define GW_UBOOT_TOOLS_NO_MKEFICAPSULE
	$(SED) '/hostprogs-always.*TOOLS_MKEFICAPSULE.*mkeficapsule/d' $(@D)/tools/Makefile
	printf '#!/bin/sh\necho "mkeficapsule: not built for the gateway (no UEFI capsule support)" >&2\nexit 1\n' \
		> $(@D)/tools/mkeficapsule
	chmod 0755 $(@D)/tools/mkeficapsule
endef
HOST_UBOOT_TOOLS_PRE_BUILD_HOOKS += GW_UBOOT_TOOLS_NO_MKEFICAPSULE
UBOOT_TOOLS_PRE_BUILD_HOOKS += GW_UBOOT_TOOLS_NO_MKEFICAPSULE

# U-Boot 2026.10's env/flags.c references CONFIG_ENV_FLAGS_LIST_STATIC through
# ENV_FLAGS_LIST_STATIC (include/env_flags.h) with no empty fallback, so the
# host/target "envtools" build (fw_printenv/fw_setenv) fails to compile when
# Buildroot's minimal tools autoconf.h does not define it:
#   env/flags.c:321: expected ')' before 'CONFIG_ENV_FLAGS_LIST_STATIC'
# Define it in the generated tools config with the gateway's writeable-env
# list (board/common/uboot.fragment), so fw_setenv enforces the same list the
# bootloader does. (Again hidden until the 2026.10 override is built clean.)
define GW_UBOOT_TOOLS_ENV_FLAGS
	echo '#define CONFIG_ENV_FLAGS_LIST_STATIC "slot:sw,upgrade_available:dw,bootcount:dw"' \
		>> $(@D)/include/generated/autoconf.h
endef
HOST_UBOOT_TOOLS_PRE_BUILD_HOOKS += GW_UBOOT_TOOLS_ENV_FLAGS
UBOOT_TOOLS_PRE_BUILD_HOOKS += GW_UBOOT_TOOLS_ENV_FLAGS

# OpenSSL 3.6.5 in the image (Buildroot: 3.6.2; CVE-2026-35189 and others)
LIBOPENSSL_OVERRIDE_SRCDIR = $(GW_SRC)/libopenssl
LIBOPENSSL_CPE_ID_VERSION = 3.6.5

# util-linux 2.42.2 in the image (Buildroot: 2.41.4; CVE-2026-13595); the
# libraries package builds from the same source
UTIL_LINUX_OVERRIDE_SRCDIR = $(GW_SRC)/util-linux
UTIL_LINUX_LIBS_OVERRIDE_SRCDIR = $(GW_SRC)/util-linux
UTIL_LINUX_CPE_ID_VERSION = 2.42.2
UTIL_LINUX_LIBS_CPE_ID_VERSION = 2.42.2
