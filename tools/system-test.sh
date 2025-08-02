#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
#
# Whole system test (M13e): the QEMU gateway talks to Renode nodes over virtual
# CAN, and a signed firmware update flows end to end. This is a thin wrapper
# over the two projects; it starts the nodes from rtos-internals and runs the
# gateway system suite from linux-bsp-beaglebone.
#
# Prerequisites (the script checks each and stops with a clear message):
#   - vcan0 is up          (sudo ~/embedded/setup/load-can-modules.sh, or your
#                           distro's can and vcan modules, then: ip link add
#                           vcan0 type vcan && ip link set up vcan0)
#   - the QEMU gateway image is built
#       ( cd linux-bsp-beaglebone && tools/br-make.sh qemu_arm_gateway_defconfig )
#   - Renode, QEMU and the shared Python venv are installed (see each README)
#
# Usage: tools/system-test.sh [--nodes N]
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
nodes=2
[ "${1:-}" = "--nodes" ] && nodes=${2:-2}

fail() { echo "system-test: $*" >&2; exit 1; }

command -v ip >/dev/null || fail "ip not found"
ip link show vcan0 >/dev/null 2>&1 || fail "vcan0 is not up; load the CAN modules first"
[ -d "$root/rtos-internals" ] || fail "rtos-internals/ missing from the repository"
[ -d "$root/linux-bsp-beaglebone" ] || fail "linux-bsp-beaglebone/ missing from the repository"
launcher="$root/rtos-internals/tools/renode/node_vcan.py"
[ -f "$launcher" ] || fail "node launcher not found at $launcher"

echo "system-test: starting $nodes Renode node(s) on vcan0"
node_args=""
for i in $(seq 1 "$nodes"); do node_args="$node_args --node $i"; done
python3 "$launcher" --vcan vcan0 $node_args &
nodes_pid=$!
trap 'kill "$nodes_pid" 2>/dev/null || true' EXIT

# Give the nodes a moment to print their ready line.
sleep 5

echo "system-test: running the gateway M13e suite"
cd "$root/linux-bsp-beaglebone"
# The suite boots the QEMU gateway and runs the five scenarios against the
# nodes on vcan0. It takes about 15 minutes, dominated by the gateway boot.
python3 -m pytest -v test/system/test_m13e_whole_system.py
