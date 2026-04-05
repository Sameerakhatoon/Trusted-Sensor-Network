# Requirements

Every requirement of the repo 3 specification (section 6), with the tests that
verify it (section 7.9). Tests named T-HOST, T-QEMU, T-RV, T-RENODE, T-SA and
T-FI run in emulation now; T-HIL, T-LA and T-PWR wait for the board and are
skipped in CI as pending hardware. `tools/trace_check.py` checks that every
test ID named here exists in the repository.

## TK-CTX

| ID | Requirement | Verified by |
|---|---|---|
| TK-CTX-01 | The kernel shall run every task in Thread mode on the PSP, and all handlers and the kernel's own startup on the MSP. | T-QEMU-01, T-QEMU-03 |
| TK-CTX-02 | The kernel shall perform every context switch in the PendSV handler, configured at the lowest priority (0xF0), so a switch never preempts another ISR and tail-chains after the last nested ISR returns [46][45]. | T-QEMU-03, T-QEMU-04 |
| TK-CTX-03 | The kernel shall start the first task through an SVC handler that restores a fabricated frame and returns with EXC_RETURN 0xFFFFFFFD, and shall reset the MSP to the initial value from the vector table so the startup stack is reclaimed for handlers. | T-QEMU-03 |
| TK-CTX-04 | The kernel shall save and restore r4 to r11 and the task's EXC_RETURN value in software, and shall save and restore s16 to s31 only when the task's EXC_RETURN bit 4 is 0 (extended frame). | T-QEMU-01, T-QEMU-02 |
| TK-CTX-05 | The kernel shall leave lazy FP state preservation enabled (FPCCR.ASPEN = 1, FPCCR.LSPEN = 1) and enable CP10 and CP11 full access in CPACR before any task runs. | T-QEMU-02 |
| TK-CTX-06 | The kernel shall build each task's initial stack 8-byte aligned, with xPSR = 0x01000000 (Thumb bit), PC = entry address with bit 0 cleared, LR = a trap function that reports a task returned, R0 = the task argument, and a software-saved EXC_RETURN of 0xFFFFFFFD. | T-QEMU-03 |
| TK-CTX-07 | After a switch, every integer register r0 to r12, LR, xPSR flags, and every FP register s0 to s31 and FPSCR of every task shall hold the value that task last wrote, under arbitrary interleaving of ticks, ISRs and FP use in ISRs. | T-QEMU-01, T-QEMU-02, T-HIL-11 |
| TK-CTX-08 | The PendSV handler shall mask kernel-aware interrupts with BASEPRI only around the scheduler call, not around the register save and restore. | T-LA-02, T-QEMU-05 |

## TK-SCH

| ID | Requirement | Verified by |
|---|---|---|
| TK-SCH-01 | The scheduler shall support 32 priority levels (0 lowest, used by idle; 31 highest). | T-HOST-01 |
| TK-SCH-02 | The scheduler shall always run the highest effective-priority ready task; selection shall be constant time, independent of the number of tasks. | T-HOST-01, T-HIL-10 |
| TK-SCH-03 | A task made ready with a higher effective priority than the running task shall preempt it before the readying call (task context) returns, or at the exit of the readying ISR (ISR context). | T-QEMU-04 |
| TK-SCH-04 | Tasks of equal priority shall share the CPU in round robin, each running for at most `TK_SLICE_TICKS` ticks (configurable, default 1) before the next equal-priority ready task runs. | T-HOST-02, T-RV-01 |
| TK-SCH-05 | A task that blocks or yields shall go to the tail of its priority's ready list when it becomes ready again (FIFO among equals). | T-HOST-02 |
| TK-SCH-06 | The kernel shall provide an idle task at priority 0 that never blocks and runs the idle hook (WFI or tickless). | T-HOST-01, T-QEMU-10 |
| TK-SCH-07 | The kernel shall support at least 16 tasks, statically created before `tk_start()`. | T-HIL-11 |

## TK-TIM

| ID | Requirement | Verified by |
|---|---|---|
| TK-TIM-01 | The kernel shall generate its tick from SysTick at a configurable rate `TK_TICK_HZ` (100, 1000 or 10000 Hz builds). | T-LA-05 |
| TK-TIM-02 | `tk_delay(n)` shall block the caller for at least n ticks and release it at the n-th tick boundary after the call; `tk_delay_until(&last, period)` shall release at fixed multiples of `period` with no cumulative drift. | T-HOST-03 |
| TK-TIM-03 | Tick comparisons shall be wrap-safe for a 32-bit tick counter (`(int32_t)(a - b) < 0`). | T-HOST-03 |
| TK-TIM-04 | In tickless mode, when only the idle task is ready, the kernel shall reprogram SysTick to fire at the next wake time (capped by the 24-bit reload), enter WFI, and on wake add the elapsed whole ticks to the tick counter. | T-HOST-09, T-QEMU-10 |
| TK-TIM-05 | After any number of tickless sleeps, the kernel tick shall differ from an independent reference timer (DWT cycles converted to ticks) by no more than 1 tick per 1000 ticks of sleep. | T-QEMU-10, T-QEMU-11, T-HIL-10 |
| TK-TIM-06 | The repo shall report, for 100, 1000 and 10000 Hz tick rates: tick ISR execution cycles, CPU overhead percentage, delay resolution and release jitter, measured on the board. | T-LA-05 |
| TK-TIM-07 | Tickless mode shall not delay a ready task: an interrupt that readies a task during a suppressed period shall cause a switch at the end of that ISR. | T-QEMU-10 |

## TK-ISR

