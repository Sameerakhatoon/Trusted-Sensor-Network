#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# SA-FMT-01: clang-format dry run over every C source and header (not
# third_party). Pass --fix to reformat in place.
set -euo pipefail
cd "$(dirname "$0")/.."
files=$(find bsp drivers services apps tests/host -name '*.[ch]')
if [ "${1:-}" = "--fix" ]; then
    clang-format -i $files
    exit 0
fi
clang-format --dry-run --Werror $files
echo "check_format: $(echo "$files" | wc -w) files formatted"
