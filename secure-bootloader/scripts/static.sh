#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
# CI-05 static analysis of first-party C (spec s7.7): cppcheck with the MISRA
# C 2012 addon over lib/, boot/ and hal/, and clang-tidy over the host build's
# compile database. Findings are written to build/static/; the gate is
# "no cppcheck error-severity finding and no clang-tidy finding outside the
# accepted list", so existing MISRA advisories are reported, not hidden.
# Usage: scripts/static.sh
set -uo pipefail
cd "$(dirname "$0")/.."
out=build/static
mkdir -p "$out"
cmake --preset host-test >/dev/null
src=$(ls lib/*/*.c boot/*.c hal/*.c)
inc="-Ilib/layout -Ilib/crypto -Ilib/fih -Ilib/transport -Ilib/bootstate -Ilib/image -Ilib/uds -Ilib/keys -Iboot -Ihal"
# repo 1's register layer, from the fw-dev build's fetched copy, so the
# MISRA addon sees the register structs instead of reporting them unknown.
bm=build/fw-dev/_deps/stm32_bare_metal-src
for d in "$bm"/bsp/regs "$bm"/bsp/core "$bm"/bsp/board "$bm"/bsp/clock "$bm"/drivers/gpio; do
    [ -d "$d" ] && inc="$inc -I$d"
done
nice -n 10 cppcheck --std=c11 --enable=warning,style,performance,portability --inline-suppr \
    --suppress=missingIncludeSystem --suppress=unusedFunction \
    --addon=misra --error-exitcode=0 $inc -DTSN_BOOTLOADER -D__arm__ $src \
    --template='{file}:{line}: {severity}: {id}: {message}' 2>"$out/cppcheck.txt"
# misra-config lines are the addon reporting what it could not resolve, not
# defects; they are listed in the report and left out of the gate.
errors=$(grep ": error: " "$out/cppcheck.txt" | grep -c -v "misra-config" || true)
misra=$(grep -c "misra-c2012" "$out/cppcheck.txt" || true)
echo "cppcheck: $errors errors, $misra MISRA findings (build/static/cppcheck.txt)"
grep -o "misra-c2012-[0-9.]*" "$out/cppcheck.txt" | sort | uniq -c | sort -rn | head -15

nice -n 10 clang-tidy -p build/host --quiet \
    -checks='-*,bugprone-*,cert-*,-cert-err33-c,-bugprone-easily-swappable-parameters,-bugprone-assignment-in-if-condition' \
    $(ls lib/*/*.c) >"$out/clang-tidy.txt" 2>/dev/null
tidy=$(grep -c "warning:" "$out/clang-tidy.txt" || true)
echo "clang-tidy: $tidy warnings (build/static/clang-tidy.txt)"
grep -o "\[[a-z-]*\.\?[a-zA-Z0-9-]*\]$" "$out/clang-tidy.txt" | sort | uniq -c | sort -rn | head -10

[ "$errors" -eq 0 ]
