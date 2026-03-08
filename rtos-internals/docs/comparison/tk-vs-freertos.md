# tk against FreeRTOS V11.1.0 (ARM_CM4F)

Mechanism by mechanism (TK-CMP-01). FreeRTOS function and file names are
from FreeRTOS-Kernel V11.1.0 (`tasks.c`, `queue.c`, `event_groups.c`,
`portable/GCC/ARM_CM4F/port.c`), read for comparison only; tk is not
derived from it. Measured columns come from T-HIL-10 on the board
(`demos/tk_bench`, `demos/frt_bench`, DWT cycles at 168 MHz): pending
hardware. The QEMU section below gives instruction counts as estimates
only; no emulator number appears in the board column.

| Mechanism | tk | FreeRTOS | Board measurement (T-HIL-10) |
|---|---|---|---|
| Ready selection | 32-bit map, `31 - clz` (`tk_highest_ready`) | per-priority lists; `taskSELECT_HIGHEST_PRIORITY_TASK` with `configUSE_PORT_OPTIMISED_TASK_SELECTION` uses CLZ too | selection is a few cycles in both |
| Running task | stays at the head of its ready list; rotation on slice expiry | stays in its list; `taskYIELD` on slice expiry in `xTaskIncrementTick` | |
| Delayed tasks | one sorted list, wrap-safe signed compare | two lists swapped on tick overflow (`pxDelayedTaskList`, `pxOverflowDelayedTaskList`) | |
| Context switch | PendSV; `vstmdb s16-s31` when EXC_RETURN bit 4 is 0 | `xPortPendSVHandler`, the same test of bit 4 | switch time, integer and FP: pending |
| First task | SVC 0 after MSP reset, BASEPRI held at 0x50 until the SVC handler | `vPortSVCHandler` after `prvPortStartFirstTask` resets MSP | |
| Critical sections | BASEPRI 0x50 with a nesting counter | `vPortRaiseBASEPRI`, `uxCriticalNesting` | ISR latency inside a section: T-LA-02 |
| Mutex inheritance | transitive; exact recompute on unlock over every held mutex; recompute on waiter timeout | one level: `xTaskPriorityInherit` raises the holder of the mutex the task waits on, not the holder further down a chain (measured: L reaches priority 2 of 3 in the chain run of `frt_inversion`); base priority restored only when `uxMutexesHeld` reaches 0; `vTaskPriorityDisinheritAfterTimeout` | blocking: T-LA-03 / T-LA-04 |
| Semaphore give | hands the token to the waiter (no count change) | increments the count; the woken task takes it when it runs | give-to-take latency: pending |
| Queue | direct copy into a waiting receiver; a receiver completes a blocked sender | copies through the ring; blocked tasks retry after waking | |
| Event flags from ISRs | posted to a service task at priority 31 | posted to the timer daemon with `xTimerPendFunctionCallFromISR` | |
| Stack checks | paint, canary at every switch, MPU guard per task | method 1 and 2 (pattern on the last 16 bytes), no MPU guard in the plain port | |
| Tickless | SysTick reprogrammed, WFI under PRIMASK, COUNTFLAG read once | `vPortSuppressTicksAndSleep`, weak; mode 2 for custom timers (used by the product for Stop) | |
| Lightweight signalling | none | direct-to-task notifications | |
| Allocation | static only | static or one of five heaps | |
| Tracing | GPIO trace hook in the port | trace macros (`traceTASK_SWITCHED_IN` ...) | overhead: T-LA-09 |
| Code size | 4898 B kernel code in the bench image (QEMU map file) | 5222 B | board map files: pending |

## QEMU instruction counts (T-QEMU-12, estimates)

The same program (`demos/bench/bench.c`) on both kernels, QEMU mps2-an386
with `-icount shift=0` (1 ns per instruction), 1000 iterations each, from
`tools/bench/compare.py`. Instruction counts measure path length; exception
entry and exit, bus wait states and flash latency are not modelled, so these
are not cycle times and must not be quoted as such (board: T-HIL-10).

| kernel | yield switch | sem give to take | ISR to task | kernel code (B) | kernel RAM (B) |
|---|---|---|---|---|---|
| tk | 312 | 323 | 377 | 4898 | 2182 |
| FreeRTOS | 93 | 281 | 283 | 5222 | 281 |

Reading the differences:

- **Yield.** `taskYIELD` only pends PendSV; the handler saves the context,
  runs `vTaskSwitchContext` (CLZ selection) and restores. `tk_yield` moves the
  task to the tail of its list in C under a critical section before pending
  PendSV, and tk's switch path updates the per-task run-time statistics
  (`tk_stats_switch`: cycle counter, minimum, maximum and mean) and checks the
  canary on every switch. FreeRTOS's demo build has no run-time statistics.
- **Semaphore and ISR.** Close: both kernels make the waiter ready and switch
  once. tk hands the token to the waiter; FreeRTOS increments the count and
  the woken task takes it when it runs.
- **RAM.** Kernel objects kept in the image, from the map files. tk's figure
  includes its idle task (TCB and stack) and the 32 ready lists; FreeRTOS's
  idle stack and TCB are supplied by the application
  (`vApplicationGetIdleTaskMemory`, 640 B of stack) and are not counted.

## Priority inversion on both kernels (TA-INV-01)

`demos/tk_inversion` and `demos/frt_inversion`, QEMU (T-QEMU-09 and its
FreeRTOS counterpart) and Renode on the board images; ticks of 0.1 ms.

| run | tk: H blocked, L peak | FreeRTOS: H blocked, L peak |
|---|---|---|
| inheritance on | 15 ticks, L at H's priority (6 of L 2, M 4, H 6) | 15 ticks, L at H's priority (3 of L 1, M 2, H 3) |
| inheritance off | 502 ticks, L stays at 2 | 502 ticks, L stays at 1 (binary semaphore as the lock) |
| chain H -> M1 -> L | 15 ticks, L at H's priority (6) | 15 ticks, L at M1's priority (2), not H's |

In the chain run FreeRTOS raises L only to M1's priority. H is still bounded
in this scenario because no other task competes at that level; one more task
between M1 and H in priority would preempt L and stretch H's blocking, which
tk's transitive inheritance prevents.

## Where FreeRTOS is better for production (TK-CMP-03)

1. **Task notifications.** One 32-bit value in the TCB gives a binary or
   counting semaphore, an event group or a mailbox without an extra object.
   The product uses them for DMA completion; tk would need a semaphore.
2. **Field history and tooling.** Years of ports, errata workarounds, MISRA
   work, SystemView and Tracealyzer integration through the trace macros,
   and an LTS line with security fixes. tk has its test suite only.
3. **A complete API surface:** software timers with a daemon, stream and
   message buffers, queue sets, task deletion, dynamic and static creation,
   and memory schemes for systems that need them.
4. **Portability already done:** dozens of cores, compilers and MPU ports.

## Where tk is simpler or stricter

1. Inheritance drops exactly to what is still owed after each unlock,
   rather than at the last released mutex.
2. Blocking calls complete by hand-off, so the host simulation port can test
   every blocking path without real switching.
3. A per-task MPU guard with a canary below it, and a test that shows the
   large-frame gap they leave on ARMv7-M.

## Lessons carried into the product

The tk tickless bug (COUNTFLAG cleared by a read-modify-write) and the start
window (BASEPRI must stay raised until the first task's PSP is valid) are
both handled by FreeRTOS's port in the same way; the product uses the
unmodified port and its own Stop-mode suppression (`app/os/os_hooks.c`).
