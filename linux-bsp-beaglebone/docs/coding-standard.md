# Coding standard

This repo holds two kinds of code with two different rule sets (spec
section 9, STD-01). Upstream-bound code follows upstream rules; the
gateway's own user space follows an embedded C standard adapted to a Linux
daemon.

| Code | Rules | Licence |
|---|---|---|
| `gatewayd/` (daemon, `gwctl`, tests) | this document, user-space part | Apache-2.0 |
| scripts in `tools/`, `br2-external/board/`, `test/` | POSIX `sh` with `set -eu`, or Python 3 | Apache-2.0 |
| `kernel/patches/as7341/`, `kernel/drivers/as7341/` | Linux kernel coding style and submission rules | GPL-2.0-only; binding YAML GPL-2.0-only OR BSD-2-Clause |
| `kernel/drivers/gw-status/`, `kernel/drivers/bugdemo/`, `kernel/overlays/` | Linux kernel coding style | GPL-2.0-only; the UAPI header with the Linux syscall note |
| vendored code in `gatewayd/third_party/` | unchanged; owned by its repo | as shipped |

## 1. User space (STD-01)

Base: the Barr Group Embedded C Coding Standard. On top of it, a listed
subset of MISRA C:2012 rules where they fit a Linux daemon. Neither text is
reproduced here; rule numbers refer to the published documents.

### Language and build

- C11. Spec section 9 names `-std=c11`; `gatewayd/CMakeLists.txt` sets
  `CMAKE_C_EXTENSIONS ON` (so `-std=gnu11`) for `signalfd`, `accept4` and
  `getgrouplist`. Prefer defining `_GNU_SOURCE` in the files that need it
  and returning to `-std=c11`.
- Flags (spec section 9), as `CMakeLists.txt` sets them today:
  `-Wall -Wextra -Wconversion -Wshadow -Wformat=2 -fstack-protector-strong
  -fPIE -pie -Wl,-z,relro,-z,now`, plus `-D_FORTIFY_SOURCE=2` outside Debug
  builds. Two differences from the spec: `-Werror` is added only with the
  `GATEWAYD_WERROR` option, and `-Wno-sign-conversion` relaxes
  `-Wconversion`. CI should build with `GATEWAYD_WERROR=ON`.
- Host builds can add ASan and UBSan (`GATEWAYD_SANITIZE`), coverage
  (`GATEWAYD_COVERAGE`) and libFuzzer (`GATEWAYD_FUZZ`, no targets yet).

### Rules adopted

| Rule | Why on this daemon |
|---|---|
| Explicit-width types (`uint8_t`, `uint32_t`) for all wire data and register-like fields | CAN, ISO-TP, UDS and image formats are byte layouts |
| Byte order handled by explicit shift helpers (`be32()`, `put_be32()`), never by casting a buffer to a struct | the node contracts mix big-endian (repo 2) and little-endian (repo 3) fields |
| Every `switch` has a `default` | state machines must not fall through silently (MISRA C:2012 rule 16.4) |
| No recursion | bounded stack in the event loop (MISRA C:2012 rule 17.2) |
| No dynamic memory in the decode path after start-up | decode cost is bounded per frame (spec 6.9); tables are generated at build time |
| Every length checked before a field is read | all parsers: UDS responses, DID 0xFD00, IIO scan records, control-socket JSON |
| Return values of system calls checked or explicitly discarded with `(void)` | partial writes and `EAGAIN` matter on non-blocking sockets |
| No blocking call in a loop callback | ADR-0007 |
| One module per concern, behind a small header; hardware access behind an ops table (`can_port_ops`, ISO-TP port) | host tests link fakes instead of sockets |
| Integer conversions explicit (`-Wconversion` clean) | silent truncation is the usual bug in bit extraction |

### Rules relaxed for Linux user space

- Dynamic memory is allowed at start-up and for the SQLite store; the RAM
  ring and per-node tables are allocated once.
- The C standard library and POSIX are used freely; MISRA's restrictions on
  `<stdio.h>` and `errno` do not fit a daemon.

### Layout and naming

- Kernel-like layout: tabs, braces on the same line for control
  statements, a 100-column target. The spec asks for a committed
  `.clang-format`; it is not in the repo yet (T-SA-01 not started), and some
  lines in `gatewayd/src/` are longer than 100 columns today.
- Lower-case `snake_case` names; module prefix on public functions
  (`uds_`, `upd_`, `store_`, `imgverify_`).
- SPDX header on every file.

### Analysis and tests

cppcheck and clang-tidy (bugprone, cert, misc, readability subsets) are
planned for T-SA-02 and not set up yet. The host suite runs under ASan and
UBSan (T-HOST-09). Coverage targets (spec 7.3): 90% lines and 80% branches
for `decode.c`, `uds_client.c`, `updater.c` and `imgverify.c`; 80% and 65%
for the rest. Coverage has not been measured yet.

## 2. Kernel code

Kernel code follows the kernel's own rules, not MISRA:

- `Documentation/process/coding-style.rst` and `submitting-patches.rst`.
- `scripts/checkpatch.pl --strict` on every patch and on the out-of-tree
  drivers (T-SA-03).
- `make W=1`, sparse (`C=1`) and `scripts/kernel-doc -none` clean on the new
  files (T-SA-05); `dt_binding_check` for the binding (T-SA-04).
- KASAN, lockdep and KFENCE runs on the debug kernel (DBG-K-04).
- Patches are produced with `git format-patch` from a kernel worktree by
  `tools/kernel-series.sh`; subjects use the kernel's
  `subsystem: summary` form; every patch carries `Signed-off-by` (DCO).

Why the split: upstream reviewers judge kernel code by kernel rules, and an
upstream series written to MISRA would be rejected. User-space code that
never leaves this repo benefits from the stricter embedded rules.

## 3. Scripts

- POSIX `sh`, `set -eu`, no bashisms; external input quoted.
- Keys and other secrets only from environment variables; fail closed when
  absent (BSP-BR-07).
- shellcheck is planned (T-SA-08), not run yet.

## 4. Commits

Small, one logical change each; `area: summary` subjects outside the
kernel, `subsystem: summary` for kernel patches; `Signed-off-by` on
everything; no merge commits on `main`. Where another driver was read to
learn an idiom, the commit message says so (spec section 9, code
provenance).
