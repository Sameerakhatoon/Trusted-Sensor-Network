# tk against FreeRTOS V11.1.0 (ARM_CM4F)

Mechanism by mechanism (TK-CMP-01). FreeRTOS function and file names are
from FreeRTOS-Kernel V11.1.0 (`tasks.c`, `queue.c`, `event_groups.c`,
`portable/GCC/ARM_CM4F/port.c`), read for comparison only; tk is not
derived from it. Measured columns come from T-HIL-10 on the board
(`demos/tk_bench`, `demos/frt_bench`, DWT cycles at 168 MHz): pending
hardware. No emulator number is used.

| Mechanism | tk | FreeRTOS | Board measurement (T-HIL-10) |
|---|---|---|---|
| Ready selection | 32-bit map, `31 - clz` (`tk_highest_ready`) | per-priority lists; `taskSELECT_HIGHEST_PRIORITY_TASK` with `configUSE_PORT_OPTIMISED_TASK_SELECTION` uses CLZ too | selection is a few cycles in both |
| Running task | stays at the head of its ready list; rotation on slice expiry | stays in its list; `taskYIELD` on slice expiry in `xTaskIncrementTick` | |
| Delayed tasks | one sorted list, wrap-safe signed compare | two lists swapped on tick overflow (`pxDelayedTaskList`, `pxOverflowDelayedTaskList`) | |
| Context switch | PendSV; `vstmdb s16-s31` when EXC_RETURN bit 4 is 0 | `xPortPendSVHandler`, the same test of bit 4 | switch time, integer and FP: pending |
| First task | SVC 0 after MSP reset, BASEPRI held at 0x50 until the SVC handler | `vPortSVCHandler` after `prvPortStartFirstTask` resets MSP | |
| Critical sections | BASEPRI 0x50 with a nesting counter | `vPortRaiseBASEPRI`, `uxCriticalNesting` | ISR latency inside a section: T-LA-02 |
| Mutex inheritance | transitive; exact recompute on unlock over every held mutex; recompute on waiter timeout | transitive raise; base priority restored only when `uxMutexesHeld` reaches 0; `vTaskPriorityDisinheritAfterTimeout` | blocking: T-LA-03 / T-LA-04 |
| Semaphore give | hands the token to the waiter (no count change) | increments the count; the woken task takes it when it runs | give-to-take latency: pending |
| Queue | direct copy into a waiting receiver; a receiver completes a blocked sender | copies through the ring; blocked tasks retry after waking | |
| Event flags from ISRs | posted to a service task at priority 31 | posted to the timer daemon with `xTimerPendFunctionCallFromISR` | |
| Stack checks | paint, canary at every switch, MPU guard per task | method 1 and 2 (pattern on the last 16 bytes), no MPU guard in the plain port | |
| Tickless | SysTick reprogrammed, WFI under PRIMASK, COUNTFLAG read once | `vPortSuppressTicksAndSleep`, weak; mode 2 for custom timers (used by the product for Stop) | |
| Lightweight signalling | none | direct-to-task notifications | |
| Allocation | static only | static or one of five heaps | |
| Tracing | GPIO trace hook in the port | trace macros (`traceTASK_SWITCHED_IN` ...) | overhead: T-LA-09 |
| Code size | from the map files | from the map files | pending |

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
