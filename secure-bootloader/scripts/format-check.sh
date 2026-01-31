#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
# CI-01 format check: the first-party bootloader C in boot/, lib/, hal/ and
# firmware/ must be clean under .clang-format. Vendored code in third_party/
# is never checked or reformatted (third_party/.clang-format disables it).
#
# The clang-format version is pinned, because two major versions do not
# format the same tree identically. CI installs Ubuntu 24.04's
# clang-format-18; the shared ~/embedded/.venv carries a newer clang-format
# that shadows it on PATH when activated, so this script never runs a bare
# "clang-format". Override with CLANG_FORMAT=/path/to/clang-format-18.
# Usage: scripts/format-check.sh [--fix]
set -euo pipefail
cd "$(dirname "$0")/.."
want=18
cf="${CLANG_FORMAT:-clang-format-$want}"
if ! command -v "$cf" >/dev/null; then
    echo "CI-01 FAIL: $cf not found (apt-get install clang-format-$want)"
    exit 1
fi
ver=$("$cf" --version | sed -n 's/.*clang-format version \([0-9]*\)\..*/\1/p')
if [ "$ver" != "$want" ]; then
    echo "CI-01 FAIL: $cf is clang-format $ver, the check is pinned to $want"
    exit 1
fi
mapfile -t files < <(git ls-files 'boot/*.[ch]' 'lib/*.[ch]' 'hal/*.[ch]' 'firmware/*.[ch]')
if [ "${1:-}" = "--fix" ]; then
    "$cf" -i "${files[@]}"
fi
if ! "$cf" --dry-run --Werror "${files[@]}"; then
    echo "CI-01 FAIL: run scripts/format-check.sh --fix and review the diff"
    exit 1
fi
echo "CI-01 OK: ${#files[@]} files clean under clang-format $("$cf" --version | grep -o '[0-9][0-9.]*' | head -1)"
