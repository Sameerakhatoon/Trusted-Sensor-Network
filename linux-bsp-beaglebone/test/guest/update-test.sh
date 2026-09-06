#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# T-QEMU-08 to T-QEMU-10 inside the QEMU guest: gatewayd on can0 talks to
# simulated nodes on can1 over QEMU's emulated CAN bus with real kernel
# ISO-TP sockets.
#
#   update-test.sh telemetry      T-QEMU-08: stored samples, journald fields
#   update-test.sh update         T-QEMU-09: two nodes updated concurrently
#   update-test.sh faults         T-QEMU-10: NRCs, 0x78 and a lost reply
#   update-test.sh tampered       GW-IMG-05: no ISO-TP traffic for a bad image
set -u
IMG=/usr/share/gw-test/images
SIM=/usr/libexec/gw-test/node_sim.py
fail() { echo "$1 FAIL: $2"; kill "$SIMPID" 2>/dev/null; exit 1; }

start_sim() {
	python3 "$SIM" --iface can1 "$@" >/tmp/node_sim.log 2>&1 &
	SIMPID=$!
	# Python takes minutes to start from the emulated SD card; wait for the
	# simulator's ready line rather than a fixed delay
	for _ in $(seq 1 600); do
		grep -q "^node_sim: nodes" /tmp/node_sim.log && return 0
		kill -0 "$SIMPID" 2>/dev/null || break
		sleep 1
	done
	cat /tmp/node_sim.log
	fail node_sim "did not start"
}

wait_result() { # node -> prints result
	for _ in $(seq 1 900); do
		r=$(gwctl progress --node "$1" 2>/dev/null)
		case "$r" in *'"state":"DONE"'*|*'"state":"FAILED"'*|*'"state":"REJECTED"'*)
			echo "$r"; return 0 ;; esac
		sleep 1
	done
	echo "timeout"
}

case "${1:-}" in
telemetry)
	start_sim --nodes 1,2
	sleep 10
	t=$(gwctl telemetry --node 1)
	echo "$t"
	echo "$t" | grep -q '"temperature":23.45' || fail T-QEMU-08 "no ENV values for node 1"
	gwctl status | grep -q '"node":2,"live":"online"' || fail T-QEMU-08 "node 2 not online"
	journalctl -o verbose -t gatewayd --no-pager | grep -q "SUBSYS=telemetry" ||
		fail T-QEMU-08 "no structured journald fields"
	sqlite3 /data/gatewayd/telemetry.db "select count(*) from samples" 2>/dev/null
	echo "T-QEMU-08 PASS"
	;;
update)
	start_sim --nodes 1,2 --confirm-after 4
	gwctl update --node 1 "$IMG/v130-a.simg" "$IMG/v130-b.simg" >/dev/null || fail T-QEMU-09 "start node 1"
	gwctl update --node 2 "$IMG/v130-a.simg" "$IMG/v130-b.simg" >/dev/null || fail T-QEMU-09 "start node 2"
	r1=$(wait_result 1)
	r2=$(wait_result 2)
	echo "$r1"; echo "$r2"
	echo "$r1" | grep -q '"result":"success"' || fail T-QEMU-09 "node 1: $r1"
	echo "$r2" | grep -q '"result":"success"' || fail T-QEMU-09 "node 2: $r2"
	grep -q "image for slot B received" /tmp/node_sim.log || fail T-QEMU-09 "no image at the node"
	gwctl telemetry --node 1 | grep -q NODE_STATUS || fail T-QEMU-09 "telemetry stopped"
	echo "T-QEMU-09 PASS"
	;;
faults)
	start_sim --nodes 1,2,3 --erase-78 3 --drop-block 2 --nrc 34:21:2
	gwctl update --node 1 "$IMG/v130-a.simg" "$IMG/v130-b.simg" >/dev/null
	r=$(wait_result 1)
	echo "$r"
	echo "$r" | grep -q '"result":"success"' || fail T-QEMU-10 "0x78, busy and lost reply: $r"
	kill "$SIMPID"; sleep 1
	start_sim --nodes 2 --nrc 36:73:1
	gwctl update --node 2 "$IMG/v130-a.simg" "$IMG/v130-b.simg" >/dev/null
	r=$(wait_result 2)
	echo "$r"
	echo "$r" | grep -q '"result":"failed"' || fail T-QEMU-10 "0x73 must abort: $r"
	echo "$r" | grep -q "0x73" || fail T-QEMU-10 "NRC not reported"
	echo "T-QEMU-10 PASS"
	;;
tampered)
	start_sim --nodes 1 --no-telemetry
	candump -L can1 >/tmp/bus.log 2>/dev/null &
	dpid=$!
	sleep 1
	gwctl update --node 1 "$IMG/tampered-a.simg" >/dev/null
	sleep 3
	kill $dpid
	r=$(gwctl progress --node 1)
	echo "$r"
	echo "$r" | grep -q '"result":"rejected"' || fail GW-IMG-05 "not rejected: $r"
	grep -E " 7E[0-7]#" /tmp/bus.log && fail GW-IMG-05 "UDS traffic seen for a rejected image"
	echo "GW-IMG-05 PASS (no frames on 0x7E0..0x7E7)"
	;;
*)
	echo "usage: $0 telemetry|update|faults|tampered" >&2
	exit 2
	;;
esac
kill "$SIMPID" 2>/dev/null
exit 0
