#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# T-QEMU-06: the AS7341 driver against i2c-stub.
#
# i2c-stub is a plain register file: it has no SMUX, no integration and no
# interrupt. A background loop plays the device's two behaviours the driver
# waits for: it clears SMUXEN (ENABLE bit 4) after the driver sets it, and
# keeps AVALID (STATUS2 bit 6) set. With the loop still completing SMUX
# commands but no longer setting AVALID, the driver's -EIO timeout path is
# exercised. These tests prove register sequences and the ABI, not sensor
# behaviour (spec 6.7 gotchas).
set -u
fail() {
	echo "T-QEMU-06 FAIL: $*"
	[ -s "${EMU_LOG:-}" ] && sed 's/^/emulator: /' "$EMU_LOG"
	kill "${EMU:-}" 2>/dev/null
	exit 1
}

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

# Play the device: clear SMUXEN once the driver sets it and, with the
# argument "avalid", keep AVALID set. as7341_emu.py polls every 1 ms through
# the SMBus ioctl; a shell loop of i2cget and i2cset was slower under TCG
# than the driver's 100 ms SMUX timeout.
EMU_READY=/run/as7341-emu.ready
EMU_LOG=/run/as7341-emu.log
emulate() {
	rm -f "$EMU_READY"
	python3 "$(dirname "$0")/as7341_emu.py" "$bus" "$1" "$EMU_READY" 2>"$EMU_LOG" &
	EMU=$!
	# python3 starts in seconds under TCG: read only once the loop runs
	wait_for '[ -e "$EMU_READY" ]' || fail "emulator not running: $(cat "$EMU_LOG")"
}
stop_emulate() { kill "$EMU"; wait "$EMU" 2>/dev/null; EMU=""; }
# A read whose SMUX load timed out is tried again, up to 5 times: on a
# starved single-core TCG guest the emulator process is not always
# scheduled inside the driver's 100 ms SMUX window. Every retry is printed,
# and any other failure fails at once.
read_raw() {
	for try in 1 2 3 4 5; do
		dmesg -C
		if v=$(cat "$dev/$1"); then
			echo "$v"
			return 0
		fi
		dmesg | grep -q "SMUX command timed out" || return 1
		echo "retry $try: SMUX load of $1 timed out under TCG" >&2
	done
	return 1
}

# 3. a direct read with the device loop running
emulate avalid
set_reg 0x94 0x00
set_reg 0x95 0x34
set_reg 0x96 0x12
v=$(read_raw in_intensity0_raw) || fail "read F1"
[ "$v" = 4660 ] || fail "F1 read $v, want 4660"
# phase LO SMUX image in RAM, then the write command in CFG6
[ "$(get_reg 0x00)" = 0x30 ] && [ "$(get_reg 0x13)" = 0x06 ] || fail "SMUX LO image"
[ "$(get_reg 0xaf)" = 0x10 ] || fail "SMUX write command"
read_raw in_intensity4_raw >/dev/null || fail "read F5"
[ "$(get_reg 0x03)" = 0x40 ] && [ "$(get_reg 0x0e)" = 0x24 ] || fail "SMUX HI image"
echo "ok 3: direct reads, SMUX images for both phases"

# 4. integration time and scale through the GTS tables: doubling the time
# from 50.04 ms must halve the gain (128x, field 0x08, to 64x, field 0x07)
# so that the scale stays the same
scale0=$(cat "$dev/scale") || fail "read scale"
echo 0.100080 >"$dev/integration_time" || fail "set integration time"
[ "$(get_reg 0x81)" = 0x23 ] || fail "ATIME for 100.08 ms"
[ "$(get_reg 0xaa)" = 0x07 ] || fail "gain field $(get_reg 0xaa) after the time change, want 0x07"
[ "$(cat "$dev/scale")" = "$scale0" ] || fail "scale changed with the integration time"
grep -q "0.400320" "$dev/integration_time_available" || fail "times available"
s=$(cat "$dev/scale_available" | wc -w)
[ "$s" -gt 10 ] || fail "scales available"
echo "ok 4: integration time and scale"

# 5. -EIO when the device never reports valid data (2 x t_int + 20 ms).
# The loop keeps completing SMUX commands but stops setting AVALID, so the
# read gets past the SMUX load (F2 needs phase LO, and F5 was read last)
# and fails in the AVALID poll, not in the SMUX timeout.
stop_emulate
emulate noavalid
set_reg 0xa3 0x00
set_reg 0x80 0x01
# as in read_raw(): an attempt whose SMUX load timed out under TCG never
# reached the AVALID poll, so it is tried again (at most 5 times)
for try in 1 2 3 4 5; do
	dmesg -C
	err=$(cat "$dev/in_intensity1_raw" 2>&1 >/dev/null) && fail "read without AVALID succeeded"
	dmesg | grep -q "SMUX command timed out" || break
	echo "retry $try: SMUX load timed out under TCG before the AVALID poll" >&2
	[ "$try" = 5 ] && fail "SMUX timed out 5 times: the AVALID path was not reached"
done
echo "$err" | grep -qiE "i/o error|input/output error" || fail "read failed with '$err', want EIO"
stop_emulate
echo "ok 5: timeout returns -EIO"

# 6. unbind with no warning
dmesg -C
deldev
sleep 5
dmesg | grep -qiE "WARNING|BUG|Oops" && fail "warning on unbind"
echo "ok 6: unbind clean"
modprobe -r i2c-stub
echo "T-QEMU-06 PASS"
