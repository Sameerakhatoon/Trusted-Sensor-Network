#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
#
# Buildroot post-build script, shared by every board (BSP-BR-03).
#   $1      target directory
#   $2      board: bbb or qemu (BR2_ROOTFS_POST_SCRIPT_ARGS)
# Environment from Buildroot: BINARIES_DIR, BUILD_DIR, HOST_DIR, BR2_CONFIG,
# BR2_EXTERNAL_GATEWAY_PATH. Keys come from the environment (BSP-BR-07):
#   GW_FIT_KEY_DIR, GW_FIT_KEY_NAME   FIT signing key (required)
#   GW_RAUC_KEYRING                   RAUC CA keyring (required)
# tools/br-make.sh sets them from ~/.gw-keys; a missing key fails the build.
set -eu

target=$1
board=$2
ext=$BR2_EXTERNAL_GATEWAY_PATH
common=$ext/board/common
bdir=$ext/board/$board

die() { echo "post-build: $*" >&2; exit 1; }
cfg() { grep -q "^$1=y" "$BR2_CONFIG"; }

# 1. Version: /etc/os-release VERSION_ID from git describe
# Before the first v* tag, "git describe --always" gives a bare hash, which
# the RAUC version hook (check-version.sh, sort -V) cannot order: use
# 0.0.0-<commits>-g<hash> instead, so versions grow along the history.
version=$(git -C "$ext" describe --tags --match 'v[0-9]*' --dirty 2>/dev/null) ||
	version=0.0.0-$(git -C "$ext" rev-list --count HEAD)-g$(git -C "$ext" rev-parse --short HEAD)$(git -C "$ext" diff --quiet HEAD -- 2>/dev/null || echo -dirty)
version=${version#v}
sed -i '/^VERSION_ID=/d; /^VERSION=/d; /^GATEWAY_BOARD=/d' "$target/usr/lib/os-release"
{
	echo "VERSION_ID=$version"
	echo "VERSION=\"$version ($board)\""
	echo "GATEWAY_BOARD=$board"
} >>"$target/usr/lib/os-release"
echo "$version" >"$BINARIES_DIR/gateway-version"

# 2. U-Boot environment location, identical on both boards because the
#    QEMU SD card mirrors the BeagleBone SD card layout
install -m 0644 "$common/fw_env.config" "$target/etc/fw_env.config"

# 3. Mount points: / read-only, /data read-write outside both slots
mkdir -p "$target/data"
sed -i '\#[[:space:]]/data[[:space:]]#d' "$target/etc/fstab"
# no x-systemd.device-timeout: the device waits DefaultDeviceTimeoutSec
# (systemd's 90 s on the boards, 20 min in the QEMU overlay, whose emulated
# SD card is slow)
echo "/dev/mmcblk0p4	/data	ext4	rw,noatime,nosuid,nodev,x-systemd.growfs	0	2" >>"$target/etc/fstab"

# 4. RAUC: board compatible string and the CA keyring
compatible="gateway-$board"
mkdir -p "$target/etc/rauc"   # the rauc package installs no /etc/rauc
sed "s/@COMPATIBLE@/$compatible/" "$common/rauc/system.conf.in" >"$target/etc/rauc/system.conf"
[ -n "${GW_RAUC_KEYRING:-}" ] && [ -f "$GW_RAUC_KEYRING" ] || die "GW_RAUC_KEYRING not set or missing"
install -D -m 0644 "$GW_RAUC_KEYRING" "$target/etc/rauc/keyring.pem"
echo "$compatible" >"$BINARIES_DIR/gateway-compatible"

# The keyring is the production one unless a test key is used; gw-health
# refuses to mark a debug image good while this marker exists (spec 6.12)
rm -f "$target/etc/rauc/keyring-production"
[ "${GW_PRODUCTION_KEYS:-0}" = 1 ] && touch "$target/etc/rauc/keyring-production"

# 5. Debug images announce themselves
if grep -q 'linux-debug.fragment' "$BR2_CONFIG"; then
	printf '\n*** DEBUG KERNEL: not for production ***\n\n' >>"$target/etc/issue"
	touch "$target/etc/gateway-debug-image"
fi

# 6. Signed FIT into /boot of this slot image (VB-FIT-01)
[ -n "${GW_FIT_KEY_DIR:-}" ] && [ -f "$GW_FIT_KEY_DIR/${GW_FIT_KEY_NAME:-gw-fit-2026}.key" ] \
	|| die "GW_FIT_KEY_DIR/GW_FIT_KEY_NAME not set or key missing"
keyname=${GW_FIT_KEY_NAME:-gw-fit-2026}
fitwork=$BUILD_DIR/gateway-fit
rm -rf "$fitwork"
mkdir -p "$fitwork"
cp "$BINARIES_DIR/zImage" "$fitwork/"
linuxdir=$(ls -d "$BUILD_DIR"/linux-[0-9]* | grep -v headers | head -n1)

case $board in
bbb)
	cp "$BINARIES_DIR/am335x-boneblack.dtb" "$fitwork/"
	for o in bbb-dcan1 bbb-i2c2-as7341 bbb-gw-status; do
		cp "$linuxdir/arch/arm/boot/dts/ti/omap/$o.dtbo" "$fitwork/"
	done
	;;
