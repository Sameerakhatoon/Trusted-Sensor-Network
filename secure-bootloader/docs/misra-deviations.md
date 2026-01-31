# MISRA C:2012 findings and deviations

`scripts/static.sh` (CI-05) runs cppcheck's MISRA addon over `lib/`, `boot/` and `hal/` with repo 1's
register headers on the include path. This file records what it reports and what is done about each
rule. The rule texts are not redistributed with cppcheck; the one-line summaries below are paraphrased.
Counts are from the run, first-party files only; another 394 findings are
in repo 1's headers and belong to repo 1.

The gate today is "no cppcheck error-severity finding" (there are none). MISRA findings are reported, not
gated, until every required rule below is either fixed or carries an approved deviation.

## Advisory rules: accepted project-wide deviations

| Rule | Paraphrase | Count | Decision and rationale |
|---|---|---|---|
| 15.5 | a function should have a single point of exit | 205 | Deviation. Parsers and verifiers return a reason code at the first failing check; a single exit would need a nested ladder or a status variable threaded through every step, which is harder to review. Every early return is a named reason code, and FIH-relevant paths return hardened values. |
| 11.4 | no conversion between a pointer to object and an integer | 120 | Deviation. Memory-mapped registers and flash addresses (`hal_map()`, register structs, the boot share at a fixed address) need it on a bare-metal part. Confined to `hal/`, `boot/` and `lib/layout`; `lib/image` and `lib/bootstate` take pointers or callbacks instead. |
| 2.5 | a project should not contain unused macros | 27 | Deviation. Register bit and constant tables (CR, SR bits; reason codes) are kept complete for review against RM0090 and the contract, even where one bit is not used. |
| 12.3 | the comma operator should not be used | 24 | To check: expected to come from repo 1's register access macros expanded in this repo's files. |
| 8.9 | an object should be defined at block scope if used in only one function | 13 | Partly accepted: large buffers are file-scope `static` on purpose so the stack high-water mark stays small and measurable. The rest to fix. |
| 15.1 | goto should not be used | 12 | To check: each use reviewed; keep only single forward jumps to a cleanup or exit label. |
| 13.3 | ++/-- should have no other side effects | 9 | To fix where it is in a condition (clang-tidy reports the same in `fih.c`'s test hook). |
| 17.8 | a function parameter should not be modified | 6 | To fix. |
| 5.9 | identifiers with internal linkage should be unique | 4 | To fix (static helpers with the same name in two files). |
| 8.7 | objects and functions referenced in one unit should not have external linkage | 3 | To fix, except the FIH test hook and hooks named for gdb (`hal_flash_erase_started`), which must stay external. |

## Required rules: open, to be fixed or argued one by one

| Rule | Paraphrase | Count | Status |
|---|---|---|---|
| 10.4 | operands of an arithmetic operator in the same essential type category | 29 | open: mostly unsigned and signed int literals mixed; add `u` suffixes and casts |
| 12.2 | the right operand of a shift within range | 13 | open: verify each; most are shifts of byte values promoted to int |
| 10.8 | no cast of a composite expression to a wider or different essential type | 8 | open |
| 5.8 | identifiers with external linkage unique | 7 | open |
| 8.5 | an external object or function declared once in one file | 6 | open: prototypes declared next to definitions for `-Wmissing-prototypes` (`int main(void);`, `hal_flash_ops`) |
| 8.4 | a compatible declaration visible when an object or function with external linkage is defined | 5 | open, related to 8.5 |
| 21.15 | memcpy, memmove, memcmp pointer arguments of compatible types | 5 | open: byte buffers copied into typed structs; replace with byte-wise decoders or document |
| 1.4 | emergent language features shall not be used | 5 | deviation proposed: `_Static_assert` and `_Noreturn` from C11 are used deliberately; the compiler is fixed (arm-none-eabi-gcc 13.2.1) |
| 10.3 | no assignment to a narrower essential type | 3 | open |
| 8.6 | an identifier with external linkage has exactly one external definition | 2 | open: weak defaults (`fih_rand8`) |

## Rules checked but not reported

cppcheck's addon does not cover every rule; rules that need whole-program or semantic analysis (for
example the essential-type rules in full, or Directive 4.x) are reviewed manually at M12.
