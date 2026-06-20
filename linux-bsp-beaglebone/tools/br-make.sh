#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
#
# Build one gateway image with Buildroot, the polite way on a shared machine.
#
#   tools/br-make.sh <defconfig> [make targets...]
#   tools/br-make.sh qemu_arm_gateway_defconfig
#   tools/br-make.sh bbb_gateway_defconfig linux-rebuild all
#
# - Buildroot 2026.02.3 is fetched and verified by tools/br-fetch.sh into
#   $BR_DIR (default ~/bsp-build/buildroot-2026.02.3)
# - output goes to $BR_OUT/<name> (default ~/bsp-build/out/<name>)
# - downloads are shared in $BR2_DL_DIR (default ~/embedded/.br-dl)
# - the build runs under nice -n 10 and flock /tmp/embedded-heavy.lock;
#   per-package parallelism is capped by BR2_JLEVEL=6 in the fragments
# - signing keys come from $GW_KEYS (default ~/.gw-keys), never the repo
set -eu

top=$(cd "$(dirname "$0")/.." && pwd)

# Buildroot refuses a PATH with spaces; WSL appends Windows directories
# (/mnt/c/Program Files/...), so keep only the Linux entries.
PATH=$(printf '%s' "$PATH" | tr ':' '\n' | grep -v -e ' ' -e '^/mnt/' | paste -sd: -)
export PATH
defconfig=${1:?usage: br-make.sh <defconfig> [targets...]}
shift
name=${defconfig%_defconfig}

BR_DIR=${BR_DIR:-$HOME/bsp-build/buildroot-2026.02.3}
BR_OUT=${BR_OUT:-$HOME/bsp-build/out}
out=$BR_OUT/$name
export BR2_DL_DIR=${BR2_DL_DIR:-$HOME/embedded/.br-dl}

GW_KEYS=${GW_KEYS:-$HOME/.gw-keys}
export GW_FIT_KEY_DIR=${GW_FIT_KEY_DIR:-$GW_KEYS/fit}
export GW_FIT_KEY_NAME=${GW_FIT_KEY_NAME:-gw-fit-2026}
export GW_RAUC_CERT=${GW_RAUC_CERT:-$GW_KEYS/pki/rauc-ca/signing.crt}
export GW_RAUC_KEY=${GW_RAUC_KEY:-$GW_KEYS/pki/rauc-ca/signing.key}
export GW_RAUC_KEYRING=${GW_RAUC_KEYRING:-$GW_KEYS/pki/rauc-ca/keyring.pem}

[ -d "$BR_DIR" ] || "$top/tools/br-fetch.sh" "$(dirname "$BR_DIR")"
"$top/tools/gen-defconfigs.sh" --check

mkdir -p "$out"
if [ ! -f "$out/.config" ] || [ "$top/br2-external/configs/$defconfig" -nt "$out/.config" ]; then
	make -C "$BR_DIR" O="$out" BR2_EXTERNAL="$top/br2-external" "$defconfig"
fi

# uboot-tools from the bootloader's U-Boot source (board/common/override.mk):
# the same tarball, checked against the hash the uboot package uses
ubver=$(sed -n 's/^BR2_TARGET_UBOOT_CUSTOM_VERSION_VALUE="\(.*\)"/\1/p' "$out/.config")
if [ -n "$ubver" ] && [ ! -f "$out/gw-uboot-src/.gw-$ubver" ]; then
	tarball=$BR2_DL_DIR/uboot/u-boot-$ubver.tar.bz2
	[ -f "$tarball" ] || make -C "$BR_DIR" O="$out" uboot-source
	want=$(awk -v f="u-boot-$ubver.tar.bz2" '$1 == "sha256" && $3 == f { print $2 }' \
		"$top/br2-external/patches/uboot/uboot.hash")
	have=$(sha256sum "$tarball" | cut -d' ' -f1)
	[ -n "$want" ] && [ "$want" = "$have" ] || { echo "br-make: $tarball does not match uboot.hash" >&2; exit 1; }
	rm -rf "$out/gw-uboot-src"
	mkdir -p "$out/gw-uboot-src"
	tar -xjf "$tarball" -C "$out/gw-uboot-src" --strip-components=1
	touch "$out/gw-uboot-src/.gw-$ubver"
fi

# GW_LOCK overrides the shared lock file only when the coordinator says so
exec flock "${GW_LOCK:-/tmp/embedded-heavy.lock}" nice -n 10 make -C "$BR_DIR" O="$out" \
	${GW_JLEVEL:+BR2_JLEVEL=$GW_JLEVEL} "$@"
