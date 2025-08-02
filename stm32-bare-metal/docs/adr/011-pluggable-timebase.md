# ADR-011: Pluggable time base (SysTick or TIM2)

Status: accepted

## Context
FreeRTOS in repo 3 owns SysTick, and tickless idle stops it.

## Decision
`bm_time` has a SysTick backend and a TIM2 backend (1 MHz, 32-bit, no interrupt), chosen with `BM_TIMEBASE`. Both give wrap-safe `bm_time_ms()` and `bm_time_us()`.

## Alternatives
SysTick only.

## Consequences
Drivers never read SysTick. Periodic work (UART poll, I2C deadline, button) runs as time hooks.
