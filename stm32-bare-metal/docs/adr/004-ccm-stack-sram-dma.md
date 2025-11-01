# ADR-004: Main stack in CCM, DMA buffers in SRAM1

Status: accepted

## Context
CCM (64 KB at 0x10000000) is on the CPU D-bus only: DMA cannot reach it and code cannot run from it (RM0090 memory and bus architecture).

## Decision
MSP stack, `.ccm_bss`, `.ccm_data`, `.noinit` and the fault emergency stack live in CCM; DMA buffers go in `.dma_bss`, which the linker script asserts lies in SRAM1.

## Alternatives
Everything in SRAM1; stack in SRAM1 and CCM for fast data.

## Consequences
A DMA buffer on the stack is caught: the DMA driver returns BM_ERR_BADADDR for any address outside SRAM1/SRAM2 (UT-DMA-03). Stack traffic never competes with DMA on the bus matrix.
