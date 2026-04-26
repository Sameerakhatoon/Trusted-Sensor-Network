#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
#
# Start the QEMU stand-in for the gateway board.
#
#   run-qemu.sh [options] <images-dir>
#     --sd FILE        SD card image (default: <images-dir>/sdcard.img)
#     --vcan IFACE     also bridge the emulated CAN bus to a host SocketCAN
#                      interface (needs vcan on the host)
#     --serial SPEC    QEMU -serial argument (default: mon:stdio)
#     --dumpdtb FILE   write the machine's devicetree and exit
#     --pidfile FILE   write QEMU's pid (used by the power-cut tests)
#     --extra "ARGS"   extra QEMU arguments
#
# The machine is fixed here, once, because U-Boot's control DTB and the
# kernel DTB in the FIT are both made from a dump of exactly this machine
# (board/qemu/dts/qemu-virt-gateway.dts). Change the machine, regenerate
# the dump with --dumpdtb.
#
# Devices and what they stand in for on the BeagleBone:
#   sdhci-pci + sd-card     the micro SD card on MMC0 (same partitions,
#                           same raw U-Boot environment offsets)
#   kvaser_pci (can0)       DCAN1, the gateway's CAN controller
#   kvaser_pci (can1)       a second controller on the same emulated bus,
#                           used by the node simulator inside the guest
#   virtio-net              the cpsw Ethernet port
set -eu

sd=""
vcan=""
serial="mon:stdio"
dumpdtb=""
pidfile=""
extra=""
while [ $# -gt 1 ]; do
	case "$1" in
	--sd) sd=$2; shift 2 ;;
	--vcan) vcan=$2; shift 2 ;;
	--serial) serial=$2; shift 2 ;;
	--dumpdtb) dumpdtb=$2; shift 2 ;;
	--pidfile) pidfile=$2; shift 2 ;;
	--extra) extra=$2; shift 2 ;;
	*) echo "unknown option $1" >&2; exit 2 ;;
	esac
done
images=${1:?usage: run-qemu.sh [options] <images-dir>}
[ -n "$sd" ] || sd="$images/sdcard.img"

machine="virt,highmem=off,gic-version=2"
[ -n "$dumpdtb" ] && machine="$machine,dumpdtb=$dumpdtb"

set -- -M "$machine" -cpu cortex-a15 -smp 1 -m 1024 \
	-nographic -serial "$serial" \
	-device sdhci-pci -drive if=none,id=gwsd,file="$sd",format=raw \
	-device sd-card,drive=gwsd \
	-netdev user,id=net0 -device virtio-net-pci,netdev=net0 \
	-object can-bus,id=canbus0 \
	-device kvaser_pci,canbus=canbus0 \
	-device kvaser_pci,canbus=canbus0

if [ -n "$vcan" ]; then
	set -- "$@" -object can-host-socketcan,id=canhost0,if="$vcan",canbus=canbus0
fi
if [ -n "$pidfile" ]; then
	set -- "$@" -pidfile "$pidfile"
fi
if [ -z "$dumpdtb" ]; then
	# U-Boot's control DTB (machine dump plus the FIT public key) goes in
	# through QEMU, the "prior stage" of qemu_arm
	set -- "$@" -bios "$images/u-boot.bin" -dtb "$images/u-boot.dtb"
fi
# shellcheck disable=SC2086
exec qemu-system-arm "$@" $extra