| ID | Requirement | Verified by |
|---|---|---|
| TK-ISR-01 | Task-level critical sections shall raise BASEPRI to `TK_BASEPRI_MAX` (0x50) and support nesting through a counter; leaving the outermost section shall restore BASEPRI to 0. | T-QEMU-05 |
| TK-ISR-02 | ISR-level critical sections shall save the previous BASEPRI and restore that value (no counter), so they nest correctly inside any ISR. | T-QEMU-05 |
| TK-ISR-03 | Interrupts with priority 0 to 4 shall never be masked by kernel critical sections. | T-QEMU-05, T-LA-02 |
| TK-ISR-04 | Every kernel function callable from an ISR shall have a separate `_from_isr` variant that never blocks and reports through an output flag whether a higher-priority task was woken. | T-QEMU-04 |
| TK-ISR-05 | Calling a blocking API from an ISR, or calling any `_from_isr` API from an ISR whose priority is numerically below 5 (more urgent than allowed), shall trigger an assertion in debug builds. | T-QEMU-06 |
| TK-ISR-06 | `tk_yield_from_isr(woken)` shall pend PendSV so the switch happens at the end of the outermost ISR. | T-QEMU-04 |

## TK-SEM

| ID | Requirement | Verified by |
|---|---|---|
| TK-SEM-01 | `tk_sem_take(s, timeout)` shall decrement the count if positive and return `TK_OK`; otherwise block until given or until timeout ticks pass (return `TK_TIMEOUT`); timeout 0 shall never block and `TK_FOREVER` shall never time out. | T-HOST-04 |
| TK-SEM-02 | `tk_sem_give()` shall wake the highest-priority waiter (FIFO among equal priorities) or increment the count up to its maximum, returning `TK_ERR_FULL` beyond it. | T-HOST-04, T-QEMU-04 |
| TK-SEM-03 | A timed-out waiter shall be removed from the wait queue atomically with respect to a concurrent give, so a give is never lost. | T-HOST-04 |
| TK-SEM-04 | Semaphores shall not implement priority inheritance (they have no owner); the documentation and the inversion demo shall make this explicit. | T-QEMU-09, T-LA-04 |

## TK-MTX

| ID | Requirement | Verified by |
|---|---|---|
| TK-MTX-01 | A mutex shall have an owner; only the owner may unlock it (`TK_ERR_NOT_OWNER` otherwise); recursive locking by the owner shall be supported with a count. | T-HOST-05 |
| TK-MTX-02 | When a task blocks on a mutex whose owner has a lower effective priority, the owner's effective priority shall be raised to the blocked task's effective priority before the blocking call yields. | T-HOST-05, T-QEMU-09 |
| TK-MTX-03 | Inheritance shall be transitive: if the owner is itself blocked on another mutex, the raise shall propagate along the chain, up to `TK_PI_MAX_DEPTH` (8) links, and a longer chain or a cycle shall be reported as `TK_ERR_DEADLOCK`. | T-HOST-06, T-QEMU-09 |
| TK-MTX-04 | On unlock, the releasing task's effective priority shall drop to the maximum of its base priority and the highest-priority waiter of every mutex it still holds. | T-HOST-06 |
| TK-MTX-05 | When a waiter times out, the owner's effective priority shall be recomputed (it may drop) immediately. | T-HOST-06 |
| TK-MTX-06 | Mutex lock and unlock shall not be callable from ISRs (assert). | T-QEMU-06 |
| TK-MTX-07 | With inheritance enabled, the blocking time of a high-priority task on a mutex shall be bounded by the longest critical section of lower-priority tasks on that mutex plus kernel overhead, as measured in TA-INV. | T-LA-04 |

## TK-MQ

| ID | Requirement | Verified by |
|---|---|---|
| TK-MQ-01 | A queue shall copy fixed-size items by value into a caller-provided ring buffer of N items. | T-HOST-07 |
| TK-MQ-02 | `tk_queue_send(q, item, timeout)` shall block while full and `tk_queue_recv(q, item, timeout)` shall block while empty, both with the timeout semantics of TK-SEM-01. | T-HOST-07 |
| TK-MQ-03 | Items shall be delivered in FIFO order; `tk_queue_send_front()` shall insert at the head for urgent messages. | T-HOST-07 |
| TK-MQ-04 | Blocked senders and receivers shall be woken in priority order. | T-HOST-07 |
| TK-MQ-05 | ISR variants shall never block and shall return `TK_ERR_FULL` or `TK_ERR_EMPTY`. | T-HOST-07, T-HIL-11 |

## TK-EVT

| ID | Requirement | Verified by |
|---|---|---|
| TK-EVT-01 | An event group shall hold 24 usable bits (the top 8 reserved for control, as FreeRTOS does on 32-bit ports). | T-HOST-08 |
| TK-EVT-02 | `tk_evt_wait(e, bits, mode, timeout)` shall support wait-any and wait-all, with optional clear-on-exit of the bits that satisfied the wait. | T-HOST-08 |
| TK-EVT-03 | `tk_evt_set(e, bits)` shall wake every waiter whose condition becomes true, in priority order, and apply clear-on-exit after evaluating all waiters, so that two waiters on the same bit both wake. | T-HOST-08 |
| TK-EVT-04 | `tk_evt_set_from_isr()` shall not walk the waiter list in the ISR; it shall post the request to a deferred-work slot processed by a kernel service task at priority 31, so ISR duration does not grow with the number of waiters. | T-HOST-08, T-HIL-11 |
| TK-EVT-05 | The deferred path shall report failure (`TK_ERR_FULL`) if its request ring is full rather than dropping bits silently. | T-HOST-08 |

## TK-STK

| ID | Requirement | Verified by |
|---|---|---|
| TK-STK-01 | Every task stack shall be filled with the pattern 0xA5A5A5A5 at creation; `tk_stack_hwm(t)` shall return the minimum number of free words ever observed by scanning from the low end. | T-HOST-22 |
| TK-STK-02 | The lowest 8 words of every task stack shall hold a canary (a per-boot random value from the RNG peripheral, XORed with the task index); `tk_switch()` shall verify the outgoing task's canary on every switch and call the overflow handler if it changed. | T-HOST-22, T-QEMU-08 |
| TK-STK-03 | On the Cortex-M4F port the kernel shall program MPU region 7 on every switch as a no-access region covering the lowest 32 bytes of the incoming task's stack (above the canary), so a store into it raises MemManage at the faulting instruction. | T-QEMU-07 |
| TK-STK-04 | The MemManage handler shall identify the faulting task (including the stacking-fault case MMFSR.MSTKERR, where MMFAR is not valid), record it in the fault log, mark the task TK_DEAD, and continue scheduling the other tasks. | T-QEMU-07 |
| TK-STK-05 | The build shall pass `-Wframe-larger-than=` set to the guard size (default 256 bytes in the product build, 32 in the teaching build to demonstrate the gap), and CI shall fail on any warning. | T-SA-02 |
| TK-STK-06 | The repo shall document why PSPLIM is not available on the M4 and what replaces it (design text below), with a measured comparison of the three methods. | T-QEMU-07, T-QEMU-08 |
| TK-STK-07 | The MSP (handler stack) shall be painted at startup and its high-water mark reported with the task marks. | T-SA-02, T-HIL-09 |

