# Coding standard

Style and naming follow the Barr Group Embedded C Coding Standard (BARR-C:2018). Language safety follows a subset of MISRA C:2012, checked by the cppcheck MISRA addon (SA-CPPC-01). This repo does not claim MISRA compliance; it follows the subset below and records every deviation.

## Rules

1. C11 (`-std=c11`), fixed-width types from `<stdint.h>`, `bool` from `<stdbool.h>`. No compiler extensions in portable code; GNU attributes and inline assembly appear only in `bsp/core`, `bsp/startup` and through macros.
2. Public symbols start with `bm_` (drivers and services) or with the device name (`bme280_`, `lis3dsh_`). Macros are upper case with the same prefix. File-local functions and data are `static`.
3. No dynamic memory in drivers or services (MISRA Rule 21.3). `_sbrk` exists only for application experiments and stops at `__heap_limit`.
4. Every function that can fail returns `bm_err_t`. Driver APIs carry `BM_MUST_CHECK` (`warn_unused_result`); a result that is deliberately ignored goes through `bm_ignore()`, because GCC does not accept a `(void)` cast for that attribute.
5. `volatile` only on register structs and on data shared with an interrupt. Multi-word state shared with an ISR is accessed inside `bm_crit_enter()`/`bm_crit_exit()`.
6. Hardware is touched only through `BM_RD`, `BM_WR`, `BM_SET`, `BM_CLR` and `BM_MOD` (`bsp/regs/bm_reg.h`), so host tests can fake every register.
7. Every wait on hardware is bounded (`bm_wait_reg()` or a deadline from the time base). A timeout is sized for the real part, never for the emulator (05-emulator-first-plan.md rule 5).
8. Asserts (`BM_ASSERT`) are for programmer errors only and have no side effects (clang-tidy `bugprone-assert-side-effect`). Field conditions return an error.
9. No emulator `#ifdef` in product code. Host test seams are marked `BM_HOST` and live in the register layer, the CPU intrinsics and the DMA address check only.
10. Layering: apps may include services, drivers and bsp; services may include drivers and bsp; drivers may include bsp; bsp includes only bsp. `tools/check_layers.py` enforces it (SA-LAYER-01).
11. Formatting is `clang-format` with the committed `.clang-format` (SA-FMT-01). It is not debated in review.
12. Every source file starts with an SPDX licence identifier.
13. Interrupt handlers that end with a store finish with `bm_dsb()` (ES0182 2.1.3, Arm 838869).
14. Floating point: `float` only, `f` suffix on literals, `-Wdouble-promotion` (BM-FPU-04). No floats in logs.

## Recorded MISRA C:2012 deviations

| Rule | Where | Justification |
|---|---|---|
| 11.4 (integer to pointer cast) | `BM_PERIPH()` in `bsp/regs/bm_reg.h` | Memory-mapped registers have fixed addresses from RM0090; the cast is the only way to reach them. Confined to one macro. |
| 11.6 (pointer to integer cast) | DMA address registers, linker symbols in startup and diag | DMA registers and bounds checks need numeric addresses. |
| 19.2 (union) | `bm_vector_t` in startup; protocol body decoding | The vector table holds a stack pointer and function pointers in one array; the union states that. |
| Directive 4.3 (assembly isolated) | `bsp/core/bm_cpu.h`, `bsp/startup/fault_entry.S`, `BM_ASSERT` | Every inline assembly statement is wrapped in a named static inline function or a single macro. |
| 15.1 (goto) | none at present | Allowed for single-exit cleanup in at most two drivers; none uses it yet. |
| 21.6 (stdio) | host tools and tests only | Firmware has no stdio (ADR-010). |
| 8.7, 8.9 (internal linkage) | interrupt handlers and symbols referenced from assembly | Handlers are found by name through the vector table. |
