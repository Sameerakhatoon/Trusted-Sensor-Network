#!/usr/bin/env bash
# run-node.sh --vcan IF --node N [--node M ...] [--with-bootloader | --direct]
#             [--log-dir DIR] [--seconds S]
#
# Start the node's product image in Renode on a host vcan interface, one
# Renode machine per node on one CAN hub and one SocketCAN bridge. Node N
# answers UDS on 0x7E0+(N-1) and replies on 0x7E8+(N-1). By default (and with
# --with-bootloader) each node runs behind repo 2's real dev bootloader, the
# T-RENODE-03 setup; --direct loads the slot A image alone.
#
# Prints "READY ..." once Renode runs, then stays up until killed. A line
# "reset N" on stdin resets node N (flash kept, like a power cycle) and prints
# "RESET N". Builds what is missing first: the board image
# (tools/ci/build.sh stm32f407) and the bootloader (tools/ci/repo2_boot.sh).
#
# A thin wrapper over tools/renode/node_vcan.py, which has the details.
set -euo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd)
py=${RI_PYTHON:-$HOME/embedded/.venv/bin/python}
args=()
boot=bootloader
while [ $# -gt 0 ]; do
    case $1 in
        --with-bootloader) boot=bootloader; shift ;;
        --direct) boot=direct; shift ;;
        --vcan|--node|--log-dir|--seconds) args+=("$1" "$2"); shift 2 ;;
        -h|--help) sed -n '2,17p' "$0"; exit 0 ;;
        *) echo "unknown option $1" >&2; exit 2 ;;
    esac
done
if [ ! -f "$root/build/stm32f407/app/node_slotA.tsn" ]; then
    bash "$root/tools/ci/build.sh" stm32f407 -N >&2
fi
if [ "$boot" = bootloader ] && [ ! -f "$root/build/repo2-fw-dev/firmware/bootloader.elf" ]; then
    bash "$root/tools/ci/repo2_boot.sh" >&2
fi
exec "$py" "$root/tools/renode/node_vcan.py" --boot "$boot" "${args[@]}"
