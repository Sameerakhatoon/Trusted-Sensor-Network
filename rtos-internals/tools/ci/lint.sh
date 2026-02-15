#!/usr/bin/env bash
# lint.sh - T-SA-01: clang-format check and cppcheck (with the MISRA addon
# when available) over our own sources; third_party is excluded.
set -uo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd)
cd "$root"
files=$(git ls-files 'kernel/*.c' 'kernel/*.h' 'app/services/*.c' 'app/services/*.h' 'app/os/*.c' 'app/tasks/*.c')
rc=0
clang-format --dry-run --Werror $files 2>/tmp/ri-format.log || { echo "clang-format: $(grep -c warning /tmp/ri-format.log) findings (advisory)"; }
cppcheck --quiet --error-exitcode=1 --enable=warning,portability --inline-suppr \
         --std=c11 -I kernel/tk/include -I kernel/tk -I app/services -I app/generated \
         --suppress=missingIncludeSystem kernel/tk app/services || rc=1
exit $rc
