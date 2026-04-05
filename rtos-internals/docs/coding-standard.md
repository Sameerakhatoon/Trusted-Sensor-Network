# Coding standard

C11 (`-std=c11`), GNU assembler unified syntax, CMake. The rules below are a
subset of MISRA C:2012 that this repo adopts, the extra rules for kernel and
port code, and the documented deviations.

## Tooling (T-SA-01)

| Check | Where | Gate |
|---|---|---|
| GCC `-Wall -Wextra -Wshadow -Wconversion -Werror` | every target | build fails |
| ASan and UBSan | host tests | test fails |
| cppcheck (`warning`, `portability`) | `tools/ci/lint.sh` | CI fails |
| cppcheck MISRA addon | `tools/ci/lint.sh --misra` when the addon rule texts are installed | advisory |
| clang-format (`.clang-format`) over `kernel/` and `app/` (not `app/generated`) | `tools/ci/lint.sh` | CI fails |
| Coverage 90 percent lines, 80 percent branches on `kernel/tk` and `app/services` | `tools/ci/coverage.sh` | CI fails |
| Generated files up to date, RTA schedulable | `tools/ci/check_generated.sh` | CI fails |

## Adopted MISRA C:2012 rules (subset)

| Rule | Summary | How it is met |
|---|---|---|
| 1.3 | no undefined behaviour | UBSan in every host test |
| 8.4 | external definitions have a visible declaration | headers per module |
| 10.3, 10.4 | no implicit narrowing, operands of the same essential type | `-Wconversion`, explicit casts |
| 12.2 | shift counts in range | review; UBSan |
| 14.4 | controlling expressions are essentially Boolean | comparisons written out (`!= 0u`) |
| 15.6 | compound statement bodies | braces everywhere |
| 16.4 | every switch has a default | review |
| 17.2 | no recursion | kernel and services; the guard test's recursion is a deliberate test |
| 17.7 | return values used or cast to void | `(void)` casts |
| 21.3 | no dynamic memory | no `malloc`; FreeRTOS static allocation (ADR-007) |
| 21.6 | no stdio in firmware | `tk_print` and the tokenized log instead |

## Extra rules for kernel and port code

1. No floating point in `kernel/` (keeps the lazy FP save at the PendSV `vstmdb`, spec 6.1).
2. No recursion, no dynamic memory.
3. A function that runs inside a critical section carries `TK_CRIT` in its comment.
4. Assembly in the switch paths has a comment on every instruction.
5. The first field of `tk_tcb_t` is the saved SP; the assembly depends on it.
6. Every source file's header names the documents it was written from.

## Deviations

| ID | Rule | Where | Reason |
|---|---|---|---|
| D1 | 11.4 (integer to pointer) | register access macros | memory-mapped registers have fixed addresses |
| D2 | 19.2 (no unions) | none used | |
| D3 | coverage of assertion branches | `tools/ci/coverage.sh` excludes lines with `TK_ASSERT` or `configASSERT` from the branch metric | the failure side of an assertion is reached only by misuse; the important ones (priority band, ISR misuse, PRIGROUP, stack alignment, create rules) have their own tests |
| D4 | 2.7 (unused parameters) | port hooks with weak defaults | cast to `(void)` |