## TK-MEAS

| ID | Requirement | Verified by |
|---|---|---|
| TK-MEAS-01 | The kernel shall count, per task, the CPU cycles spent running, using DWT CYCCNT read at each switch, extended to 64 bits in the tick handler. | T-HIL-10 |
| TK-MEAS-02 | The kernel shall record the cycles from PendSV entry to the `bx lr` that resumes the next task (context switch time), as min, max and mean. | T-HIL-10 |
| TK-MEAS-03 | On every switch the port shall write the incoming task's 3-bit trace ID to PE8 to PE10 in one BSRR write. | T-LA-01, T-LA-09 |
| TK-MEAS-04 | `tk_stats_dump()` shall print per-task name, priority, state, CPU percentage, switches, stack high-water mark, and kernel switch-time statistics over the console. | T-HIL-11 |

## TK-RV

| ID | Requirement | Verified by |
|---|---|---|
| TK-RV-01 | The same `kernel/tk/*.c` files, unmodified, shall build for `rv32imac_zicsr` / `ilp32` and run on `qemu-system-riscv32 -M virt -bios none` in machine mode. | T-RV-01 |
| TK-RV-02 | The port shall set `mtvec` in direct mode to a single trap entry that saves x1 and x3 to x31, `mepc` and `mstatus` on the current task's stack, and stores sp into the TCB. | T-RV-02 |
| TK-RV-03 | The tick shall come from the CLINT machine timer: the handler shall program the next `mtimecmp` relative to the previous compare value (not to the current `mtime`) so ticks do not drift. | T-RV-01, T-RV-05 |
| TK-RV-04 | Yield shall be requested by setting the hart's MSIP bit (machine software interrupt), giving the same asynchronous "switch after the ISR" behaviour as PendSV; the handler clears MSIP before switching. | T-RV-03 |
| TK-RV-05 | Critical sections shall clear `mstatus.MIE` with nesting; the port shall document that RISC-V has no BASEPRI equivalent without a priority-capable interrupt controller (PLIC threshold applies only to external interrupts), so the zero-latency band of ADR-003 does not exist on this port. | T-RV-04 |
| TK-RV-06 | The portable test suite (T-QEMU primitives subset) shall pass unmodified on the RISC-V port. | T-RV-04, T-RV-06 |
| TK-RV-07 | On RV32, writes of the 64-bit `mtimecmp` shall follow the race-free sequence from the privileged specification (write high word to all ones, write low word, write high word) [40]. | T-RV-05 |

## TK-CMP

