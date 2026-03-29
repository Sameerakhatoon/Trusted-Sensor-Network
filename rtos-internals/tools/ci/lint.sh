#!/usr/bin/env bash
# lint.sh - T-SA-01: clang-format check and cppcheck over our own sources.
# third_party (FreeRTOS, Unity, fff, repo 1 and repo 2) and the generated
# headers in app/generated are excluded. Any finding fails the script.
set -uo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd)
cd "$root"
mapfile -t files < <(git ls-files 'kernel/*.c' 'kernel/*.h' 'app/*.c' 'app/*.h' ':!:app/generated/*')
rc=0

# With --Werror clang-format reports each finding as "<file>:<line>:<col>:
# error: code should be clang-formatted"; count those lines.
fmt_log=$(mktemp)
trap 'rm -f "$fmt_log"' EXIT
clang-format --dry-run --Werror "${files[@]}" 2>"$fmt_log"
fmt_rc=$?
n=$(grep -c ': error: ' "$fmt_log")
if [ "$fmt_rc" -ne 0 ] || [ "$n" -ne 0 ]; then
    grep ': error: ' "$fmt_log" | head -20
    echo "clang-format: $n findings (run clang-format -i on the files above)"
    rc=1
else
    echo "clang-format: 0 findings in ${#files[@]} files"
fi

if cppcheck --quiet --error-exitcode=1 --enable=warning,portability --inline-suppr \
            --std=c11 -I kernel/tk/include -I kernel/tk -I app/services -I app/generated \
            --suppress=missingIncludeSystem kernel/tk app/services; then
    echo "cppcheck: 0 findings"
else
    echo "cppcheck: findings above"
    rc=1
fi
exit $rc
