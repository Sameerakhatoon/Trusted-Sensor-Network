#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# SA-CPPC-01: cppcheck with the MISRA C:2012 addon on the firmware sources,
#             with the deviations of docs/CODING_STANDARD.md suppressed in
#             tools/cppcheck-suppressions.txt.
# SA-TIDY-01: clang-tidy with .clang-tidy (bugprone, cert, the readability
#             subset, assert side effects for BM_ASSERT) over the host build's
#             compile_commands.json.
set -euo pipefail
cd "$(dirname "$0")/.."
# A fresh checkout has no build/; the reports below are written there.
mkdir -p build
fail=0
srcs=$(find bsp drivers services -name '*.c')
incs=$(find bsp drivers services -type d | sed 's/^/-I/')

misra=""
for a in /usr/share/cppcheck/addons/misra.py /usr/lib/x86_64-linux-gnu/cppcheck/addons/misra.py; do
    [ -f "$a" ] && misra="--addon=misra" && break
done
echo "SA-CPPC-01: cppcheck $(cppcheck --version | awk '{print $2}') ${misra:-(MISRA addon not found)}"
# shellcheck disable=SC2086
if ! cppcheck --quiet --std=c11 --enable=warning,style,performance,portability --inline-suppr \
        --suppressions-list=tools/cppcheck-suppressions.txt $misra \
        -DBM_HOST=0 -DBM_RELEASE=0 -DBM_DEBUG_FEATURES=1 -DBM_TIMEBASE_TIM2=0 -DBM_SPI_SLOW=0 -DBM_LOG_LEVEL=2 \
        -D__GNUC__ --error-exitcode=1 $incs $srcs 2> build/cppcheck.txt; then
    fail=1
fi
echo "SA-CPPC-01: $(grep -c ': ' build/cppcheck.txt || true) findings (build/cppcheck.txt)"

if [ ! -f build/host/compile_commands.json ]; then
    cmake --preset host > /dev/null
fi
tidy_fail=0
rm -f build/clang-tidy.txt
# The startup file is target-only (it casts linker symbols to 32-bit
# addresses), so it is not analysed in the host configuration.
for f in $(echo "$srcs" | tr ' ' '
' | grep -v '^bsp/startup/'); do
    if ! clang-tidy -p build/host --quiet "$f" > build/tidy.part 2>/dev/null; then
        tidy_fail=1
    fi
    cat build/tidy.part >> build/clang-tidy.txt
done
echo "SA-TIDY-01: $(grep -c 'warning:\|error:' build/clang-tidy.txt || true) findings (build/clang-tidy.txt)"
[ $tidy_fail -eq 0 ] || fail=1
exit $fail
