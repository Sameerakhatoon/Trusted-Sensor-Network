#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# T-QEMU-06: the AS7341 driver against i2c-stub.
#
# i2c-stub is a plain register file: it has no SMUX, no integration and no
# interrupt. A background loop plays the device's two behaviours the driver
# waits for: it clears SMUXEN (ENABLE bit 4) after the driver sets it, and
# keeps AVALID (STATUS2 bit 6) set. With the loop stopped, the driver's
# -EIO timeout path is exercised. These tests prove register sequences and
# the ABI, not sensor behaviour (spec 6.7 gotchas).
set -u
fail() { echo "T-QEMU-06 FAIL: $*"; kill "${EMU:-}" 2>/dev/null; exit 1; }

modprobe -r i2c-stub 2>/dev/null
modprobe i2c-stub chip_addr=0x39 || fail "i2c-stub"
bus=$(i2cdetect -l | awk '/SMBus stub/ { sub("i2c-", "", $1); print $1; exit }')
[ -n "$bus" ] || fail "no stub bus"
set_reg() { i2cset -f -y "$bus" 0x39 "$1" "$2"; }
get_reg() { i2cget -f -y "$bus" 0x39 "$1"; }
newdev() { echo as7341 0x39 >/sys/bus/i2c/devices/i2c-$bus/new_device; }
deldev() { echo 0x39 >/sys/bus/i2c/devices/i2c-$bus/delete_device; }
# poll rather than sleep a fixed time: probing is slow in the emulator
wait_for() { for _ in $(seq 1 60); do eval "$1" && return 0; sleep 1; done; return 1; }
as7341_dev() {
	dev=""
	for d in /sys/bus/iio/devices/iio:device*; do
		[ "$(cat "$d/name" 2>/dev/null)" = as7341 ] && dev=$d
	done
	[ -n "$dev" ]
}

# 1. wrong ID: probe must fail with -ENODEV
set_reg 0x92 0x00
dmesg -C
newdev
wait_for 'dmesg | grep -q "unexpected ID 0x00"' || fail "wrong ID not rejected"
# (not "ls | xargs -r grep": xargs exits 0 on empty input, a false failure)
grep -l as7341 /sys/bus/iio/devices/*/name 2>/dev/null && fail "bound with a wrong ID"
deldev
echo "ok 1: wrong ID rejected"

# 2. right ID (0x09 in bits 7:2): probes, registers channels and labels
set_reg 0x92 0x24
newdev
wait_for as7341_dev || fail "no IIO device after probe"
[ "$(cat "$dev/in_intensity3_label")" = F4_515nm ] || fail "label F4"
[ -e "$dev/in_intensity_clear_raw" ] && [ -e "$dev/in_intensity_ir_raw" ] || fail "clear/NIR channels"
[ "$(get_reg 0x81)" = 0x11 ] || fail "ATIME default (17)"
[ "$(get_reg 0xca)" = 0xe7 ] && [ "$(get_reg 0xcb)" = 0x03 ] || fail "ASTEP 999"
[ "$(get_reg 0xaa)" = 0x08 ] || fail "gain default 128x"
echo "ok 2: probe, channels, labels, defaults"

# 3. a direct read with the device loop running
( while :; do
	v=$(get_reg 0x80)
	case $(( v & 0x10 )) in 16) set_reg 0x80 $(( v & ~0x10 )) ;; esac
	set_reg 0xa3 0x40
	sleep 0.01
done ) &
EMU=$!
set_reg 0x94 0x00
set_reg 0x95 0x34
set_reg 0x96 0x12
v=$(cat "$dev/in_intensity0_raw") || fail "read F1"
[ "$v" = 4660 ] || fail "F1 read $v, want 4660"
# phase LO SMUX image in RAM, then the write command in CFG6
[ "$(get_reg 0x00)" = 0x30 ] && [ "$(get_reg 0x13)" = 0x06 ] || fail "SMUX LO image"
[ "$(get_reg 0xaf)" = 0x10 ] || fail "SMUX write command"
cat "$dev/in_intensity4_raw" >/dev/null || fail "read F5"
[ "$(get_reg 0x03)" = 0x40 ] && [ "$(get_reg 0x0e)" = 0x24 ] || fail "SMUX HI image"
echo "ok 3: direct reads, SMUX images for both phases"

# 4. integration time and scale through the GTS tables
echo 0.100080 >"$dev/integration_time" || fail "set integration time"
[ "$(get_reg 0x81)" = 0x23 ] || fail "ATIME for 100.08 ms"
grep -q "0.400320" "$dev/integration_time_available" || fail "times available"
s=$(cat "$dev/scale_available" | wc -w)
[ "$s" -gt 10 ] || fail "scales available"
echo "ok 4: integration time and scale"

# 5. -EIO when the device never reports valid data (2 x t_int + 20 ms)
kill "$EMU"
wait "$EMU" 2>/dev/null
set_reg 0xa3 0x00
set_reg 0x80 0x01
if cat "$dev/in_intensity1_raw" 2>/dev/null; then fail "read without AVALID succeeded"; fi
echo "ok 5: timeout returns -EIO"

# 6. unbind with no warning
dmesg -C
deldev
sleep 5
dmesg | grep -qiE "WARNING|BUG|Oops" && fail "warning on unbind"
echo "ok 6: unbind clean"
modprobe -r i2c-stub
echo "T-QEMU-06 PASS"
