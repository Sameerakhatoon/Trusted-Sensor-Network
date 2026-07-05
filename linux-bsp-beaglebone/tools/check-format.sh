#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
#
# Run clang-format over the gatewayd C sources with the version CI uses
# (clang-format 18). A developer often has a newer clang-format first on
# PATH, for example the shared venv's 23, which formats differently and
# would report violations CI does not. This picks clang-format 18 explicitly
# and fails if it is not installed, so local and CI results match.
#
#   tools/check-format.sh           check only (like CI); non-zero on a diff
#   tools/check-format.sh --fix     reformat the files in place
set -eu

top=$(cd "$(dirname "$0")/.." && pwd)
fix=0
[ "${1:-}" = "--fix" ] && fix=1

cf=""
for c in clang-format-18 /usr/bin/clang-format clang-format; do
	if command -v "$c" >/dev/null 2>&1 && "$c" --version | grep -q "version 18"; then
		cf=$c
		break
	fi
done
if [ -z "$cf" ]; then
	echo "clang-format 18 not found; CI uses 18 and a newer one formats differently" >&2
	exit 2
fi

# The same file set CI checks (non-recursive, so include/compat is left out).
set -- "$top"/gatewayd/src/*.c "$top"/gatewayd/include/*.h
if [ $fix -eq 1 ]; then
	"$cf" -i "$@"
else
	"$cf" --dry-run --Werror "$@"
fi