qemu)
	# QEMU has no in-kernel board DTS; build the dumped machine DTS and the
	# overlay with the kernel's include directory, like the kernel would.
	cpp -nostdinc -undef -x assembler-with-cpp -I "$linuxdir/include" \
		"$bdir/dts/qemu-virt-gateway.dts" | \
		"$HOST_DIR/bin/dtc" -q -@ -I dts -O dtb -o "$fitwork/qemu-virt-gateway.dtb" -
	cpp -nostdinc -undef -x assembler-with-cpp -I "$linuxdir/include" \
		"$bdir/dts/qemu-gw-status.dtso" | \
		"$HOST_DIR/bin/dtc" -q -@ -I dts -O dtb -o "$fitwork/qemu-gw-status.dtbo" -
	# Keep a copy for tests that compare the applied tree
	cp "$fitwork/qemu-virt-gateway.dtb" "$fitwork/qemu-gw-status.dtbo" "$BINARIES_DIR/"
	;;
*) die "unknown board $board" ;;
esac

cp "$bdir/fit/gateway.its" "$fitwork/"
mkdir -p "$target/boot"
# Sign and check with the tools built alongside the target U-Boot, the
# same version as the verifier. Buildroot 2026.02's host uboot-tools
# (2025.10) produced an unsigned FIT here without an error, and its
# fit_check_sign still printed "Signature check OK"; U-Boot on the target
# then refused to boot. So also check, independently, that the signed
# configuration really carries a signature value.
ubtools=$(ls -d "$BUILD_DIR"/uboot-[0-9]*/tools | head -n1)
[ -x "$ubtools/mkimage" ] || die "no mkimage from the U-Boot build in $ubtools"
# SOURCE_DATE_EPOCH keeps the FIT timestamp reproducible (BSP-BR-06)
(cd "$fitwork" && SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH:-0} \
	"$ubtools/mkimage" -f gateway.its -k "$GW_FIT_KEY_DIR" -g "$keyname" \
	-r fitImage) >"$fitwork/mkimage.log"
"$ubtools/dumpimage" -l "$fitwork/fitImage" >"$fitwork/dumpimage.log"
if grep -q "Sign value:   unavailable" "$fitwork/dumpimage.log" ||
	! grep -q "Sign value:" "$fitwork/dumpimage.log"; then
	die "the FIT configuration was not signed"
fi
"$ubtools/fit_check_sign" -f "$fitwork/fitImage" -k "$BINARIES_DIR/u-boot.dtb" \
	>"$fitwork/fit_check_sign.log" 2>&1 || {
	cat "$fitwork/fit_check_sign.log" >&2
	die "fit_check_sign failed: the FIT does not verify against u-boot.dtb"
}
grep -q "Signature check OK" "$fitwork/fit_check_sign.log" ||
	die "fit_check_sign did not report a good signature"
install -m 0644 "$fitwork/fitImage" "$target/boot/fitImage"
cp "$fitwork/fitImage" "$BINARIES_DIR/fitImage"
echo "post-build: signed FIT for $board with key $keyname, version $version"
