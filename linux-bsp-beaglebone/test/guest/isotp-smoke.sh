#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# T-QEMU-02: kernel can-isotp moves 4095-byte PDUs, with 0xCC padding and
# the node's flow control (BS 8, STmin 1 ms), between the two emulated CAN
# controllers on QEMU's can-bus (can0 = gateway, can1 = node side), and on
# vcan0 inside the guest.
set -eu
modprobe can-isotp
modprobe vcan 2>/dev/null || true
ip link add dev vcan0 type vcan 2>/dev/null || true
ip link set vcan0 up
pass=0
for pair in "can0 can1" "vcan0 vcan0"; do
	set -- $pair
	head -c 4095 /dev/urandom >/tmp/pdu.bin
	od -An -tx1 -v /tmp/pdu.bin | tr -s ' \n' ' ' | sed 's/^ //' >/tmp/pdu.hex
	# receiver: node side, listens on 0x7E0, answers flow control on 0x7E8
	# (BusyBox here has no timeout applet, so a watchdog subshell ends it)
	isotprecv -s 7E8 -d 7E0 -p CC:CC -b 8 -m 01 "$2" >/tmp/rx.hex &
	rpid=$!
	(sleep 60; kill $rpid 2>/dev/null) &
	wpid=$!
	# the emulator is slow to start a program; the receiver must be bound
	# before the first frame or the sender's flow-control wait expires
	sleep 5
	isotpsend -s 7E0 -d 7E8 -p CC:CC "$1" </tmp/pdu.hex
	wait $rpid || true
	kill $wpid 2>/dev/null || true
	# isotprecv prints upper-case hex, od lower-case
	if [ "$(tr -s ' \n' ' ' </tmp/rx.hex | tr 'a-f' 'A-F' | sed 's/^ //; s/ $//')" = \
	     "$(tr 'a-f' 'A-F' </tmp/pdu.hex | sed 's/ $//')" ]; then
		echo "T-QEMU-02 $1 -> $2: 4095 bytes OK"
		pass=$((pass + 1))
	else
		echo "T-QEMU-02 $1 -> $2: MISMATCH"
	fi
done
[ $pass -eq 2 ] && echo "T-QEMU-02 PASS" || { echo "T-QEMU-02 FAIL"; exit 1; }
