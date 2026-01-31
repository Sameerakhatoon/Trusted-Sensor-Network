#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# Build MCUboot for the STM32F407 Discovery in both direct-XIP and
# swap-using-move modes, for the M10 comparison (SB-CMP-01). Output goes to
# build/mcuboot/<mode>/ (gitignored). HIL-20 flashes the ELF from there.
#
# This script does not invent anything. If west or a Zephyr workspace is
# missing it prints the exact install commands (docs/comparison.md section 8)
# and exits non-zero. It never writes a number into results.md; HIL-20 does
# that after a real build and a real measurement.
set -uo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
REPO="$(cd "$HERE/../.." && pwd)"
OUT="$REPO/build/mcuboot"
APP="$HERE/app"
: "${ZEPHYRPROJECT:=$HOME/zephyrproject}"

die() { echo "ERROR: $*" >&2; exit 2; }

if ! command -v west >/dev/null 2>&1; then
	cat >&2 <<'EOF'
west is not on PATH (activate ~/zephyr-venv). See docs/comparison.md section 8.
To install (no sudo needed; the measured build used Zephyr v3.7.0, MCUboot v2.1.0):

  python3 -m venv ~/zephyr-venv && . ~/zephyr-venv/bin/activate && pip install west
  west init -m https://github.com/zephyrproject-rtos/zephyr --mr v3.7.0 ~/zephyrproject
  cd ~/zephyrproject && west update && west zephyr-export
  pip install -r ~/zephyrproject/zephyr/scripts/requirements.txt
  export ZEPHYR_TOOLCHAIN_VARIANT=gnuarmemb GNUARMEMB_TOOLCHAIN_PATH=/usr

Then re-run this script.
EOF
	exit 2
fi

[ -d "$ZEPHYRPROJECT/zephyr" ] || die "no Zephyr workspace at $ZEPHYRPROJECT (set ZEPHYRPROJECT or run 'west init'; see above)"
[ -d "$ZEPHYRPROJECT/bootloader/mcuboot" ] || die "MCUboot module missing under $ZEPHYRPROJECT/bootloader/mcuboot (run 'west update')"

export ZEPHYR_BASE="$ZEPHYRPROJECT/zephyr"
# Use the GNU Arm Embedded toolchain already on the machine unless the caller
# set up the Zephyr SDK.
: "${ZEPHYR_TOOLCHAIN_VARIANT:=gnuarmemb}"
: "${GNUARMEMB_TOOLCHAIN_PATH:=/usr}"
export ZEPHYR_TOOLCHAIN_VARIANT GNUARMEMB_TOOLCHAIN_PATH

build_mode() {
	mode="$1"; frag="$2"; overlay="$3"
	echo "== building MCUboot comparison: $mode"
	rm -rf "$OUT/$mode"
	flock /tmp/embedded-heavy.lock nice -n 10 \
	west build -b stm32f4_disco --sysbuild -d "$OUT/$mode" "$APP" -- \
		-DSB_CONFIG_BOOTLOADER_MCUBOOT=y \
		-DSB_CONFIG_BOOT_SIGNATURE_TYPE_ED25519=y \
		-Dmcuboot_EXTRA_CONF_FILE="$HERE/$frag" \
		-Dmcuboot_EXTRA_DTC_OVERLAY_FILE="$HERE/boards/$overlay" \
		-DEXTRA_DTC_OVERLAY_FILE="$HERE/boards/$overlay;$HERE/boards/app_code_partition.overlay" \
		|| die "west build failed for $mode"
	# Record the MCUboot bootloader size the same way size_report.py measures
	# this bootloader (text + data from the ELF).
	size "$OUT/$mode/mcuboot/zephyr/zephyr.elf" 2>/dev/null | tee "$OUT/$mode/mcuboot.size.txt"
}

mkdir -p "$OUT"
build_mode direct-xip direct-xip.conf stm32f4_disco_directxip.overlay
build_mode swap-move  swap-move.conf  stm32f4_disco_swapmove.overlay

echo "built: $OUT/direct-xip and $OUT/swap-move"
echo "next: TSN_HIL=1 pytest test/hil/test_hil_protect.py -k hil20   (on the bench)"
