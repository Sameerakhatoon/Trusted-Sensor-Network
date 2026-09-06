#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# The fixed load profile of RT-LAT-03, identical for every kernel.
#   load-profile.sh start|stop
# CAN at 90 % bus load comes from the PC adapter (cangen) and iperf3 from
# the PC; this script starts the on-board parts and records what it ran.
#
# The AS7341 buffer load: an IIO buffer has one reader. When gatewayd runs
# it already holds the buffer and reads it continuously, which is the load
# wanted, so no second reader is started (it would fail with EBUSY). Only
# without gatewayd does this script read the buffer itself.
#
# RT_DATA, IIO_DEVICES, DEV_DIR and PIDFILE can be overridden for host tests.
set -eu
pidfile=${PIDFILE:-/run/rt-bench-load.pids}
data=${RT_DATA:-/data/rt}
iio=${IIO_DEVICES:-/sys/bus/iio/devices}
dev=${DEV_DIR:-/dev}

as7341_dev() {
	for n in "$iio"/iio:device*/name; do
		[ -f "$n" ] || continue
		if [ "$(cat "$n")" = as7341 ]; then
			basename "$(dirname "$n")"
			return 0
		fi
	done
	return 1
}

case "${1:-}" in
start)
	mkdir -p "$data"
	: >"$pidfile"
	# background jobs get no stdout, so a caller reading ours sees it end
	stress-ng --cpu 1 --io 1 --vm 1 --vm-bytes 64M --quiet >/dev/null 2>&1 &
	echo $! >>"$pidfile"
	( while :; do hackbench -s 512 -l 200 -g 2; done ) >/dev/null 2>&1 &
	echo $! >>"$pidfile"
	( while :; do dd if=/dev/zero of="$data/ddtest" bs=1M count=16 oflag=direct; done ) \
		>/dev/null 2>&1 &
	echo $! >>"$pidfile"
	if systemctl is-active -q gatewayd 2>/dev/null; then
		echo "iio load: gatewayd holds the AS7341 buffer"
	elif d=$(as7341_dev) && [ -e "$iio/$d/buffer/enable" ]; then
		cat "$dev/$d" >/dev/null 2>&1 &
		echo $! >>"$pidfile"
		echo "iio load: reading $dev/$d"
	else
		echo "iio load: none (no AS7341 buffer)"
	fi
	echo "load started: $(wc -l <"$pidfile") jobs"
	;;
stop)
	[ -f "$pidfile" ] && xargs -r kill <"$pidfile" 2>/dev/null || true
	pkill -f stress-ng 2>/dev/null || true
	rm -f "$pidfile" "$data/ddtest"
	;;
*) echo "usage: $0 start|stop" >&2; exit 2 ;;
esac
