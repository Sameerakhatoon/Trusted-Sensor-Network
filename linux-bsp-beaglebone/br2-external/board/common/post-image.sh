#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
#
# Buildroot post-image script, shared by every board (BSP-BR-05).
#   $1  images directory (BINARIES_DIR)
#   $2  board: bbb or qemu
# Produces sdcard.img (and emmc.img for the BeagleBone) with genimage, and
# gateway-<version>.raucb signed with the RAUC signing key from
#   GW_RAUC_CERT, GW_RAUC_KEY, GW_RAUC_KEYRING   (required, BSP-BR-07)
set -eu

images=$1
board=$2
ext=$BR2_EXTERNAL_GATEWAY_PATH
bdir=$ext/board/$board
die() { echo "post-image: $*" >&2; exit 1; }

version=$(cat "$images/gateway-version")
compatible=$(cat "$images/gateway-compatible")

# Initial redundant U-Boot environment: two 128 KiB copies holding only the
# variables the writeable list lets U-Boot import.
envtxt=$(mktemp)
printf 'slot=A\nupgrade_available=0\nbootcount=0\n' >"$envtxt"
"$HOST_DIR/bin/mkenvimage" -r -s 0x20000 -o "$images/uboot-env-copy.bin" "$envtxt"
cat "$images/uboot-env-copy.bin" "$images/uboot-env-copy.bin" >"$images/uboot-env.bin"
rm -f "$envtxt" "$images/uboot-env-copy.bin"

# Empty /data filesystem; systemd grows it to the partition on first boot
rm -f "$images/data.ext4"
datadir=$(mktemp -d)
"$HOST_DIR/sbin/mkfs.ext4" -q -L data -E root_owner=0:0 -d "$datadir" \
	"$images/data.ext4" 256M
rmdir "$datadir"

run_genimage() {
	tmp=$BUILD_DIR/genimage.tmp
	rm -rf "$tmp"
	"$HOST_DIR/bin/genimage" --rootpath "$TARGET_DIR" --tmppath "$tmp" \
		--inputpath "$images" --outputpath "$images" --config "$1"
}
run_genimage "$bdir/genimage-sd.cfg"
# exactly 2 GiB: QEMU's sd-card needs a power-of-two size, and a real
# 2 GB card is at least that (the image stays sparse)
truncate -s 2G "$images/sdcard.img"
[ -f "$bdir/genimage-emmc.cfg" ] && run_genimage "$bdir/genimage-emmc.cfg"

# Signed RAUC bundle (verity format) of the rootfs
for v in GW_RAUC_CERT GW_RAUC_KEY GW_RAUC_KEYRING; do
	eval "f=\${$v:-}"
	[ -n "$f" ] && [ -f "$f" ] || die "$v not set or missing"
done
bwork=$BUILD_DIR/gateway-bundle
rm -rf "$bwork"
mkdir -p "$bwork"
cp "$images/rootfs.ext4" "$bwork/rootfs.ext4"
cat >"$bwork/manifest.raucm" <<EOF
[update]
compatible=$compatible
version=$version
description=Gateway root filesystem $version ($board)
build=$(date -u -d "@${SOURCE_DATE_EPOCH:-0}" +%Y%m%d%H%M%S)

[bundle]
format=verity

[image.rootfs]
filename=rootfs.ext4
EOF
bundle="$images/gateway-$version.raucb"
rm -f "$bundle"
"$HOST_DIR/bin/rauc" bundle --cert="$GW_RAUC_CERT" --key="$GW_RAUC_KEY" \
	--keyring="$GW_RAUC_KEYRING" "$bwork" "$bundle"
ln -sf "$(basename "$bundle")" "$images/gateway.raucb"

(cd "$images" && sha256sum sdcard.img fitImage "$(basename "$bundle")" >SHA256SUMS)
echo "post-image: $board images for $version in $images"
