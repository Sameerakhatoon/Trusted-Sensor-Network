#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
#
# Build U-Boot 2026.10's sandbox (U-Boot as a Linux program) with the
# gateway's verified-boot settings, for T-UB-01 to T-UB-04.
#
#   build-sandbox.sh <u-boot source> <output dir>
#
# sandbox_defconfig plus the verified-boot part of board/common/uboot.fragment:
# signed FITs, no legacy images, no bootz or booti. The environment, MMC and
# board options of the fragment do not apply to the sandbox.
set -eu
src=${1:?u-boot source}
out=${2:?output dir}
top=$(cd "$(dirname "$0")/../.." && pwd)
mkdir -p "$out"
frag=$out/vboot.fragment
grep -E '^(CONFIG_FIT|CONFIG_RSA|# CONFIG_LEGACY_IMAGE_FORMAT|# CONFIG_CMD_BOOT[ZI]|CONFIG_OF_LIBFDT_OVERLAY)' \
	"$top/br2-external/board/common/uboot.fragment" >"$frag"
# The sandbox keeps its EFI loader (its own unit tests link against it),
# but authenticated capsules need efitools, which the build machine lacks
echo "# CONFIG_EFI_CAPSULE_AUTHENTICATE is not set" >>"$frag"
cat "$frag"
make -C "$src" O="$out" sandbox_defconfig >/dev/null
"$src/scripts/kconfig/merge_config.sh" -m -O "$out" "$out/.config" "$frag" >/dev/null
make -C "$src" O="$out" olddefconfig >/dev/null
flock "${GW_LOCK:-/tmp/embedded-heavy.lock}" nice -n 10 make -C "$src" O="$out" NO_SDL=1 -j5 >"$out/build.log" 2>&1 ||
	{ tail -30 "$out/build.log"; exit 1; }
grep -E '^(CONFIG_FIT_SIGNATURE|# CONFIG_LEGACY_IMAGE_FORMAT|# CONFIG_CMD_BOOTZ)' "$out/.config"
ls -la "$out/u-boot" "$out/u-boot.dtb"
