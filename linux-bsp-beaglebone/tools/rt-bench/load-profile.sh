#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# The fixed load profile of RT-LAT-03, identical for every kernel.
#   load-profile.sh start|stop
# CAN at 90 % bus load comes from the PC adapter (cangen) and iperf3 from
# the PC; this script starts the on-board parts and records what it ran.
set -eu
pidfile=/run/rt-bench-load.pids
case "${1:-}" in
start)
	: >"$pidfile"
	stress-ng --cpu 1 --io 1 --vm 1 --vm-bytes 64M --quiet & echo $! >>"$pidfile"
	( while :; do hackbench -s 512 -l 200 -g 2 >/dev/null 2>&1; done ) & echo $! >>"$pidfile"
	( while :; do dd if=/dev/zero of=/data/rt/ddtest bs=1M count=16 oflag=direct \
		2>/dev/null; done ) & echo $! >>"$pidfile"
	if [ -e /sys/bus/iio/devices/iio:device0/buffer/enable ]; then
		cat /dev/iio:device0 >/dev/null & echo $! >>"$pidfile"
	fi
	echo "load started: $(wc -l <"$pidfile") jobs"
	;;
stop)
	[ -f "$pidfile" ] && xargs -r kill <"$pidfile" 2>/dev/null || true
	pkill -f stress-ng 2>/dev/null || true
	rm -f "$pidfile" /data/rt/ddtest
	;;
*) echo "usage: $0 start|stop" >&2; exit 2 ;;
esac
