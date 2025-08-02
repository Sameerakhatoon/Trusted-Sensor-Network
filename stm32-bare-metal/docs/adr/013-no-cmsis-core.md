# ADR-013: No CMSIS-Core: core registers hand-written too

Status: accepted

## Context
The spec allows CMSIS-Core. Host tests replace every register through `BM_PERIPH()`, and CMSIS's `SCB`, `NVIC` and `MPU` macros are fixed pointers that cannot be faked.

## Decision
`bsp/regs/bm_core_regs.h` defines SCB, NVIC, SysTick, MPU, DWT, ITM, FPU and debug registers from the ARMv7-M ARM, and `bsp/core/bm_cpu.h` wraps the few instructions needed (DSB, ISB, CPSID, MRS/MSR, WFI, BKPT).

## Alternatives
Vendor CMSIS-Core and fake it with a linker trick; mix CMSIS for intrinsics with own structs.

## Consequences
One mechanism covers core and device registers on the host. Repo 3's FreeRTOS port does not need CMSIS. NOTICE records that CMSIS is not used. Interrupt numbers are `bm_irqn_t`, not CMSIS `IRQn_Type`.
