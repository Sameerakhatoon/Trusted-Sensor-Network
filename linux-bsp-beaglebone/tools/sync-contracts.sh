#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
#
# Vendor the interfaces this repo consumes from the sibling repos, at pinned
# commits, so the gateway build never depends on their working trees.
#
#   tools/sync-contracts.sh           copy the pinned files in
#   tools/sync-contracts.sh --check   fail if the vendored copy differs
#
# Repo 2 (secure-bootloader): the TSN1 image parser and verifier, used
#   unchanged by gatewayd with OpenSSL behind its crypto hooks (GW-IMG-01/02)
# Repo 3 (rtos-internals): can_ids.yaml (the CAN contract), node.dbc and the
#   UDS application contract
set -eu

top=$(cd "$(dirname "$0")/.." && pwd)
# Default to a sibling checkout (the monorepo or ~/embedded), then ~/embedded.
sibling() { [ -d "$top/../$1" ] && (cd "$top/../$1" && pwd) || echo "$HOME/embedded/$1"; }
REPO2=${REPO2:-$(sibling secure-bootloader)}
REPO3=${REPO3:-$(sibling rtos-internals)}
# v0.2.1 (repo 2's release tag; its image library is unchanged, which repo 3 signs with)
REPO2_PIN=v0.2.1
REPO3_PIN=v0.2.0

check=0
[ "${1:-}" = "--check" ] && check=1
status=0

vendor() { # repo pin src dst
	tmp=$(mktemp)
	git -C "$1" show "$2:$3" >"$tmp"
	if [ $check -eq 1 ]; then
		cmp -s "$tmp" "$4" || { echo "differs from $2: $4" >&2; status=1; }
		rm -f "$tmp"
	else
		mkdir -p "$(dirname "$4")"
		mv "$tmp" "$4"
	fi
}

d2=$top/gatewayd/third_party/tsn-image
for f in lib/image/image.h lib/image/tlv.c lib/image/hwid.c lib/image/keycert.c \
	lib/image/verify.c lib/fih/fih.h lib/fih/fih.c lib/layout/tsn_layout.h \
	lib/layout/tsn_board.h lib/layout/tsn_le.h \
	lib/crypto/ed25519_port.h lib/crypto/sha256.h lib/crypto/sha256.c LICENSE; do
	vendor "$REPO2" "$REPO2_PIN" "$f" "$d2/$(basename "$f")"
done

d3=$top/gatewayd/third_party/node-contract
for f in app/config/can_ids.yaml docs/can/node.dbc docs/can/can-contract.md \
	docs/can/uds-application.md; do
	vendor "$REPO3" "$REPO3_PIN" "$f" "$d3/$(basename "$f")"
done

if [ $check -eq 0 ]; then
	printf 'secure-bootloader %s\nrtos-internals %s\n' "$REPO2_PIN" "$REPO3_PIN" \
		>"$top/gatewayd/third_party/PINNED"
	echo "vendored repo 2 at $REPO2_PIN and repo 3 at $REPO3_PIN"
fi
exit $status