| ID | Requirement | Verified by |
|---|---|---|
| TK-CMP-01 | The repo shall contain `docs/comparison/tk-vs-freertos.md` comparing, mechanism by mechanism, `tk` with the FreeRTOS V11.x kernel and ARM_CM4F port, citing FreeRTOS function names and files. | T-HIL-10 (data source); document review at milestone M7 |
| TK-CMP-02 | The same benchmark program (`demos/tk_bench`, `demos/frt_bench`) shall measure on the board, with DWT: context switch time (yield between two equal-priority tasks), semaphore give-to-take latency into a higher-priority task, ISR-to-task latency (EXTI from a TIM output to the woken task's first instruction), and code and RAM size from the map file. | T-HIL-10, T-QEMU-12 |
| TK-CMP-03 | The comparison shall state at least three design choices where FreeRTOS is better for production and why. | T-HIL-10 (data source); document review at milestone M7 |

## FW-OS

| ID | Requirement | Verified by |
|---|---|---|
| FW-OS-01 | The firmware shall use the FreeRTOS-Kernel `portable/GCC/ARM_CM4F` port from a pinned V11.x release tag, unmodified; any port change shall live in `app/os/` through documented hooks. | T-SA-06, T-RENODE-01 |
| FW-OS-02 | `FreeRTOSConfig.h` shall set `configPRIO_BITS 4`, `configKERNEL_INTERRUPT_PRIORITY (15 << 4)`, `configMAX_SYSCALL_INTERRUPT_PRIORITY (5 << 4)`, and startup code shall set AIRCR.PRIGROUP so all 4 bits are preemption bits before the scheduler starts [9][10]. | T-HOST-12, T-QEMU-06 |
| FW-OS-03 | `configASSERT` shall be enabled in every build and route to repo 1's assert handler, which records file, line, PC and LR in the crash record. | T-FI-06 |
| FW-OS-04 | `configCHECK_FOR_STACK_OVERFLOW` shall be 2 in development and HIL builds; the stack overflow hook shall log the task name and reset through the fault path. | T-FI-05 |
| FW-OS-05 | All kernel objects shall be statically allocated (`configSUPPORT_DYNAMIC_ALLOCATION 0`), including the idle and timer task memory provided through `vApplicationGetIdleTaskMemory` and `vApplicationGetTimerTaskMemory`. | T-SA-03 |
| FW-OS-06 | `configGENERATE_RUN_TIME_STATS 1` shall use the 64-bit extended DWT cycle counter as the run-time counter. | T-HIL-09, T-LA-01 |
| FW-OS-07 | Trace macros (`traceTASK_SWITCHED_IN`, `traceTASK_SWITCHED_OUT`, `traceTASK_INCREMENT_TICK`, `traceBLOCKING_ON_QUEUE_RECEIVE` and others listed in `app/os/trace.h`) shall be defined to drive the trace pins and the per-job accounting, and shall compile to nothing when `TRACE_ENABLE` is 0. | T-LA-01, T-LA-09 |
| FW-OS-08 | Host tests shall cover at least 90 percent of lines and 80 percent of branches of the kernel core (`kernel/tk/`) and the protocol services (ISO-TP, UDS, update agent, health policy, event log). | T-SA-04 |

## FW-ARC

| ID | Requirement | Verified by |
|---|---|---|
| FW-ARC-01 | Every task's period or minimum inter-arrival time T, relative deadline D, execution budget C, and maximum blocking B shall be declared in `app/config/taskset.yaml`; priorities shall be assigned deadline-monotonically by `tools/rta/rta.py` and emitted to `generated/task_config.h`. | T-SA-06, T-HOST-10 |
| FW-ARC-02 | The analysed task set, including ISR interference, tick overhead and flash-program blocking, shall be schedulable by response-time analysis with every C inflated by the margin factor (1.2) and every R <= D. | T-SA-05 |
| FW-ARC-03 | Steady-state CPU load shall stay below 40 percent and below 70 percent during an update download (excluding the declared erase windows), measured from the trace. | T-LA-01, T-HIL-09 |
| FW-ARC-04 | Each periodic task shall release with `vTaskDelayUntil()` (no drift) and check its own deadline at the end of each job (6.30). | T-HIL-01, T-FI-01 |
| FW-ARC-05 | Tasks shall communicate only through queues, task notifications, event groups, or mutex-protected services; shared mutable globals are forbidden except single-writer atomics documented in the design. | T-SA-01 (shared-global check script) |
| FW-ARC-06 | The shared I2C1 bus (BME280, CS43L22) shall be owned by one bus-manager service guarded by a FreeRTOS mutex with inheritance. | T-HIL-08, T-LA-01 |

## FW-ACC

| ID | Requirement | Verified by |
|---|---|---|
| FW-ACC-01 | At startup the driver shall read WHO_AM_I and accept 0x3F (LIS3DSH) or 0x3B (LIS302DL), selecting the matching register map, and shall report `SENSOR_ACC_ABSENT` otherwise [24][7]. | T-HIL-01, T-RENODE-01 |
| FW-ACC-02 | For the LIS3DSH, the sensor shall run at 400 Hz output data rate with its FIFO in stream mode and a watermark of 8 samples, signalled on INT1 (PE0). | T-HIL-01 |
| FW-ACC-03 | On the watermark interrupt, the firmware shall read the FIFO content with one SPI1 DMA transfer (DMA2 Stream0 channel 3 for RX, DMA2 Stream3 channel 3 for TX; check RM0090 Table 43 DMA2 request mapping) without per-byte CPU involvement. | T-HIL-01, T-LA-01 |
| FW-ACC-04 | The acc_task shall low-pass filter each axis with a second-order IIR (biquad, Butterworth, cut-off 20 Hz at 400 Hz sampling) in single-precision float, then decimate to 50 Hz, and maintain a 1 s vibration RMS of the high-passed magnitude. | T-HOST-15 |
| FW-ACC-05 | The filter implementation shall match a Python (SciPy) reference to within 1e-4 relative error on golden vectors. | T-HOST-15 |
| FW-ACC-06 | A FIFO overrun (OVRN_FIFO flag) or a missed watermark (no interrupt within 3 periods) shall raise `ACC_OVERRUN` or `ACC_STALL` events, increment counters reported in NODE_STATUS, and trigger a sensor re-initialisation. | T-HIL-08 |
| FW-ACC-07 | The SPI DMA buffers shall be in SRAM1 or SRAM2 (not CCM RAM, which DMA cannot reach) and 4-byte aligned. | T-SA-03 |

## FW-ENV

| ID | Requirement | Verified by |
|---|---|---|
| FW-ENV-01 | The driver shall verify chip ID 0x60 and report `SENSOR_ENV_WRONG_PART` for 0x58 (BMP280) [17]. | T-HIL-01, T-RENODE-01 |
| FW-ENV-02 | The BME280 shall run in forced mode at 10 Hz with oversampling x1 for temperature, pressure and humidity, and its internal IIR filter off (filtering is done in firmware, so the latency is known). | T-HIL-01 |
| FW-ENV-03 | Each sample shall be read as one 8-byte burst (registers 0xF7 to 0xFE) using I2C1 with DMA1 Stream0 channel 1 RX (check RM0090 Table 42), holding the bus mutex for the whole transaction. | T-HIL-01, T-LA-01 |
| FW-ENV-04 | Compensation shall use Bosch's integer formulas from the datasheet with calibration values read once at init, and host tests shall match the datasheet's reference outputs [17]. | T-HOST-16 |
| FW-ENV-05 | env_task shall apply an exponential moving average (alpha = 0.2) to each compensated value and range-check the result (temperature -40 to 85 C, humidity 0 to 100 percent, pressure 300 to 1100 hPa). | T-HOST-16, T-HIL-01 |
| FW-ENV-06 | An I2C error (NACK, arbitration loss, timeout) shall trigger repo 1's bus recovery (9 clock pulses and a STOP) and a retry; three consecutive failures shall set the ENV degraded flag in NODE_STATUS and send ENV frames with "not available" values. | T-HIL-08 |

## FW-CAN

| ID | Requirement | Verified by |
|---|---|---|
| FW-CAN-01 | All node frames shall use 11-bit standard identifiers at 500 kbit/s; the node number n (1 to 8) shall be read from the device-config record in repo 2's power-safe S2/S3 store (through `lib/bootstate`), defaulting to 1 if absent. The node index used in UDS IDs is n - 1. | T-HIL-01 |
| FW-CAN-02 | The ID table, scaling and layouts shall be defined only in `app/config/can_ids.yaml`, from which a C header, a DBC file and a Python module for repo 4 are generated; CI shall fail if generated files are stale. | T-SA-06 |
| FW-CAN-03 | Multi-byte signals shall be little-endian (Intel byte order), and every telemetry frame shall end with byte 6 = (status nibble << 4) \| 4-bit rolling counter and byte 7 = CRC-8 (polynomial 0x1D, initial value 0xFF, final XOR 0xFF) over the 11-bit ID (as two bytes, high byte first) followed by bytes 0 to 6. | T-HOST-14 |
| FW-CAN-04 | Periodic frames shall be sent at their nominal period with jitter under 2 ms in normal mode, measured on CH6. | T-HIL-01, T-LA-01 |
| FW-CAN-05 | A signal value of all ones in its field (for example 0x7FFF for int16) shall mean "not available". | T-HOST-14, T-HIL-08 |
| FW-CAN-06 | The node shall recover from bus-off using bxCAN automatic bus-off management (CAN_MCR.ABOM, check RM0090 section 32.9.2), log `CAN_BUSOFF` with the error counters, and report the count in NODE_STATUS. | T-HIL-07 |
| FW-CAN-07 | Hardware acceptance filters shall pass only the gateway heartbeat, the functional UDS ID and this node's physical UDS request ID into the RX FIFOs. | T-RENODE-02, T-HIL-02 |
| FW-CAN-08 | Worst-case response time of each node frame on the bus shall be computed with the corrected CAN schedulability analysis of Davis et al. [35] for the full ID table with 8 nodes, and documented. | T-HOST-10 (CAN analysis mode of `rta.py`) |

## FW-ISOTP

| ID | Requirement | Verified by |
|---|---|---|
| FW-ISOTP-01 | The node shall implement ISO-TP with normal 11-bit addressing on the physical IDs: single frame (up to 7 bytes), first frame with 12-bit length (up to 4095 bytes), consecutive frames with a 4-bit sequence number, and flow control (ContinueToSend, Wait, Overflow). | T-HOST-11, T-RENODE-02 |
| FW-ISOTP-02 | As a receiver, the node shall advertise block size BS = 8 and STmin = 1 ms in flow control by default, configurable at build time. | T-HOST-11, T-HIL-04 |
| FW-ISOTP-03 | As a receiver, the node shall abort reception and discard the buffer if a consecutive frame arrives with a wrong sequence number or if N_Cr (1000 ms) expires. | T-HOST-11, T-FI-09 |
| FW-ISOTP-04 | As a sender (responses longer than 7 bytes), the node shall honour the tester's BS and STmin and abort on N_Bs (1000 ms) timeout. | T-HOST-11, T-HIL-03 |
| FW-ISOTP-05 | A first frame announcing more than the receive buffer (4095 bytes) shall be answered with flow control Overflow. | T-HOST-11 |
| FW-ISOTP-06 | The CAN RX ISR shall only copy frames into a queue; all ISO-TP state shall live in isotp_rx task context. | T-LA-01 |

## FW-UDS

| ID | Requirement | Verified by |
|---|---|---|
| FW-UDS-01 | The server shall support DiagnosticSessionControl 0x10 with sub-functions 0x01 (default), 0x02 (programming) and 0x03 (extended), and respond with P2server = 50 ms and P2*server = 5000 ms in the positive response [25][26]. | T-HOST-12, T-HIL-02 |
| FW-UDS-02 | A non-default session shall time out to the default session after S3server = 5000 ms without a request; TesterPresent 0x3E (sub-function 0x00, and 0x80 suppress-positive-response) shall reset the timer. | T-HOST-12, T-HIL-02 |
| FW-UDS-03 | ReadDataByIdentifier 0x22 shall accept one or more DIDs per request and return them in order, with NRC 0x31 (requestOutOfRange) for unknown DIDs and NRC 0x13 for a malformed length. | T-HOST-12, T-HIL-03 |
| FW-UDS-04 | ECUReset 0x11 shall support 0x01 (hardReset) and the supplier-specific 0x60 (reset into bootloader recovery); the positive response shall be fully transmitted on the bus before the reset. | T-HIL-04, T-HIL-06 |
| FW-UDS-05 | RoutineControl 0x31, RequestDownload 0x34, TransferData 0x36 and RequestTransferExit 0x37 shall be accepted only in the programming session and forwarded to the update agent (6.20); in other sessions they shall return NRC 0x7F (serviceNotSupportedInActiveSession). | T-HOST-12 |
| FW-UDS-06 | Any request taking longer than P2server shall first send NRC 0x78 (requestCorrectlyReceivedResponsePending) and then repeat it at least every 2 s until the final response. | T-HIL-04, T-LA-08 |
| FW-UDS-07 | Unsupported services shall return NRC 0x11; unsupported sub-functions NRC 0x12; conditions not met (for example programming session requested while in trial boot before confirmation) NRC 0x22. | T-HOST-12, T-FI-10 |
| FW-UDS-08 | Functional requests on 0x7DF shall be accepted for 0x3E and 0x10 0x01 only, and negative responses to functional requests shall be suppressed as the standard prescribes for NRCs 0x11, 0x12 and 0x31. | T-HOST-12 |
| FW-UDS-09 | SecurityAccess 0x27 shall be optional (build flag); when enabled, the programming session shall require a successful seed and key exchange. The ADR shall state that image signatures, not 0x27, are the security control. | T-HOST-12 |

## FW-UPD

| ID | Requirement | Verified by |
|---|---|---|
| FW-UPD-01 | The agent shall determine the inactive slot from repo 2's boot-state API and accept RequestDownload 0x34 only for a memory address equal to the inactive slot's start and a size no larger than the slot (384 KB), with addressAndLengthFormatIdentifier 0x44; anything else gets NRC 0x31. | T-HOST-13 |
| FW-UPD-02 | The agent shall refuse to start a download (NRC 0x22) while the running image is unconfirmed (trial boot in progress), so a trial image can never overwrite the only known-good slot. | T-HOST-13, T-HIL-05 |
| FW-UPD-03 | Erase of the inactive slot (RoutineControl 0x31 start, RID 0xFF00 eraseMemory) shall proceed one sector at a time, sending NRC 0x78 before each sector, switching NODE_STATUS to UPDATE_ERASE first, and logging the measured erase time per sector. | T-HIL-04, T-LA-08 |
| FW-UPD-04 | The positive response to 0x34 shall advertise maxNumberOfBlockLength = 0x0802 (2048 data bytes plus SID and block sequence counter). | T-HOST-13 |
| FW-UPD-05 | TransferData 0x36 shall require the block sequence counter to start at 0x01 and increment modulo 256 (0xFF wraps to 0x00); a repeated last block shall be acknowledged without re-programming; any other counter shall get NRC 0x73 (wrongBlockSequenceCounter). | T-HOST-13 |
| FW-UPD-06 | Each block shall be programmed with 32-bit parallelism, read back and compared, and fed into a running SHA-256; a programming or compare error shall return NRC 0x72 (generalProgrammingFailure) and mark the slot invalid. | T-HOST-13, T-HIL-04 |
| FW-UPD-07 | RequestTransferExit 0x37 shall be rejected (NRC 0x24, requestSequenceError) unless the number of bytes received equals the size announced in 0x34. | T-HOST-13 |
| FW-UPD-08 | RoutineControl RID 0xFF01 (checkProgrammingDependencies) shall parse the image header and TLV trailer with repo 2's parser, verify the Ed25519 signature with repo 2's library, and check that the image's security counter is not lower than the device's current counter and that the version is valid; failure shall return the routine status "failed" and mark the slot invalid. | T-FI-07, T-RENODE-03 |
| FW-UPD-09 | Only after FF01 succeeds shall the agent call `bs_request_trial(inactive_slot)` through the bootloader API table (ADR-006) and set NODE_STATUS to UPDATE_READY. | T-HOST-13, T-RENODE-03 |
| FW-UPD-10 | On ECUReset 0x11 0x01 after UPDATE_READY, the node shall reset, and repo 2's bootloader shall boot the new slot in trial mode. | T-HIL-04, T-RENODE-03 |
| FW-UPD-11 | A power loss or reset at any point before `bs_request_trial()` completes shall leave the node booting the old slot with no trial pending; a power loss after it completes shall result in the bootloader's trial boot of the new slot. | T-HIL-12, T-FI-08 |
| FW-UPD-12 | The IWDG timeout shall exceed the worst-case sector erase (2 s at x32 [5]) with margin at the fastest LSI frequency (47 kHz [5]); the supervisor shall enter a declared maintenance window during erase so the missing check-ins of stalled tasks do not count as failures. | T-HOST-17, T-HIL-04 |

## FW-HLT

| ID | Requirement | Verified by |
|---|---|---|
| FW-HLT-01 | On every boot the health task shall read the boot state; if the running slot is in trial, it shall evaluate the health policy for up to 120 s. | T-RENODE-03, T-HIL-04 |
| FW-HLT-02 | The policy shall pass only when all of these hold: every monitored task checked in for 3 consecutive supervisor windows; at least one GW_HEARTBEAT received and no bus-off since boot; both sensors initialised or their absence matches the previous confirmed image's report; no stack high-water mark below 10 percent margin; no fault record created since boot; no deadline miss in the last 30 s. | T-HOST-19 |
| FW-HLT-03 | On pass, the health task shall call `bs_confirm()` through the bootloader API table, log `IMAGE_CONFIRMED` with the version, and set the confirmed bit in NODE_STATUS. | T-HIL-04 |
| FW-HLT-04 | On fail or 120 s timeout, the node shall not confirm, shall log `HEALTH_FAIL` with the failing criterion, and shall reset so that the bootloader rolls back. | T-HIL-05 |
| FW-HLT-05 | The health policy shall be a pure function of a snapshot structure so it can be tested exhaustively on the host. | T-HOST-19 |

## FW-WDG

| ID | Requirement | Verified by |
|---|---|---|
| FW-WDG-01 | Each monitored task shall call `wdg_checkin(id)` at the end of every job; each task shall have a check-in deadline of 3 periods (sporadic tasks: a configured maximum silence, or "exempt while blocked on an empty queue" declared in the YAML). | T-HOST-17 |
| FW-WDG-02 | The supervisor shall run every 250 ms and kick the IWDG only if every monitored task met its check-in deadline. | T-HOST-17, T-RENODE-04 |
| FW-WDG-03 | When a task misses its check-in deadline, the supervisor shall write a breadcrumb (task ID, last check-in tick, current tick, task state, the task's saved PC from its stack) to the `.noinit` crash area, log `WDG_STARVED`, and stop kicking so the IWDG resets the node. | T-FI-03 |
| FW-WDG-04 | The IWDG shall be started early in boot with a timeout of at least 4 s at the fastest LSI (47 kHz) and the resulting slowest timeout at 17 kHz shall be documented (prescaler 64 and reload 4095 give about 5.6 s at 47 kHz and 15.4 s at 17 kHz). | T-HIL-04 (survives erase), T-FI-03 |
| FW-WDG-05 | The IWDG shall be frozen when the core is halted by the debugger (DBGMCU_APB1_FZ DBG_IWDG_STOP, check RM0090 section 38.16.4) in debug builds only. | T-HIL-09 (debug build session note) |
| FW-WDG-06 | Because the F407 IWDG keeps counting in Stop mode, tickless idle shall cap any single Stop period at half the minimum IWDG timeout and kick from the wake path when the supervisor's last verdict was healthy. | T-HOST-23, T-HIL-09 |
| FW-WDG-07 | After an IWDG reset, the boot path shall read the reset cause (RCC_CSR IWDGRSTF), clear the flags (RMVF), report the breadcrumb via NODE_FAULT and DID 0xFD23, and count consecutive watchdog resets; three in a row shall cause the application to request that the bootloader stay in recovery (0x11 0x60 path) if no confirmed image is newer. | T-FI-03, T-FI-04 |

## FW-LOG

| ID | Requirement | Verified by |
|---|---|---|
| FW-LOG-01 | Every log record shall be a 16-byte binary structure: `uint32 timestamp_ms`, `uint16 event_id`, `uint8 level`, `uint8 task_id`, `uint32 arg0`, `uint32 arg1`; event IDs and their format strings shall be defined only in `app/config/events.yaml` (tokenized logging). | T-HOST-18 |
| FW-LOG-02 | Logging from tasks and ISRs shall be lock-free and non-blocking: a single-producer-per-core ring with an atomic reservation index (LDREX/STREX), never calling the kernel from the log path. | T-HOST-18 |
| FW-LOG-03 | The RAM ring (256 records) shall live in `.noinit` with a header holding a magic, a write index and a CRC-32 (hardware CRC unit), so records survive a warm reset and are recovered at the next boot. | T-HOST-18, T-FI-06 |
| FW-LOG-04 | The logger task shall send new records over USART2 as COBS-framed packets with a CRC-16/CCITT trailer, decodable by `tools/logdec/logdec.py`. | T-HOST-18, T-HIL-09 |
| FW-LOG-05 | Records at level ERROR or above, and update, rollback and confirm events, shall also be appended to a persistent log area inside sector S4 (the crash and log ring owned by repo 1; device config is no longer in S4), in an append-only format with a per-record CRC, erased only when full and only outside update and normal-deadline windows. | T-HIL-05, T-HIL-09 |
| FW-LOG-06 | The log path's worst-case execution time shall be measured and included in each task's C budget. | T-HIL-09 |
| FW-LOG-07 | Dropped records (ring full before the logger drained it) shall be counted and the count logged once the ring has space. | T-HOST-18 |

## FW-PWR

| ID | Requirement | Verified by |
|---|---|---|
| FW-PWR-01 | The firmware shall implement `portSUPPRESS_TICKS_AND_SLEEP` (with `configUSE_TICKLESS_IDLE 2`) that enters Stop mode with the main regulator in low-power mode and flash in Stop when the expected idle time exceeds a threshold, and WFI Sleep otherwise. | T-HOST-23, T-LA-06 |
| FW-PWR-02 | The Stop entry threshold shall be computed from the measured Stop entry plus exit cost (wakeup 17 us typical with the low-power regulator [5], plus HSE start and PLL lock, measured) and stored in `taskset.yaml`. | T-PWR-05 |
| FW-PWR-03 | The RTC wakeup timer, clocked from LSE (fitted crystal) at RTCCLK/2, shall wake the core at the expected idle time; on wake the firmware shall restore HSE and PLL to 168 MHz before any task runs and correct the FreeRTOS tick count with `vTaskStepTick()` from the RTC subsecond or wakeup counter. | T-LA-06, T-HIL-09 |
| FW-PWR-04 | Stop shall be vetoed while a UDS non-default session, an ISO-TP transfer, a DMA transfer, a pending CAN TX, or a log UART transfer is active. | T-HOST-23 |
| FW-PWR-05 | Unused GPIO shall be configured as analog inputs, the CS43L22 held in reset, and the CAN transceiver put in standby (Rs high) when the node is in a declared quiet mode, if the module exposes Rs. | T-PWR-04 |
| FW-PWR-06 | The repo shall report measured supply current through JP1 for: Run at 168 MHz with the application active; Sleep idle (WFI) at 168 MHz; Stop with low-power regulator; and the average for the real duty cycle; and compare them with datasheet typicals (87 mA Run and 59 mA Sleep at 168 MHz with all peripherals enabled, 0.31 mA Stop with low-power regulator and flash in Stop [5]). | T-PWR-01, T-PWR-02, T-PWR-03 |
| FW-PWR-07 | The kernel tick shall not drift from the RTC by more than 1 ms per minute across Stop periods with the LSE fitted (measured over 1 hour). | T-HIL-09 |
| FW-PWR-08 | A battery-life estimate shall be computed from the measured mode currents and residencies (DID 0xFD24) for a stated battery capacity. | T-PWR-03 |

## FW-FLT

| ID | Requirement | Verified by |
|---|---|---|
| FW-FLT-01 | The firmware shall use repo 1's HardFault, MemManage, BusFault and UsageFault handlers and crash record format unchanged, and shall register an RTOS context callback that repo 1's handler calls before reset. | T-RENODE-05, T-FI-06 |
| FW-FLT-02 | The RTOS callback shall add to the crash record: the current task's name and trace ID, whether the fault occurred in Thread or Handler mode (EXC_RETURN), the task's stack bounds and high-water mark, and the states of all tasks, within a fixed 128-byte extension. | T-HOST-21, T-FI-06 |
| FW-FLT-03 | `configASSERT`, the stack overflow hook, watchdog starvation and deadline-miss escalation shall all produce crash records of the same format with a distinct fault class. | T-FI-03, T-FI-05 |
| FW-FLT-04 | On the next boot, the firmware shall log the record, send one NODE_FAULT frame, expose it through DID 0xFD23, and keep it until the gateway reads it (then mark it acknowledged). | T-RENODE-05, T-HIL-03 |
| FW-FLT-05 | The host tool shall decode a crash record and run `addr2line` on the PC and LR against the matching ELF identified by the image version in the record. | T-FI-06 |
| FW-FLT-06 | A fault inside the RTOS callback shall not prevent the base record from being saved (the callback runs after repo 1 has saved its part). | T-HOST-21 |

## TA-TRC

| ID | Requirement | Verified by |
|---|---|---|
| TA-TRC-01 | The firmware (FreeRTOS product and `tk` demos) shall write the running task's 3-bit trace ID to PE8 to PE10 on every switch-in, in one GPIOE_BSRR write, from the switch-in trace macro. | T-LA-01 |
| TA-TRC-02 | Every instrumented ISR shall drive PE11 high on entry and low on exit, using a nesting counter so nested ISRs keep the pin high until the outermost exits. | T-LA-02 |
| TA-TRC-03 | PE12 shall pulse on every kernel tick and go low for the duration of every Stop or Sleep period; PE13 shall be a per-experiment marker selected at build time (job boundaries of one task, mutex held, or erase window). | T-LA-05, T-LA-06 |
| TA-TRC-04 | The cost of the instrumentation shall be measured with DWT (cycles per switch with and without `TRACE_ENABLE`) and stated next to every capture. | T-LA-09 |
| TA-TRC-05 | Every committed capture shall have a README stating the commit hash, build flags, sample rate, channel map, what the capture proves, and the command that reproduces the analysis. | T-LA-01 to T-LA-09 (README review) |
| TA-TRC-06 | `tools/trace/la2stats.py` shall convert a sigrok capture into per-task response-time and execution-time statistics, CPU load, ISR durations, and histograms, and its algorithm shall be unit tested on synthetic captures. | T-HOST-20 |

## TA-RTA

| ID | Requirement | Verified by |
|---|---|---|
| TA-RTA-01 | Each task's execution time per job shall be measured with DWT CYCCNT by accumulating its run slices between switch-in and switch-out (so preemption is excluded), and the maximum observed value (observed WCET) kept per task. | T-HIL-09 |
| TA-RTA-02 | Observed WCET shall be gathered under a documented stress profile: all tasks active, a tester polling UDS at maximum rate, a download in progress (for the download mode), CAN bus load at 60 percent from a second node or the CANable, and the flash ART caches reset before the measurement run. | T-HIL-09 |
| TA-RTA-03 | `rta.py` shall compute the worst-case response time of each task by the fixed-point iteration R = C + B + sum over higher-priority tasks j of ceil((R + Jj) / Tj) x Cj, plus ISR and tick interference terms, starting from R = C + B and stopping when R stops changing or exceeds D [31][32]. | T-HOST-10 |
| TA-RTA-04 | The repo shall compare, per task, predicted R (with C = observed WCET x 1.2) against the maximum response time measured on the trace pins over at least one hour, and explain any measured value that exceeds the prediction. | T-LA-01, T-SA-05 |
| TA-RTA-05 | The analysis shall also report the Liu and Layland utilisation bound [30] and show why it is only a sufficient test (a task set that fails the bound but passes RTA shall be included as an example, reproducing the lab's set B: U = 0.85 fails the bound, RTA shows R = 30 ms within D = 40 ms). | T-HOST-10 |
| TA-RTA-06 | `docs/timing/method.md` shall state the limits of measurement-based WCET: it is an observation, not a bound; caches, flash wait states and interrupt load change it; the margin factor and the stress profile are the assumptions every claim depends on. | T-SA-05 (method doc referenced by the gate) |

## TA-INV

| ID | Requirement | Verified by |
|---|---|---|
| TA-INV-01 | A demo build (`demos/frt_inversion` on FreeRTOS and `demos/tk_inversion` on `tk`) shall run three tasks L (low), M (medium), H (high): L takes a lock and works 2 ms inside it, H requests the same lock 0.5 ms later, M becomes ready 0.2 ms after H blocks and runs 50 ms without touching the lock. | T-LA-03, T-LA-04 |
| TA-INV-02 | With a binary semaphore (FreeRTOS) or a `tk` mutex with `pi_enabled = 0`, the capture shall show H blocked for at least M's 50 ms run (unbounded inversion). | T-LA-03, T-LA-04 |
| TA-INV-03 | With a FreeRTOS mutex or a `tk` mutex with inheritance, the capture shall show L running at H's priority (task ID pin shows L while M is ready), and H's blocking time shall be at most L's remaining critical section plus 50 us of kernel overhead. | T-LA-03, T-LA-04 |
| TA-INV-04 | A transitive chain demo on `tk` (H waits for m2 held by M1, which waits for m1 held by L) shall show L inheriting H's priority through the chain. | T-QEMU-09, T-LA-04 |

## TA-STK

| ID | Requirement | Verified by |
|---|---|---|
| TA-STK-01 | Every task shall have a stack budget in `taskset.yaml` derived from static analysis (`-fstack-usage` plus `-fcallgraph-info=su` call graphs [38], worst path, plus the saved context size: 68 bytes, or 204 for FP tasks, plus ISR frames are on the MSP). | T-SA-02 |
| TA-STK-02 | After the soak test (T-HIL-09), every task's measured high-water usage shall be at most 75 percent of its allocated stack (25 percent margin), and the static estimate shall be at least the measured usage (otherwise the static analysis missed a path, which must be explained). | T-HIL-09 |
| TA-STK-03 | The MSP high-water mark shall be reported and stay within the same 25 percent margin, with the worst-case nesting of all kernel-aware ISR priorities considered. | T-HIL-09 |
| TA-STK-04 | CPU load shall be reported from two independent sources, the trace (fraction of time with task ID 0) and FreeRTOS run-time stats, and they shall agree within 2 percentage points. | T-LA-01, T-HIL-09 |

## TA-REL

| ID | Requirement | Verified by |
|---|---|---|
| TA-REL-01 | A fault-injection build flag shall allow a UDS RoutineControl (RID 0xF0F0, debug builds only) to inflate a chosen task's execution time by a chosen number of microseconds per job, and to stop a chosen task from checking in. | T-FI-01, T-FI-03 |
| TA-REL-02 | Each task's accumulated execution time per job shall be compared with its budget at every switch-out; exceeding it shall log `OVERRUN` (task, job, cycles) once per job and increment the overrun counter. | T-HOST-20, T-FI-01 |
| TA-REL-03 | Each periodic task shall compare its completion time with release + D at the end of each job; a miss shall log `DEADLINE_MISS` and increment the counter reported in TIMING_STATS. | T-HOST-20, T-FI-01 |
| TA-REL-04 | An injected overrun on acc_task that makes it exceed D shall be detected as OVERRUN before or at the same job as the DEADLINE_MISS, and shall be visible on the trace. | T-FI-01, T-LA-07 |
| TA-REL-05 | An injected overrun on a high-priority task large enough to break a lower-priority task's deadline shall be detected as a deadline miss in the lower-priority task (interference, not its own overrun), which is the case RTA predicts. | T-FI-02 |
| TA-REL-06 | Three consecutive deadline misses of the supervisor-monitored tasks shall escalate to a crash record with class deadline-miss-escalation and a controlled reset. | T-FI-02, T-HOST-20 |
